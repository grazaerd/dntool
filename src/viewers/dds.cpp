#include "viewers/dds.hpp"

#include <algorithm>
#include <new>
#include <stdexcept>
#include <utility>

namespace dnt::viewers {

namespace {

constexpr std::uint32_t kMaxDimension = 65536; // D3D11 maximum 2D texture dimension
constexpr std::uint32_t kMaxMipLevels = 32;

// ---------------------------------------------------------------------------------------
// Little-endian readers (alignment-safe)
// ---------------------------------------------------------------------------------------

inline std::uint32_t rd16(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8);
}

inline std::uint32_t rd24(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16);
}

inline std::uint32_t rd32(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

// ---------------------------------------------------------------------------------------
// Uncompressed channel extraction
// ---------------------------------------------------------------------------------------

constexpr std::uint32_t ctz32(std::uint32_t v) noexcept
{
    if (v == 0)
        return 32;
    std::uint32_t n = 0;
    while ((v & 1u) == 0) {
        v >>= 1;
        ++n;
    }
    return n;
}

constexpr std::uint32_t popcount32(std::uint32_t v) noexcept
{
    std::uint32_t n = 0;
    while (v != 0) {
        v &= v - 1;
        ++n;
    }
    return n;
}

struct ChannelSpec {
    std::uint32_t mask = 0;
    std::uint32_t shift = 0;
    std::uint32_t bits = 0;
    bool enabled = false;

    static constexpr ChannelSpec make(std::uint32_t mask) noexcept
    {
        ChannelSpec c;
        c.mask = mask;
        if (mask != 0) {
            c.enabled = true;
            c.shift = ctz32(mask);
            c.bits = popcount32(mask);
        }
        return c;
    }

    // Extracts the channel as an 8-bit value.
    // For 8-bit channels this is exactly the reference's ((word & mask) >> shift) & 0xFF.
    // Narrower channels are expanded by bit replication (5-bit 31 -> 255) and wider
    // channels are truncated to their top 8 bits, which is the correct behaviour for
    // 16-bit formats such as RGB565 / ARGB1555 that the reference's RGBADecoder mishandles.
    constexpr std::uint32_t extract8(std::uint32_t word) const noexcept
    {
        if (!enabled)
            return 0;
        const std::uint32_t v = (word & mask) >> shift;
        if (bits >= 8)
            return (v >> (bits - 8)) & 0xFFu;
        std::uint32_t out = (v << (8 - bits)) & 0xFFu;
        for (std::uint32_t s = bits; s < 8; s <<= 1)
            out |= out >> s;
        return out & 0xFFu;
    }
};

struct DecodePlan {
    DdsFormat format = DdsFormat::Unknown;
    bool compressed = false;
    std::uint32_t block_bytes = 0; // DXT1: 8, DXT3/DXT5: 16
    std::uint32_t bpp = 0;         // bytes per pixel for uncompressed formats
    ChannelSpec r{};
    ChannelSpec g{};
    ChannelSpec b{};
    ChannelSpec a{};
    ChannelSpec lum{};
    bool use_lum = false;
    bool alpha_only = false;
};

std::uint32_t full_mask_for_bits(std::uint32_t bits) noexcept
{
    return bits >= 32 ? 0xFFFFFFFFu : ((1u << bits) - 1u);
}

bool valid_bit_count(std::uint32_t bits) noexcept
{
    return bits == 8 || bits == 16 || bits == 24 || bits == 32;
}

// Decoder selection matches Decoders.getDecoder / fourCCDecoder.
bool make_plan(const DdsHeaderInfo& header, DecodePlan& plan, std::string& err)
{
    const DdsPixelFormatInfo& pf = header.pixel_format;

    if ((pf.flags & DDPF_FOURCC) != 0) {
        if (pf.is_dx10()) {
            err = "Unsupported DDS format: DX10 extended header (dxgiFormat=" +
                  std::to_string(header.dx10.dxgi_format) +
                  ") is not supported (supported fourCCs: DXT1/DXT3/DXT5)";
            return false;
        }
        if (pf.four_cc == std::array<char, 4>{'D', 'X', 'T', '1'}) {
            plan.format = DdsFormat::Dxt1;
            plan.compressed = true;
            plan.block_bytes = 8;
            return true;
        }
        if (pf.four_cc == std::array<char, 4>{'D', 'X', 'T', '3'}) {
            plan.format = DdsFormat::Dxt3;
            plan.compressed = true;
            plan.block_bytes = 16;
            return true;
        }
        if (pf.four_cc == std::array<char, 4>{'D', 'X', 'T', '5'}) {
            plan.format = DdsFormat::Dxt5;
            plan.compressed = true;
            plan.block_bytes = 16;
            return true;
        }
        if (pf.four_cc[0] == 0 && pf.four_cc[1] == 0 && pf.four_cc[2] == 0 && pf.four_cc[3] == 0) {
            err = "Invalid DDS: DDPF_FOURCC set but dwFourCC is empty";
            return false;
        }
        err = "Unsupported DDS format: no decoder for fourCC '" + pf.four_cc_string() + "'";
        return false;
    }

    if ((pf.flags & DDPF_RGB) != 0) {
        if (!valid_bit_count(pf.rgb_bit_count)) {
            err = "Invalid DDSPixelFormat: unsupported dwRGBBitCount " + std::to_string(pf.rgb_bit_count);
            return false;
        }
        const std::uint32_t full = full_mask_for_bits(pf.rgb_bit_count);
        if (((pf.r_bit_mask | pf.g_bit_mask | pf.b_bit_mask | pf.a_bit_mask) & ~full) != 0) {
            err = "Invalid DDSPixelFormat: bit mask exceeds dwRGBBitCount";
            return false;
        }
        if ((pf.r_bit_mask | pf.g_bit_mask | pf.b_bit_mask) == 0) {
            err = "Invalid DDSPixelFormat: RGB bit masks are zero";
            return false;
        }
        if (((pf.r_bit_mask & pf.g_bit_mask) | (pf.r_bit_mask & pf.b_bit_mask) | (pf.g_bit_mask & pf.b_bit_mask) |
             (pf.a_bit_mask & (pf.r_bit_mask | pf.g_bit_mask | pf.b_bit_mask))) != 0) {
            err = "Invalid DDSPixelFormat: channel bit masks overlap";
            return false;
        }
        plan.bpp = pf.rgb_bit_count / 8;
        plan.r = ChannelSpec::make(pf.r_bit_mask);
        plan.g = ChannelSpec::make(pf.g_bit_mask);
        plan.b = ChannelSpec::make(pf.b_bit_mask);
        // Decoder selection: DDPF_RGB + DDPF_ALPHAPIXELS -> RGBADecoder, else RGBDecoder.
        const bool alpha_pixels = (pf.flags & DDPF_ALPHAPIXELS) != 0;
        if (alpha_pixels && pf.a_bit_mask != 0) {
            plan.a = ChannelSpec::make(pf.a_bit_mask);
            plan.format = DdsFormat::UncompressedRgba;
        } else {
            // RGBDecoder is a stub in the reference; here it
            // decodes the RGB masks with opaque alpha (also used when aMask is 0).
            plan.format = DdsFormat::UncompressedRgb;
        }
        return true;
    }

    if ((pf.flags & DDPF_ALPHA) != 0) {
        // AlphaDecoder is a stub in the reference; C++ extension: alpha-only mask.
        if (!valid_bit_count(pf.rgb_bit_count)) {
            err = "Invalid DDSPixelFormat: unsupported dwRGBBitCount " + std::to_string(pf.rgb_bit_count);
            return false;
        }
        const std::uint32_t full = full_mask_for_bits(pf.rgb_bit_count);
        if ((pf.a_bit_mask & ~full) != 0) {
            err = "Invalid DDSPixelFormat: bit mask exceeds dwRGBBitCount";
            return false;
        }
        plan.bpp = pf.rgb_bit_count / 8;
        plan.a = ChannelSpec::make(pf.a_bit_mask != 0 ? pf.a_bit_mask : full);
        plan.alpha_only = true;
        plan.format = DdsFormat::AlphaOnly;
        return true;
    }

    if ((pf.flags & DDPF_LUMINANCE) != 0) {
        // LumDecoder is a stub in the reference; C++ extension: luminance (optionally with alpha).
        if (!valid_bit_count(pf.rgb_bit_count)) {
            err = "Invalid DDSPixelFormat: unsupported dwRGBBitCount " + std::to_string(pf.rgb_bit_count);
            return false;
        }
        const std::uint32_t full = full_mask_for_bits(pf.rgb_bit_count);
        if (((pf.r_bit_mask | pf.g_bit_mask | pf.b_bit_mask | pf.a_bit_mask) & ~full) != 0) {
            err = "Invalid DDSPixelFormat: bit mask exceeds dwRGBBitCount";
            return false;
        }
        plan.bpp = pf.rgb_bit_count / 8;
        // Per D3D9 rules luminance lives in dwRBitMask; tolerate writers that only set
        // dwGBitMask / dwABitMask / nothing at all.
        const std::uint32_t lum_mask =
            pf.r_bit_mask != 0 ? pf.r_bit_mask : (pf.g_bit_mask != 0 ? pf.g_bit_mask : (pf.a_bit_mask != 0 ? pf.a_bit_mask : full));
        plan.lum = ChannelSpec::make(lum_mask);
        const bool alpha_pixels = (pf.flags & DDPF_ALPHAPIXELS) != 0;
        if (alpha_pixels && pf.a_bit_mask != 0 && pf.a_bit_mask != lum_mask)
            plan.a = ChannelSpec::make(pf.a_bit_mask);
        plan.use_lum = true;
        plan.format = DdsFormat::Luminance;
        return true;
    }

    if ((pf.flags & DDPF_YUV) != 0) {
        // YUVDecoder is a stub in the reference too.
        err = "Unsupported DDS format: YUV pixel format is not supported";
        return false;
    }

    err = "Invalid DDSPixelFormat: invalid dwFlags (no known colour space flag)";
    return false;
}

// ---------------------------------------------------------------------------------------
// Header parsing / validation (mirrors Dds.read + DdsHeader.validate + DdsPixelFormat.validate)
// ---------------------------------------------------------------------------------------

bool parse_header_impl(std::span<const std::uint8_t> bytes, DdsHeaderInfo& h, std::string& err)
{
    h = DdsHeaderInfo{};
    if (bytes.size() < 4) {
        err = "Invalid DDS: file too small (" + std::to_string(static_cast<unsigned long long>(bytes.size())) + " bytes)";
        return false;
    }
    if (rd32(bytes.data()) != DDS_MAGIC) {
        err = "Invalid DDS: dwMagic not 'DDS '";
        return false;
    }
    if (bytes.size() < DDS_BASE_HEADER_BYTES) {
        err = "Invalid DDS: truncated header (" + std::to_string(static_cast<unsigned long long>(bytes.size())) +
              " bytes, need 128)";
        return false;
    }

    // Offsets relative to the start of DDS_HEADER (i.e. after the 4-byte magic).
    const std::uint8_t* p = bytes.data() + 4;
    h.size = rd32(p + 0);
    h.flags = rd32(p + 4);
    h.height = rd32(p + 8);
    h.width = rd32(p + 12);
    h.pitch_or_linear_size = rd32(p + 16);
    h.depth = rd32(p + 20);
    h.mip_map_count = rd32(p + 24);
    // dwReserved1[11] at p+28 .. p+71 is not validated (same as the reference).
    DdsPixelFormatInfo& pf = h.pixel_format;
    pf.size = rd32(p + 72);
    pf.flags = rd32(p + 76);
    pf.four_cc = {static_cast<char>(p[80]), static_cast<char>(p[81]), static_cast<char>(p[82]), static_cast<char>(p[83])};
    pf.rgb_bit_count = rd32(p + 84);
    pf.r_bit_mask = rd32(p + 88);
    pf.g_bit_mask = rd32(p + 92);
    pf.b_bit_mask = rd32(p + 96);
    pf.a_bit_mask = rd32(p + 100);
    h.caps = rd32(p + 104);
    h.caps2 = rd32(p + 108);
    h.caps3 = rd32(p + 112);
    h.caps4 = rd32(p + 116);
    h.reserved2 = rd32(p + 120);

    if (h.size != DDS_HEADER_DW_SIZE) {
        err = "Invalid DDSHeader: dwSize not 124";
        return false;
    }
    constexpr std::uint32_t kRequiredFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT;
    if ((h.flags & kRequiredFlags) != kRequiredFlags) {
        err = "Invalid DDSHeader: dwFlags missing required flags";
        return false;
    }
    // The reference performs no dimension checks; these guard allocation/overflow in the C++ decoder.
    if (h.width == 0 || h.height == 0 || h.width > kMaxDimension || h.height > kMaxDimension) {
        err = "Invalid DDSHeader: invalid dimensions " + std::to_string(h.width) + "x" + std::to_string(h.height);
        return false;
    }
    if (pf.size != DDS_PIXELFORMAT_DW_SIZE) {
        err = "Invalid DDSPixelFormat: dwSize not 32";
        return false;
    }
    if (pf.flags == 0) {
        err = "Invalid DDSPixelFormat: dwFlags cannot be empty";
        return false;
    }
    if ((h.caps & DDSCAPS_TEXTURE) == 0) {
        err = "Invalid DDSHeader: dwCaps missing required caps";
        return false;
    }
    // Note: the reference Caps3/Caps4 enums are empty, so its "caps3/caps4
    // empty" checks are effectively no-ops. This decoder enforces the documented rule that
    // these reserved fields must be zero (no real DN texture in the corpus sets them).
    if (h.caps3 != 0) {
        err = "Invalid DDSHeader: dwCaps3 is not empty";
        return false;
    }
    if (h.caps4 != 0) {
        err = "Invalid DDSHeader: dwCaps4 is not empty";
        return false;
    }
    if (h.reserved2 != 0) {
        err = "Invalid DDSHeader: dwReserved2 not zero";
        return false;
    }

    if (pf.is_dx10()) {
        if (bytes.size() < DDS_BASE_HEADER_BYTES + DDS_DX10_HEADER_BYTES) {
            err = "Invalid DDS: truncated DX10 extended header";
            return false;
        }
        const std::uint8_t* d = bytes.data() + DDS_BASE_HEADER_BYTES;
        h.has_dx10_header = true;
        h.dx10.dxgi_format = rd32(d + 0);
        h.dx10.resource_dimension = rd32(d + 4);
        h.dx10.misc_flag = rd32(d + 8);
        h.dx10.array_size = rd32(d + 12);
        h.dx10.misc_flags2 = rd32(d + 16);
    }
    return true;
}

// ---------------------------------------------------------------------------------------
// Block decompression (BcHelper-compatible)
// Pixels are packed 0xAARRGGBB, block pixels indexed [col + row * 4].
// ---------------------------------------------------------------------------------------

// BC1 (DXT1) uses the 3-colour + transparent branch when c0 < c1. BC2 (DXT3) and BC3 (DXT5)
// store alpha separately, so their colour block is ALWAYS 4-colour mode - the reference's
// BcHelper reuses the BC1 helper here, which turns every index-3 colour into opaque black
// (the opaque black slabs / wrong colours seen on DXT3/DXT5 effect textures). Hardware BC2/BC3
// decoding always uses 4 colours, so `bc1_transparent_mode` is false for BC2/BC3.
void decode_bc1_color(const std::uint8_t* b, std::uint32_t* out, bool bc1_transparent_mode) noexcept
{
    const std::uint32_t raw_color0 = rd16(b + 0);
    const std::uint32_t raw_color1 = rd16(b + 2);

    std::uint32_t r0 = (raw_color0 & 0xF800u) >> 11;
    std::uint32_t g0 = (raw_color0 & 0x07E0u) >> 5;
    std::uint32_t b0 = raw_color0 & 0x001Fu;
    std::uint32_t r1 = (raw_color1 & 0xF800u) >> 11;
    std::uint32_t g1 = (raw_color1 & 0x07E0u) >> 5;
    std::uint32_t b1 = raw_color1 & 0x001Fu;

    // Reference: r = r * 256 / 32 & 0xFF (== r << 3), g = g * 256 / 64 & 0xFF (== g << 2).
    // Plain bit-shift expansion, no bit replication - kept identical to the reference.
    r0 = (r0 * 256u / 32u) & 0xFFu;
    r1 = (r1 * 256u / 32u) & 0xFFu;
    g0 = (g0 * 256u / 64u) & 0xFFu;
    g1 = (g1 * 256u / 64u) & 0xFFu;
    b0 = (b0 * 256u / 32u) & 0xFFu;
    b1 = (b1 * 256u / 32u) & 0xFFu;

    std::uint32_t colors[4];
    colors[0] = 0xFF000000u | (r0 << 16) | (g0 << 8) | b0;
    colors[1] = 0xFF000000u | (r1 << 16) | (g1 << 8) | b1;
    if (bc1_transparent_mode && raw_color0 < raw_color1) {
        // BC1 only: 3-colour mode, index 2 = average, index 3 = transparent black.
        colors[2] = 0xFF000000u | (((r0 + r1) / 2u) << 16) | (((g0 + g1) / 2u) << 8) | ((b0 + b1) / 2u);
        colors[3] = 0u;
    } else {
        // 4-colour mode: integer division (truncation), same weights as the reference.
        colors[2] = 0xFF000000u | (((2u * r0 + r1) / 3u) << 16) | (((2u * g0 + g1) / 3u) << 8) | ((2u * b0 + b1) / 3u);
        colors[3] = 0xFF000000u | (((r0 + 2u * r1) / 3u) << 16) | (((g0 + 2u * g1) / 3u) << 8) | ((b0 + 2u * b1) / 3u);
    }

    for (std::uint32_t row = 0; row < 4; ++row) {
        const std::uint32_t row_byte = b[4 + row];
        for (std::uint32_t col = 0; col < 4; ++col)
            out[col + row * 4] = colors[(row_byte >> (2u * col)) & 3u];
    }
}

void decode_bc2_block(const std::uint8_t* b, std::uint32_t* out) noexcept
{
    // Colour half: always 4-colour mode (BC2 has explicit 4-bit alpha, never BC1 punch-through).
    decode_bc1_color(b + 8, out, false);
    for (std::uint32_t row = 0; row < 4; ++row) {
        const std::uint32_t row_short = rd16(b + row * 2);
        for (std::uint32_t col = 0; col < 4; ++col) {
            const std::uint32_t nibble = (row_short >> (4u * col)) & 0xFu;
            // Reference: (nibble) << 28. The nibble lands in the high nibble of the alpha byte
            // (alpha = nibble * 0x10, range 0x00..0xF0) - intentionally kept identical to
            // BcHelper (it does NOT replicate 0xF to 255).
            out[col + row * 4] = (out[col + row * 4] & 0x00FFFFFFu) | (nibble << 28);
        }
    }
}

void decode_bc3_block(const std::uint8_t* b, std::uint32_t* out) noexcept
{
    // Colour half: always 4-colour mode (BC3 alpha is stored separately).
    decode_bc1_color(b + 8, out, false);

    std::uint32_t alpha[8];
    const std::uint32_t a0 = b[0];
    const std::uint32_t a1 = b[1];
    alpha[0] = a0;
    alpha[1] = a1;
    if (a0 > a1) {
        // 8-alpha mode: a0 .. a1 in 7 steps, integer division per term (as in the reference).
        alpha[2] = 6u * a0 / 7u + a1 / 7u;
        alpha[3] = 5u * a0 / 7u + 2u * a1 / 7u;
        alpha[4] = 4u * a0 / 7u + 3u * a1 / 7u;
        alpha[5] = 3u * a0 / 7u + 4u * a1 / 7u;
        alpha[6] = 2u * a0 / 7u + 5u * a1 / 7u;
        alpha[7] = a0 / 7u + 6u * a1 / 7u;
    } else {
        // 6-alpha mode: 4 interpolated values, plus hard 0 and 255.
        alpha[2] = 4u * a0 / 5u + a1 / 5u;
        alpha[3] = 3u * a0 / 5u + 2u * a1 / 5u;
        alpha[4] = 2u * a0 / 5u + 3u * a1 / 5u;
        alpha[5] = a0 / 5u + 4u * a1 / 5u;
        alpha[6] = 0u;
        alpha[7] = 255u;
    }

    // 48 bits of 3-bit indices: pixels 0..7 in the low 24 bits, pixels 8..15 in the next
    // 24 bits, least-significant 3 bits = pixel 0 (same as BcHelper.convert16x3).
    const std::uint32_t row1 = rd24(b + 2);
    const std::uint32_t row2 = rd24(b + 5);
    for (std::uint32_t j = 0; j < 8; ++j) {
        const std::uint32_t i0 = (row1 >> (3u * j)) & 7u;
        const std::uint32_t i1 = (row2 >> (3u * j)) & 7u;
        out[j] = (out[j] & 0x00FFFFFFu) | (alpha[i0] << 24);
        out[j + 8] = (out[j + 8] & 0x00FFFFFFu) | (alpha[i1] << 24);
    }
}

// ---------------------------------------------------------------------------------------
// Level decoding
// ---------------------------------------------------------------------------------------

std::uint64_t level_data_size(const DecodePlan& plan, std::uint32_t w, std::uint32_t h) noexcept
{
    if (plan.compressed) {
        const std::uint64_t bw = (static_cast<std::uint64_t>(w) + 3) / 4;
        const std::uint64_t bh = (static_cast<std::uint64_t>(h) + 3) / 4;
        return bw * bh * plan.block_bytes;
    }
    return static_cast<std::uint64_t>(w) * static_cast<std::uint64_t>(h) * plan.bpp;
}

std::uint32_t mip_dim(std::uint32_t base, std::uint32_t level) noexcept
{
    return level >= 31 ? 1u : std::max<std::uint32_t>(1u, base >> level);
}

void decode_uncompressed_level(const std::uint8_t* src, std::uint32_t w, std::uint32_t h, const DecodePlan& plan,
                               std::vector<std::uint8_t>& out)
{
    out.resize(static_cast<std::size_t>(w) * h * 4);
    std::uint8_t* dst = out.data();
    const std::size_t bpp = plan.bpp;
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint8_t* row = src + static_cast<std::size_t>(y) * w * bpp;
        for (std::uint32_t x = 0; x < w; ++x, dst += 4) {
            const std::uint8_t* px = row + static_cast<std::size_t>(x) * bpp;
            std::uint32_t word = 0;
            switch (bpp) {
            case 1: word = px[0]; break;
            case 2: word = rd16(px); break;
            case 3: word = rd24(px); break;
            default: word = rd32(px); break;
            }
            if (plan.use_lum) {
                const std::uint8_t l = static_cast<std::uint8_t>(plan.lum.extract8(word));
                dst[0] = l;
                dst[1] = l;
                dst[2] = l;
                dst[3] = plan.a.enabled ? static_cast<std::uint8_t>(plan.a.extract8(word)) : 255u;
            } else if (plan.alpha_only) {
                // C++ extension (AlphaDecoder throws). Alpha is replicated into RGB
                // so the mask is visible when previewed as an image.
                const std::uint8_t a = static_cast<std::uint8_t>(plan.a.extract8(word));
                dst[0] = a;
                dst[1] = a;
                dst[2] = a;
                dst[3] = a;
            } else {
                dst[0] = static_cast<std::uint8_t>(plan.r.extract8(word));
                dst[1] = static_cast<std::uint8_t>(plan.g.extract8(word));
                dst[2] = static_cast<std::uint8_t>(plan.b.extract8(word));
                dst[3] = plan.a.enabled ? static_cast<std::uint8_t>(plan.a.extract8(word)) : 255u;
            }
        }
    }
}

void decode_compressed_level(const std::uint8_t* src, std::uint32_t w, std::uint32_t h, const DecodePlan& plan,
                             std::vector<std::uint8_t>& out)
{
    const std::uint32_t block_w = (w + 3) / 4;
    const std::uint32_t block_h = (h + 3) / 4;
    out.resize(static_cast<std::size_t>(w) * h * 4);
    std::uint8_t* const base = out.data();
    const std::uint8_t* p = src;
    std::uint32_t block[16];

    for (std::uint32_t by = 0; by < block_h; ++by) {
        for (std::uint32_t bx = 0; bx < block_w; ++bx, p += plan.block_bytes) {
            switch (plan.format) {
            case DdsFormat::Dxt1: decode_bc1_color(p, block, true); break;
            case DdsFormat::Dxt3: decode_bc2_block(p, block); break;
            case DdsFormat::Dxt5: decode_bc3_block(p, block); break;
            default: break;
            }
            const std::uint32_t x0 = bx * 4;
            const std::uint32_t y0 = by * 4;
            // Edge blocks are cropped to the image (the reference's line decoders overflow their
            // line buffer for widths not divisible by 4; cropping is the safe equivalent).
            const std::uint32_t nx = std::min<std::uint32_t>(4u, w - x0);
            const std::uint32_t ny = std::min<std::uint32_t>(4u, h - y0);
            for (std::uint32_t py = 0; py < ny; ++py) {
                std::uint8_t* dst = base + (static_cast<std::size_t>(y0 + py) * w + x0) * 4;
                const std::uint32_t* srow = block + py * 4;
                for (std::uint32_t px = 0; px < nx; ++px, dst += 4) {
                    const std::uint32_t argb = srow[px];
                    dst[0] = static_cast<std::uint8_t>((argb >> 16) & 0xFFu);
                    dst[1] = static_cast<std::uint8_t>((argb >> 8) & 0xFFu);
                    dst[2] = static_cast<std::uint8_t>(argb & 0xFFu);
                    dst[3] = static_cast<std::uint8_t>((argb >> 24) & 0xFFu);
                }
            }
        }
    }
}

// Same formula as DdsTexture (double accumulation).
std::array<float, 4> compute_average(std::span<const std::uint8_t> rgba) noexcept
{
    double r = 0.0, g = 0.0, b = 0.0, weight = 0.0, alpha_sum = 0.0;
    const std::size_t n = rgba.size() / 4;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint8_t a = rgba[i * 4 + 3];
        alpha_sum += static_cast<double>(a);
        if (a == 0)
            continue;
        r += static_cast<double>(rgba[i * 4 + 0]) * a;
        g += static_cast<double>(rgba[i * 4 + 1]) * a;
        b += static_cast<double>(rgba[i * 4 + 2]) * a;
        weight += static_cast<double>(a);
    }
    std::array<float, 4> avg{};
    if (weight <= 0.0) {
        avg[0] = avg[1] = avg[2] = 0.75f;
    } else {
        avg[0] = static_cast<float>(r / weight / 255.0);
        avg[1] = static_cast<float>(g / weight / 255.0);
        avg[2] = static_cast<float>(b / weight / 255.0);
    }
    avg[3] = n > 0 ? static_cast<float>(alpha_sum / (255.0 * static_cast<double>(n))) : 0.0f;
    return avg;
}

} // namespace

// ---------------------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------------------

std::string_view to_string(DdsFormat format) noexcept
{
    switch (format) {
    case DdsFormat::UncompressedRgba: return "RGBA";
    case DdsFormat::UncompressedRgb: return "RGB";
    case DdsFormat::AlphaOnly: return "A";
    case DdsFormat::Luminance: return "LUMINANCE";
    case DdsFormat::Dxt1: return "DXT1";
    case DdsFormat::Dxt3: return "DXT3";
    case DdsFormat::Dxt5: return "DXT5";
    case DdsFormat::Unknown:
    default: return "UNKNOWN";
    }
}

std::string DdsPixelFormatInfo::four_cc_string() const
{
    std::string s;
    s.reserve(4);
    for (char c : four_cc) {
        const unsigned char u = static_cast<unsigned char>(c);
        s.push_back((u >= 0x20 && u < 0x7F) ? c : '.');
    }
    return s;
}

bool parse_dds_header(std::span<const std::uint8_t> bytes, DdsHeaderInfo& out, std::string* error)
{
    DdsHeaderInfo h;
    std::string err;
    if (!parse_header_impl(bytes, h, err)) {
        if (error != nullptr)
            *error = std::move(err);
        return false;
    }
    out = std::move(h);
    if (error != nullptr)
        error->clear();
    return true;
}

DdsDecodeResult decode_dds(std::span<const std::uint8_t> bytes, const DdsDecodeOptions& options)
{
    DdsDecodeResult result;

    DdsHeaderInfo header;
    std::string err;
    if (!parse_header_impl(bytes, header, err)) {
        result.error = std::move(err);
        return result;
    }

    DecodePlan plan;
    if (!make_plan(header, plan, err)) {
        result.error = std::move(err);
        return result;
    }

    const std::uint64_t data_offset =
        static_cast<std::uint64_t>(DDS_BASE_HEADER_BYTES) + (header.has_dx10_header ? DDS_DX10_HEADER_BYTES : 0);
    const std::uint32_t file_mips = header.declared_mip_count();

    std::uint32_t want_levels = 1;
    if (options.mip_mode == DdsMipMode::All) {
        if (file_mips > kMaxMipLevels) {
            result.error = "Invalid DDSHeader: dwMipMapCount " + std::to_string(file_mips) + " is too large";
            return result;
        }
        want_levels = file_mips;
    }

    // Validate the full requested chain against the input before allocating any pixels.
    const std::uint64_t file_size = bytes.size();
    std::uint64_t offset = data_offset;
    for (std::uint32_t level = 0; level < want_levels; ++level) {
        const std::uint32_t lw = mip_dim(header.width, level);
        const std::uint32_t lh = mip_dim(header.height, level);
        const std::uint64_t need = level_data_size(plan, lw, lh);
        if (need > file_size || offset > file_size - need) {
            result.error = "Invalid DDS: truncated pixel data (mip " + std::to_string(level) + " needs " +
                           std::to_string(static_cast<unsigned long long>(need)) + " bytes at offset " +
                           std::to_string(static_cast<unsigned long long>(offset)) + ", file has " +
                           std::to_string(static_cast<unsigned long long>(file_size)) + " bytes)";
            return result;
        }
        offset += need;
    }

    try {
        DdsImage image;
        image.width = header.width;
        image.height = header.height;
        image.file_mip_count = file_mips;
        image.format = plan.format;
        image.header = header;
        image.mips.reserve(want_levels);

        offset = data_offset;
        for (std::uint32_t level = 0; level < want_levels; ++level) {
            const std::uint32_t lw = mip_dim(header.width, level);
            const std::uint32_t lh = mip_dim(header.height, level);
            const std::uint64_t need = level_data_size(plan, lw, lh);

            DdsMipLevel mip;
            mip.width = lw;
            mip.height = lh;
            const std::uint8_t* src = bytes.data() + offset;
            if (plan.compressed)
                decode_compressed_level(src, lw, lh, plan, mip.rgba);
            else
                decode_uncompressed_level(src, lw, lh, plan, mip.rgba);
            offset += need;
            image.mips.push_back(std::move(mip));
        }
        image.mip_count = static_cast<std::uint32_t>(image.mips.size());
        if (options.compute_average)
            image.average_rgba = compute_average(image.mips[0].rgba);
        else
            image.average_rgba = {0.0f, 0.0f, 0.0f, 0.0f};
        result.image = std::move(image);
    } catch (const std::bad_alloc&) {
        result.image.reset();
        result.error = "Out of memory while decoding DDS image";
    } catch (const std::length_error&) {
        result.image.reset();
        result.error = "DDS image dimensions are too large";
    }
    return result;
}

void rgba_to_bgra_copy(std::span<const std::uint8_t> rgba, std::span<std::uint8_t> bgra) noexcept
{
    const std::size_t n = std::min(rgba.size(), bgra.size());
    const std::size_t pixels = n / 4;
    const std::uint8_t* s = rgba.data();
    std::uint8_t* d = bgra.data();
    for (std::size_t i = 0; i < pixels; ++i, s += 4, d += 4) {
        const std::uint8_t r = s[0], g = s[1], b = s[2], a = s[3];
        d[0] = b;
        d[1] = g;
        d[2] = r;
        d[3] = a;
    }
}

std::vector<std::uint8_t> rgba_to_bgra(std::span<const std::uint8_t> rgba)
{
    std::vector<std::uint8_t> out(rgba.size());
    rgba_to_bgra_copy(rgba, out);
    return out;
}

std::vector<std::uint8_t> to_bgra(const DdsImage& image)
{
    if (image.mips.empty())
        return {};
    return rgba_to_bgra(image.mips[0].rgba);
}

} // namespace dnt::viewers
