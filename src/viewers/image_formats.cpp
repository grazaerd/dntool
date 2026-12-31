#include "viewers/image_formats.hpp"

#include "zlib.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

namespace dnt::viewers {

namespace {

constexpr std::uint64_t kMaxDimension = 16384;
constexpr std::uint64_t kMaxRgbaBytes = 256ull * 1024 * 1024;
constexpr std::uint64_t kMaxRawBytes = 512ull * 1024 * 1024;

std::uint16_t read16le(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}

std::uint16_t read16be(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}

std::uint32_t read32le(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

std::uint32_t read32be(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) | (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
}

bool in_range(std::span<const std::uint8_t> d, std::uint64_t off, std::uint64_t len) noexcept {
    return off <= d.size() && len <= d.size() - off;
}

std::uint8_t scale5(std::uint8_t v) noexcept { return static_cast<std::uint8_t>((v * 255u + 15u) / 31u); }

std::uint8_t clamp8(double v) noexcept {
    if (v <= 0.0) return 0;
    if (v >= 255.0) return 255;
    return static_cast<std::uint8_t>(v + 0.5);
}

bool check_dimensions(std::uint32_t w, std::uint32_t h, std::string& error) {
    if (w == 0 || h == 0) {
        error = "image has zero dimensions";
        return false;
    }
    if (w > kMaxDimension || h > kMaxDimension) {
        error = "image dimensions exceed limit (" + std::to_string(w) + "x" + std::to_string(h) + ")";
        return false;
    }
    const std::uint64_t bytes = static_cast<std::uint64_t>(w) * h * 4u;
    if (bytes > kMaxRgbaBytes) {
        error = "image RGBA8 buffer exceeds 256 MiB";
        return false;
    }
    return true;
}

std::array<float, 4> compute_average_rgba(const std::vector<std::uint8_t>& rgba) noexcept {
    const std::size_t n = rgba.size() / 4;
    if (n == 0) return {0.75f, 0.75f, 0.75f, 0.0f};
    double sr = 0.0, sg = 0.0, sb = 0.0, sa = 0.0, sw = 0.0;
    for (std::size_t i = 0; i < rgba.size(); i += 4) {
        const double a = rgba[i + 3];
        sa += a;
        if (a > 0.0) {
            sr += rgba[i] * a;
            sg += rgba[i + 1] * a;
            sb += rgba[i + 2] * a;
            sw += a;
        }
    }
    const double inv = 1.0 / (static_cast<double>(n) * 255.0);
    if (sw <= 0.0) return {0.75f, 0.75f, 0.75f, static_cast<float>(sa * inv)};
    const double invw = 1.0 / (sw * 255.0);
    return {static_cast<float>(sr * invw), static_cast<float>(sg * invw), static_cast<float>(sb * invw),
            static_cast<float>(sa * inv)};
}

ImageDecodeResult make_result(ImageFormat fmt, std::uint32_t w, std::uint32_t h, std::vector<std::uint8_t> rgba) {
    ImageDecodeResult r;
    r.ok = true;
    r.format = fmt;
    r.width = w;
    r.height = h;
    r.average_rgba = compute_average_rgba(rgba);
    r.rgba = std::move(rgba);
    return r;
}

ImageDecodeResult fail(ImageFormat fmt, std::string error) {
    ImageDecodeResult r;
    r.ok = false;
    r.format = fmt;
    r.error = std::move(error);
    return r;
}

// ---------------------------------------------------------------------------
// TGA
// ---------------------------------------------------------------------------

bool tga_depth_supported(std::uint8_t image_type, std::uint8_t depth) noexcept {
    switch (image_type) {
    case 1:
    case 9:
        return depth == 8;
    case 2:
    case 10:
        return depth == 15 || depth == 16 || depth == 24 || depth == 32;
    case 3:
    case 11:
        return depth == 8 || depth == 16;
    default:
        return false;
    }
}

bool tga_header_looks_valid(std::span<const std::uint8_t> d) noexcept {
    if (d.size() < 18) return false;
    const std::uint8_t cmap_type = d[1];
    const std::uint8_t image_type = d[2];
    const std::uint8_t cmap_depth = d[7];
    const std::uint16_t w = read16le(d.data() + 12);
    const std::uint16_t h = read16le(d.data() + 14);
    const std::uint8_t depth = d[16];
    if (cmap_type > 1 || w == 0 || h == 0) return false;
    if (cmap_type == 1 && !(cmap_depth == 15 || cmap_depth == 16 || cmap_depth == 24 || cmap_depth == 32)) {
        return false;
    }
    const bool colormapped = image_type == 1 || image_type == 9;
    if (colormapped && cmap_type != 1) return false;
    return tga_depth_supported(image_type, depth);
}

std::array<std::uint8_t, 4> tga_pixel(std::span<const std::uint8_t> p, int depth, bool has_alpha,
                                      const std::vector<std::array<std::uint8_t, 4>>& palette,
                                      bool colormapped, bool grayscale, bool& ok) noexcept {
    std::array<std::uint8_t, 4> out{0, 0, 0, 255};
    ok = true;
    if (colormapped) {
        if (p.empty() || p[0] >= palette.size()) {
            ok = false;
            return out;
        }
        return palette[p[0]];
    }
    if (grayscale) {
        if (depth == 16) {
            if (p.size() < 2) { ok = false; return out; }
            out = {p[0], p[0], p[0], has_alpha ? p[1] : std::uint8_t{255}};
        } else {
            if (p.empty()) { ok = false; return out; }
            out = {p[0], p[0], p[0], 255};
        }
        return out;
    }
    if (depth == 15 || depth == 16) {
        if (p.size() < 2) { ok = false; return out; }
        const std::uint16_t v = read16le(p.data());
        out = {scale5(static_cast<std::uint8_t>((v >> 10) & 31u)),
               scale5(static_cast<std::uint8_t>((v >> 5) & 31u)),
               scale5(static_cast<std::uint8_t>(v & 31u)),
               (has_alpha && depth == 16) ? static_cast<std::uint8_t>((v >> 15) & 1u ? 255 : 0)
                                          : std::uint8_t{255}};
    } else if (depth == 24) {
        if (p.size() < 3) { ok = false; return out; }
        out = {p[2], p[1], p[0], 255};
    } else if (depth == 32) {
        if (p.size() < 4) { ok = false; return out; }
        out = {p[2], p[1], p[0], has_alpha ? p[3] : std::uint8_t{255}};
    } else {
        ok = false;
    }
    return out;
}

ImageDecodeResult decode_tga(std::span<const std::uint8_t> d) {
    constexpr ImageFormat fmt = ImageFormat::Tga;
    if (!in_range(d, 0, 18)) return fail(fmt, "TGA header truncated (need 18 bytes)");

    const std::uint8_t id_len = d[0];
    const std::uint8_t cmap_type = d[1];
    const std::uint8_t image_type = d[2];
    const std::uint16_t cmap_len = read16le(d.data() + 5);
    const std::uint8_t cmap_depth = d[7];
    const std::uint16_t w = read16le(d.data() + 12);
    const std::uint16_t h = read16le(d.data() + 14);
    const std::uint8_t depth = d[16];
    const std::uint8_t desc = d[17];

    std::string error;
    if (!check_dimensions(w, h, error)) return fail(fmt, "TGA: " + error);
    if (cmap_type > 1) return fail(fmt, "TGA: unsupported color map type " + std::to_string(cmap_type));
    if (!tga_depth_supported(image_type, depth)) {
        return fail(fmt, "TGA: unsupported image type " + std::to_string(image_type) + " / depth " +
                             std::to_string(depth));
    }

    const bool rle = image_type >= 9;
    const bool colormapped = image_type == 1 || image_type == 9;
    const bool grayscale = image_type == 3 || image_type == 11;
    if (colormapped && cmap_type != 1) return fail(fmt, "TGA: colormapped image without a color map");

    const std::size_t pixel_bytes = colormapped ? 1u : (depth <= 8 ? 1u : (depth <= 16 ? 2u : (depth == 24 ? 3u : 4u)));
    const bool has_alpha = (desc & 0x0Fu) != 0;
    const bool top_to_bottom = (desc & 0x20u) != 0;
    const bool right_to_left = (desc & 0x40u) != 0;

    std::uint64_t pos = 18;
    if (!in_range(d, pos, id_len)) return fail(fmt, "TGA: truncated image ID field");
    pos += id_len;

    std::vector<std::array<std::uint8_t, 4>> palette;
    if (cmap_type == 1) {
        if (!(cmap_depth == 15 || cmap_depth == 16 || cmap_depth == 24 || cmap_depth == 32)) {
            return fail(fmt, "TGA: unsupported color map entry depth " + std::to_string(cmap_depth));
        }
        if (cmap_len == 0) return fail(fmt, "TGA: empty color map");
        const std::uint64_t entry_bytes = (cmap_depth + 7u) / 8u;
        const std::uint64_t table_bytes = static_cast<std::uint64_t>(cmap_len) * entry_bytes;
        if (!in_range(d, pos, table_bytes)) return fail(fmt, "TGA: truncated color map");
        palette.resize(cmap_len);
        for (std::uint32_t i = 0; i < cmap_len; ++i) {
            const std::uint8_t* e = d.data() + pos + i * entry_bytes;
            if (cmap_depth == 15 || cmap_depth == 16) {
                const std::uint16_t v = read16le(e);
                palette[i] = {scale5(static_cast<std::uint8_t>((v >> 10) & 31u)),
                              scale5(static_cast<std::uint8_t>((v >> 5) & 31u)),
                              scale5(static_cast<std::uint8_t>(v & 31u)),
                              (has_alpha && cmap_depth == 16) ? static_cast<std::uint8_t>((v >> 15) & 1u ? 255 : 0)
                                                              : std::uint8_t{255}};
            } else if (cmap_depth == 24) {
                palette[i] = {e[2], e[1], e[0], 255};
            } else {
                palette[i] = {e[2], e[1], e[0], has_alpha ? e[3] : std::uint8_t{255}};
            }
        }
        pos += table_bytes;
    }

    if (!rle && !in_range(d, pos, static_cast<std::uint64_t>(w) * h * pixel_bytes)) {
        return fail(fmt, "TGA: truncated pixel data");
    }

    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4u);
    std::size_t src_pos = static_cast<std::size_t>(pos);
    std::array<std::uint8_t, 4> rle_value{0, 0, 0, 255};
    int rle_remaining = 0;
    bool packet_raw = true;

    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint32_t out_y = top_to_bottom ? y : (h - 1u - y);
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t out_x = right_to_left ? (w - 1u - x) : x;
            if (rle_remaining == 0) {
                if (rle) {
                    if (src_pos >= d.size()) return fail(fmt, "TGA: truncated RLE packet header");
                    const std::uint8_t header = d[src_pos++];
                    packet_raw = (header & 0x80u) == 0;
                    rle_remaining = packet_raw ? (header + 1) : ((header & 0x7Fu) + 1);
                    if (!packet_raw) {
                        if (!in_range(d, src_pos, pixel_bytes)) return fail(fmt, "TGA: truncated RLE packet pixel");
                        bool ok = false;
                        rle_value = tga_pixel(d.subspan(src_pos, pixel_bytes), depth, has_alpha, palette,
                                              colormapped, grayscale, ok);
                        if (!ok) return fail(fmt, "TGA: invalid color map index in RLE packet");
                        src_pos += pixel_bytes;
                    }
                } else {
                    packet_raw = true;
                    rle_remaining = 1;
                }
            }
            std::array<std::uint8_t, 4> px = rle_value;
            if (packet_raw) {
                if (!in_range(d, src_pos, pixel_bytes)) return fail(fmt, "TGA: truncated pixel data");
                bool ok = false;
                px = tga_pixel(d.subspan(src_pos, pixel_bytes), depth, has_alpha, palette, colormapped, grayscale, ok);
                if (!ok) return fail(fmt, "TGA: invalid color map index");
                src_pos += pixel_bytes;
            }
            const std::size_t dst = (static_cast<std::size_t>(out_y) * w + out_x) * 4u;
            rgba[dst] = px[0];
            rgba[dst + 1] = px[1];
            rgba[dst + 2] = px[2];
            rgba[dst + 3] = px[3];
            --rle_remaining;
        }
    }
    return make_result(fmt, w, h, std::move(rgba));
}

// ---------------------------------------------------------------------------
// BMP
// ---------------------------------------------------------------------------

struct RgbMask {
    std::uint32_t r = 0, g = 0, b = 0, a = 0;
};

std::uint8_t extract_masked(std::uint32_t value, std::uint32_t mask) noexcept {
    if (mask == 0) return 0;
    const int shift = std::countr_zero(mask);
    const int width = std::popcount(mask);
    // Non-contiguous masks are rejected by validate_masks before this is called.
    std::uint32_t v = (value & mask) >> shift;
    if (width >= 8) return static_cast<std::uint8_t>(v >> (width - 8));
    return static_cast<std::uint8_t>((v * 255u + ((1u << width) - 1u) / 2u) / ((1u << width) - 1u));
}

bool is_contiguous_mask(std::uint32_t m) noexcept {
    if (m == 0) return true;
    const int shift = std::countr_zero(m);
    const std::uint32_t shifted = m >> shift;
    return (shifted & (shifted + 1u)) == 0;
}

bool validate_masks(RgbMask m) noexcept {
    if (m.r == 0 || m.g == 0 || m.b == 0) return false;
    if (!is_contiguous_mask(m.r) || !is_contiguous_mask(m.g) || !is_contiguous_mask(m.b) ||
        !is_contiguous_mask(m.a)) {
        return false;
    }
    if ((m.r & m.g) || (m.r & m.b) || (m.g & m.b)) return false;
    if (m.a && ((m.a & m.r) || (m.a & m.g) || (m.a & m.b))) return false;
    return true;
}

ImageDecodeResult decode_bmp(std::span<const std::uint8_t> d) {
    constexpr ImageFormat fmt = ImageFormat::Bmp;
    if (!in_range(d, 0, 14) || d[0] != 'B' || d[1] != 'M') return fail(fmt, "BMP: missing 'BM' signature");
    const std::uint32_t pixel_offset = read32le(d.data() + 10);
    if (!in_range(d, 14, 4)) return fail(fmt, "BMP: missing DIB header size");
    const std::uint64_t dib_off = 14;
    const std::uint32_t dib_size = read32le(d.data() + dib_off);

    bool core_header = false;
    std::int64_t width_s = 0, height_s = 0;
    std::uint16_t planes = 0, bpp = 0;
    std::uint32_t compression = 0, clr_used = 0;
    std::uint64_t palette_off = 0, palette_entry_size = 0, palette_max = 0;

    if (dib_size == 12) {
        core_header = true;
        if (!in_range(d, dib_off, 12)) return fail(fmt, "BMP: truncated BITMAPCOREHEADER");
        width_s = read16le(d.data() + 18);
        height_s = read16le(d.data() + 20);
        planes = read16le(d.data() + 22);
        bpp = read16le(d.data() + 24);
        palette_off = dib_off + 12;
        palette_entry_size = 3;
        palette_max = 256;
    } else if (dib_size >= 40) {
        if (!in_range(d, dib_off, 40)) return fail(fmt, "BMP: truncated BITMAPINFOHEADER");
        width_s = static_cast<std::int32_t>(read32le(d.data() + 18));
        height_s = static_cast<std::int32_t>(read32le(d.data() + 22));
        planes = read16le(d.data() + 26);
        bpp = read16le(d.data() + 28);
        compression = read32le(d.data() + 30);
        clr_used = read32le(d.data() + 46);
        if (dib_size > kMaxRawBytes) return fail(fmt, "BMP: DIB header size is too large");
        if (!in_range(d, dib_off, dib_size)) return fail(fmt, "BMP: truncated DIB header");
        palette_off = dib_off + dib_size;
        palette_entry_size = 4;
        palette_max = 256;
    } else {
        return fail(fmt, "BMP: unsupported DIB header size " + std::to_string(dib_size));
    }

    if (planes != 1) return fail(fmt, "BMP: planes must be 1");
    if (width_s <= 0 || height_s == 0 || height_s == std::numeric_limits<std::int32_t>::min()) {
        return fail(fmt, "BMP: invalid dimensions");
    }
    const bool top_down = height_s < 0;
    const std::uint32_t w = static_cast<std::uint32_t>(width_s);
    const std::uint32_t h = static_cast<std::uint32_t>(top_down ? -height_s : height_s);
    std::string error;
    if (!check_dimensions(w, h, error)) return fail(fmt, "BMP: " + error);

    if (compression != 0 && compression != 3) {
        return fail(fmt, "BMP: unsupported compression " + std::to_string(compression));
    }
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) {
        return fail(fmt, "BMP: unsupported bit depth " + std::to_string(bpp));
    }
    if (core_header && compression != 0) return fail(fmt, "BMP: core header requires BI_RGB");

    RgbMask masks{};
    if (compression == 3) {
        if (bpp != 16 && bpp != 32) return fail(fmt, "BMP: BI_BITFIELDS requires 16 or 32 bpp");
        const bool has_alpha_mask = dib_size >= 108; // BITMAPV4/V5 header includes the alpha mask
        const std::uint64_t mask_bytes = has_alpha_mask ? 16u : 12u;
        // BITMAPINFOHEADER (40) stores the 3 masks immediately after the header.
        std::uint64_t mask_off = (dib_size >= 52) ? (dib_off + 40) : (dib_off + dib_size);
        if (!in_range(d, mask_off, mask_bytes)) return fail(fmt, "BMP: truncated bitfield masks");
        masks.r = read32le(d.data() + mask_off);
        masks.g = read32le(d.data() + mask_off + 4);
        masks.b = read32le(d.data() + mask_off + 8);
        masks.a = has_alpha_mask ? read32le(d.data() + mask_off + 12) : 0;
        if (!validate_masks(masks)) return fail(fmt, "BMP: invalid bitfield masks");
        if (dib_size < 52) palette_off += 12;
    }

    std::vector<std::array<std::uint8_t, 4>> palette;
    if (bpp <= 8) {
        std::uint64_t count = clr_used ? clr_used : (1ull << bpp);
        count = std::min<std::uint64_t>(count, palette_max);
        if (count == 0) return fail(fmt, "BMP: empty palette");
        if (!in_range(d, palette_off, count * palette_entry_size)) {
            return fail(fmt, "BMP: truncated palette");
        }
        palette.resize(static_cast<std::size_t>(count));
        for (std::size_t i = 0; i < palette.size(); ++i) {
            const std::uint8_t* e = d.data() + palette_off + i * palette_entry_size;
            palette[i] = core_header ? std::array<std::uint8_t, 4>{e[2], e[1], e[0], 255}
                                     : std::array<std::uint8_t, 4>{e[2], e[1], e[0], e[3]};
        }
    }

    const std::uint64_t stride = ((static_cast<std::uint64_t>(w) * bpp + 31u) / 32u) * 4u;
    if (!in_range(d, pixel_offset, stride * h)) return fail(fmt, "BMP: truncated pixel data");

    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(w) * h * 4u);
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint32_t file_y = top_down ? y : (h - 1u - y);
        const std::uint8_t* row = d.data() + pixel_offset + static_cast<std::uint64_t>(file_y) * stride;
        for (std::uint32_t x = 0; x < w; ++x) {
            std::array<std::uint8_t, 4> px{0, 0, 0, 255};
            switch (bpp) {
            case 1:
            case 4: {
                const std::uint32_t bits_per_px = bpp;
                const std::uint32_t px_per_byte = 8u / bits_per_px;
                const std::uint8_t b = row[x / px_per_byte];
                const std::uint32_t shift = 8u - bits_per_px * (1u + (x % px_per_byte));
                const std::uint32_t idx = (b >> shift) & ((1u << bits_per_px) - 1u);
                if (idx >= palette.size()) return fail(fmt, "BMP: palette index out of range");
                px = palette[idx];
                break;
            }
            case 8: {
                if (row[x] >= palette.size()) return fail(fmt, "BMP: palette index out of range");
                px = palette[row[x]];
                break;
            }
            case 16: {
                const std::uint32_t v = read16le(row + x * 2u);
                if (compression == 3) {
                    px = {extract_masked(v, masks.r), extract_masked(v, masks.g), extract_masked(v, masks.b),
                          masks.a ? extract_masked(v, masks.a) : std::uint8_t{255}};
                } else {
                    px = {scale5(static_cast<std::uint8_t>((v >> 10) & 31u)),
                          scale5(static_cast<std::uint8_t>((v >> 5) & 31u)),
                          scale5(static_cast<std::uint8_t>(v & 31u)), 255};
                }
                break;
            }
            case 24: {
                const std::uint8_t* p = row + x * 3u;
                px = {p[2], p[1], p[0], 255};
                break;
            }
            case 32: {
                const std::uint32_t v = read32le(row + x * 4u);
                if (compression == 3) {
                    px = {extract_masked(v, masks.r), extract_masked(v, masks.g), extract_masked(v, masks.b),
                          masks.a ? extract_masked(v, masks.a) : std::uint8_t{255}};
                } else {
                    const std::uint8_t* p = row + x * 4u;
                    px = {p[2], p[1], p[0], p[3]};
                }
                break;
            }
            default:
                return fail(fmt, "BMP: unsupported bit depth");
            }
            const std::size_t dst = (static_cast<std::size_t>(y) * w + x) * 4u;
            rgba[dst] = px[0];
            rgba[dst + 1] = px[1];
            rgba[dst + 2] = px[2];
            rgba[dst + 3] = px[3];
        }
    }
    return make_result(fmt, w, h, std::move(rgba));
}

// ---------------------------------------------------------------------------
// PNG
// ---------------------------------------------------------------------------

std::uint32_t crc32_bytes(const std::uint8_t* data, std::size_t len) noexcept {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t n = 0; n < 256; ++n) {
            std::uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            t[n] = c;
        }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < len; ++i) c = table[(c ^ data[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

std::uint8_t paeth_predictor(int a, int b, int c) noexcept {
    const int p = a + b - c;
    const int pa = std::abs(p - a);
    const int pb = std::abs(p - b);
    const int pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return static_cast<std::uint8_t>(a);
    return (pb <= pc) ? static_cast<std::uint8_t>(b) : static_cast<std::uint8_t>(c);
}

struct PngInfo {
    std::uint32_t width = 0, height = 0;
    std::uint8_t bit_depth = 0, color_type = 0, compression = 0, filter = 0, interlace = 0;
    std::vector<std::uint8_t> palette; // RGB triples
    std::vector<std::uint8_t> trns;    // palette alpha bytes, or 2/6-byte color key
    std::vector<std::uint8_t> idat;
};

ImageDecodeResult decode_png(std::span<const std::uint8_t> d) {
    constexpr ImageFormat fmt = ImageFormat::Png;
    static constexpr std::array<std::uint8_t, 8> kSignature{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (!in_range(d, 0, 8) || !std::equal(kSignature.begin(), kSignature.end(), d.begin())) {
        return fail(fmt, "PNG: invalid signature");
    }

    PngInfo info;
    bool saw_ihdr = false, saw_iend = false, saw_idat = false;
    std::size_t off = 8;
    while (off < d.size()) {
        if (!in_range(d, off, 12)) return fail(fmt, "PNG: truncated chunk header");
        const std::uint32_t len = read32be(d.data() + off);
        const std::uint8_t* type = d.data() + off + 4;
        const std::uint64_t data_off = off + 8;
        if (len > kMaxRawBytes || !in_range(d, data_off, static_cast<std::uint64_t>(len) + 4u)) {
            return fail(fmt, "PNG: truncated chunk data");
        }
        const std::uint32_t want_crc = read32be(d.data() + data_off + len);
        const std::uint32_t got_crc = crc32_bytes(type, static_cast<std::size_t>(len) + 4u);
        if (want_crc != got_crc) return fail(fmt, "PNG: CRC mismatch in chunk");
        const std::span<const std::uint8_t> chunk(d.data() + data_off, len);

        const bool is_ihdr = std::memcmp(type, "IHDR", 4) == 0;
        if (!saw_ihdr && !is_ihdr) return fail(fmt, "PNG: first chunk is not IHDR");
        if (saw_iend) return fail(fmt, "PNG: data after IEND");

        if (is_ihdr) {
            if (saw_ihdr || len != 13) return fail(fmt, "PNG: invalid IHDR chunk");
            info.width = read32be(chunk.data());
            info.height = read32be(chunk.data() + 4);
            info.bit_depth = chunk[8];
            info.color_type = chunk[9];
            info.compression = chunk[10];
            info.filter = chunk[11];
            info.interlace = chunk[12];
            saw_ihdr = true;
        } else if (std::memcmp(type, "PLTE", 4) == 0) {
            if (saw_idat || len == 0 || len % 3 != 0 || len > 256 * 3) {
                return fail(fmt, "PNG: invalid PLTE chunk");
            }
            info.palette.assign(chunk.begin(), chunk.end());
        } else if (std::memcmp(type, "tRNS", 4) == 0) {
            if (saw_idat) return fail(fmt, "PNG: invalid tRNS chunk");
            info.trns.assign(chunk.begin(), chunk.end());
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            saw_idat = true;
            info.idat.insert(info.idat.end(), chunk.begin(), chunk.end());
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            if (len != 0) return fail(fmt, "PNG: invalid IEND chunk");
            saw_iend = true;
            break;
        }
        off = static_cast<std::size_t>(data_off + len + 4u);
    }
    if (!saw_ihdr) return fail(fmt, "PNG: missing IHDR");
    if (!saw_idat) return fail(fmt, "PNG: missing IDAT");

    std::string error;
    if (!check_dimensions(info.width, info.height, error)) return fail(fmt, "PNG: " + error);
    if (info.interlace != 0) return fail(fmt, "PNG: interlaced (Adam7) images are not supported");
    if (info.compression != 0 || info.filter != 0) return fail(fmt, "PNG: unsupported compression or filter method");
    if (info.bit_depth != 8 && info.bit_depth != 16) {
        return fail(fmt, "PNG: unsupported bit depth " + std::to_string(info.bit_depth));
    }
    int channels = 0;
    switch (info.color_type) {
    case 0: channels = 1; break;
    case 2: channels = 3; break;
    case 3: channels = 1; break;
    case 4: channels = 2; break;
    case 6: channels = 4; break;
    default: return fail(fmt, "PNG: unsupported color type " + std::to_string(info.color_type));
    }
    if (info.color_type == 3 && info.palette.empty()) return fail(fmt, "PNG: palette image without PLTE");

    const std::size_t bpp = static_cast<std::size_t>(channels) * (info.bit_depth / 8u);
    const std::uint64_t stride = static_cast<std::uint64_t>(info.width) * bpp;
    const std::uint64_t raw_size = static_cast<std::uint64_t>(info.height) * (1u + stride);
    if (raw_size > kMaxRawBytes) return fail(fmt, "PNG: uncompressed data exceeds limit");

    std::vector<std::uint8_t> raw(static_cast<std::size_t>(raw_size));
    // PNG IDAT is a zlib stream (RFC 1950); try zlib inflate first (all real PNGs), then raw
    // DEFLATE (-MAX_WBITS) as a tolerant fallback.
    auto try_inflate = [&](int windowBits) -> bool {
        z_stream zs{};
        if (inflateInit2(&zs, windowBits) != Z_OK) return false;
        zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(info.idat.data()));
        zs.avail_in = static_cast<uInt>(info.idat.size());
        zs.next_out = reinterpret_cast<Bytef*>(raw.data());
        zs.avail_out = static_cast<uInt>(raw.size());
        const int ret = inflate(&zs, Z_FINISH);
        const bool ok = (ret == Z_STREAM_END && zs.total_out == raw.size());
        inflateEnd(&zs);
        return ok;
    };
    if (!try_inflate(MAX_WBITS) && !try_inflate(-MAX_WBITS)) {
        return fail(fmt, "PNG: IDAT decompression failed");
    }

    // Undo per-scanline filters in place.
    for (std::uint32_t y = 0; y < info.height; ++y) {
        std::uint8_t* cur = raw.data() + static_cast<std::uint64_t>(y) * (1u + stride);
        const std::uint8_t filter_type = cur[0];
        const std::uint8_t* prev = (y > 0) ? (raw.data() + static_cast<std::uint64_t>(y - 1u) * (1u + stride))
                                           : nullptr;
        std::uint8_t* row = cur + 1;
        for (std::uint64_t i = 0; i < stride; ++i) {
            const int a = (i >= bpp) ? row[i - bpp] : 0;
            const int b = prev ? prev[1 + i] : 0;
            const int c = (prev && i >= bpp) ? prev[1 + i - bpp] : 0;
            switch (filter_type) {
            case 0: break;
            case 1: row[i] = static_cast<std::uint8_t>(row[i] + a); break;
            case 2: row[i] = static_cast<std::uint8_t>(row[i] + b); break;
            case 3: row[i] = static_cast<std::uint8_t>(row[i] + ((a + b) / 2)); break;
            case 4: row[i] = static_cast<std::uint8_t>(row[i] + paeth_predictor(a, b, c)); break;
            default: return fail(fmt, "PNG: unknown scanline filter " + std::to_string(filter_type));
            }
        }
    }

    // Palette / color-key transparency.
    std::array<std::uint8_t, 256> pal_alpha{};
    pal_alpha.fill(255);
    int key_r = -1, key_g = -1, key_b = -1;
    if (info.color_type == 3) {
        if (!info.trns.empty() && info.trns.size() > info.palette.size() / 3) {
            return fail(fmt, "PNG: tRNS has more entries than PLTE");
        }
        for (std::size_t i = 0; i < info.trns.size(); ++i) pal_alpha[i] = info.trns[i];
    } else if (!info.trns.empty()) {
        if (info.color_type == 0 && info.trns.size() == 2) {
            key_r = key_g = key_b = read16be(info.trns.data());
        } else if (info.color_type == 2 && info.trns.size() == 6) {
            key_r = read16be(info.trns.data());
            key_g = read16be(info.trns.data() + 2);
            key_b = read16be(info.trns.data() + 4);
        } else {
            return fail(fmt, "PNG: invalid tRNS chunk length");
        }
    }

    const int sample_step = info.bit_depth / 8;
    auto sample = [&](const std::uint8_t* p, int idx) -> int {
        return (sample_step == 2) ? read16be(p + idx * 2) : p[idx];
    };
    auto sample8 = [&](const std::uint8_t* p, int idx) -> std::uint8_t {
        return static_cast<std::uint8_t>(sample(p, idx) >> (info.bit_depth - 8));
    };

    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(info.width) * info.height * 4u);
    for (std::uint32_t y = 0; y < info.height; ++y) {
        const std::uint8_t* row = raw.data() + static_cast<std::uint64_t>(y) * (1u + stride) + 1;
        for (std::uint32_t x = 0; x < info.width; ++x) {
            const std::uint8_t* p = row + static_cast<std::uint64_t>(x) * bpp;
            std::array<std::uint8_t, 4> px{0, 0, 0, 255};
            switch (info.color_type) {
            case 0: {
                const std::uint8_t v = sample8(p, 0);
                px = {v, v, v, (key_r >= 0 && sample(p, 0) == key_r) ? std::uint8_t{0} : std::uint8_t{255}};
                break;
            }
            case 2: {
                px = {sample8(p, 0), sample8(p, 1), sample8(p, 2), 255};
                if (key_r >= 0 && sample(p, 0) == key_r && sample(p, 1) == key_g && sample(p, 2) == key_b) {
                    px[3] = 0;
                }
                break;
            }
            case 3: {
                const std::uint32_t idx = p[0];
                if (idx >= info.palette.size() / 3) return fail(fmt, "PNG: palette index out of range");
                px = {info.palette[idx * 3], info.palette[idx * 3 + 1], info.palette[idx * 3 + 2], pal_alpha[idx]};
                break;
            }
            case 4:
                px = {sample8(p, 0), sample8(p, 0), sample8(p, 0), sample8(p, 1)};
                break;
            case 6:
                px = {sample8(p, 0), sample8(p, 1), sample8(p, 2), sample8(p, 3)};
                break;
            default:
                return fail(fmt, "PNG: unsupported color type");
            }
            const std::size_t dst = (static_cast<std::size_t>(y) * info.width + x) * 4u;
            rgba[dst] = px[0];
            rgba[dst + 1] = px[1];
            rgba[dst + 2] = px[2];
            rgba[dst + 3] = px[3];
        }
    }
    return make_result(fmt, info.width, info.height, std::move(rgba));
}

// ---------------------------------------------------------------------------
// Baseline JPEG
// ---------------------------------------------------------------------------

constexpr std::array<std::uint8_t, 64> kJpegZigzag{
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

struct JpegHuff {
    std::array<int, 17> count{};       // symbols per code length 1..16
    std::array<int, 17> first{};       // first symbol index in `symbols` for each length
    std::array<int, 17> min_code{};    // canonical starting code for each length
    std::array<std::uint8_t, 256> symbols{};
    bool valid = false;
};

bool build_huff(JpegHuff& h, std::span<const std::uint8_t> seg) noexcept {
    h = JpegHuff{};
    if (seg.size() < 16) return false; // 16 count bytes followed by `total` symbols
    int total = 0;
    int code = 0;
    for (int len = 1; len <= 16; ++len) {
        h.count[len] = seg[len - 1];
        h.first[len] = total;
        h.min_code[len] = code;
        total += h.count[len];
        code += h.count[len];
        if (total > 256 || code > (1 << len)) return false;
        code <<= 1;
    }
    if (seg.size() != static_cast<std::size_t>(16 + total)) return false;
    std::memcpy(h.symbols.data(), seg.data() + 16, static_cast<std::size_t>(total));
    h.valid = true;
    return true;
}

struct JpegBitReader {
    std::span<const std::uint8_t> data;
    std::size_t pos = 0;
    std::uint32_t bitbuf = 0;
    int bitcnt = 0;
    int pending_marker = 0; // 0xFF was followed by this non-zero marker byte
    bool marker_seen = false;

    int read_bit() noexcept {
        if (bitcnt == 0) {
            if (marker_seen || pos >= data.size()) return -1;
            std::uint8_t b = data[pos++];
            if (b == 0xFF) {
                while (pos < data.size() && data[pos] == 0xFF) ++pos; // 0xFF fill bytes
                if (pos >= data.size()) return -1;
                const std::uint8_t b2 = data[pos];
                if (b2 == 0x00) {
                    ++pos;
                } else {
                    marker_seen = true;
                    pending_marker = b2;
                    return -1;
                }
            }
            bitbuf = b;
            bitcnt = 8;
        }
        --bitcnt;
        return static_cast<int>((bitbuf >> bitcnt) & 1u);
    }

    int receive(int n) noexcept {
        int v = 0;
        for (int i = 0; i < n; ++i) {
            const int b = read_bit();
            if (b < 0) return -1;
            v = (v << 1) | b;
        }
        return v;
    }

    void align() noexcept {
        bitbuf = 0;
        bitcnt = 0;
    }
};

int huff_decode(const JpegHuff& h, JpegBitReader& br, bool& ok) noexcept {
    ok = true;
    int code = 0;
    for (int len = 1; len <= 16; ++len) {
        const int bit = br.read_bit();
        if (bit < 0) {
            ok = false;
            return -1;
        }
        code = (code << 1) | bit;
        const int idx = code - h.min_code[len];
        if (idx >= 0 && idx < h.count[len]) return h.symbols[h.first[len] + idx];
    }
    ok = false;
    return -1;
}

int jpeg_extend(int v, int bits) noexcept {
    if (bits == 0) return 0;
    if (v < (1 << (bits - 1))) v -= (1 << bits) - 1;
    return v;
}

void jpeg_idct(const std::array<double, 64>& natural, std::array<std::uint8_t, 64>& out) noexcept {
    static constexpr double kPi = 3.14159265358979323846;
    std::array<double, 64> tmp{};
    for (int row = 0; row < 8; ++row) {
        std::array<double, 8> in{}, res{};
        for (int k = 0; k < 8; ++k) in[k] = natural[row * 8 + k];
        for (int x = 0; x < 8; ++x) {
            double s = 0.0;
            for (int k = 0; k < 8; ++k) {
                const double c = (k == 0) ? 0.70710678118654752440 : 1.0;
                s += 0.5 * c * std::cos((2.0 * x + 1.0) * k * kPi / 16.0) * in[k];
            }
            res[x] = s;
        }
        for (int x = 0; x < 8; ++x) tmp[row * 8 + x] = res[x];
    }
    for (int x = 0; x < 8; ++x) {
        std::array<double, 8> in{}, res{};
        for (int row = 0; row < 8; ++row) in[row] = tmp[row * 8 + x];
        for (int y = 0; y < 8; ++y) {
            double s = 0.0;
            for (int row = 0; row < 8; ++row) {
                const double c = (row == 0) ? 0.70710678118654752440 : 1.0;
                s += 0.5 * c * std::cos((2.0 * y + 1.0) * row * kPi / 16.0) * in[row];
            }
            res[y] = s;
        }
        for (int y = 0; y < 8; ++y) out[y * 8 + x] = clamp8(res[y] + 128.0);
    }
}

struct JpegComponent {
    std::uint8_t id = 0;
    std::uint8_t h = 1, v = 1;
    std::uint8_t quant_id = 0, dc_table = 0, ac_table = 0;
    int dc_pred = 0;
    std::vector<std::uint8_t> samples;
    std::uint32_t stride = 0;
};

ImageDecodeResult decode_jpeg(std::span<const std::uint8_t> d) {
    constexpr ImageFormat fmt = ImageFormat::Jpeg;
    if (!in_range(d, 0, 4) || d[0] != 0xFF || d[1] != 0xD8 || d[2] != 0xFF) {
        return fail(fmt, "JPEG: missing SOI marker");
    }

    std::array<std::array<int, 64>, 4> quant{};
    std::array<JpegHuff, 4> dc_huff{}, ac_huff{};
    std::vector<JpegComponent> comps;
    std::uint32_t width = 0, height = 0;
    std::uint32_t restart_interval = 0;
    bool saw_sof = false, saw_sos = false;

    std::size_t off = 2;
    while (off < d.size()) {
        if (d[off] != 0xFF) return fail(fmt, "JPEG: expected marker prefix 0xFF");
        while (off < d.size() && d[off] == 0xFF) ++off;
        if (off >= d.size()) return fail(fmt, "JPEG: truncated marker");
        const std::uint8_t marker = d[off++];
        if (marker == 0xD9) break; // EOI
        if (marker == 0xD8 || (marker >= 0xD0 && marker <= 0xD7) || marker == 0x01) {
            continue; // standalone markers outside a scan
        }
        if (!in_range(d, off, 2)) return fail(fmt, "JPEG: truncated segment length");
        const std::uint32_t len = read16be(d.data() + off);
        if (len < 2 || !in_range(d, off, len)) return fail(fmt, "JPEG: invalid segment length");
        const std::span<const std::uint8_t> seg(d.data() + off + 2, len - 2);
        off += len;

        if (marker == 0xDB) { // DQT
            std::size_t p = 0;
            while (p < seg.size()) {
                const std::uint8_t pq_tq = seg[p++];
                const int precision = (pq_tq >> 4) & 0x0F;
                const int id = pq_tq & 0x0F;
                if (id >= 4 || precision > 1) return fail(fmt, "JPEG: invalid DQT table id/precision");
                const std::size_t need = 64u * (precision ? 2u : 1u);
                if (!in_range(seg, p, need)) return fail(fmt, "JPEG: truncated DQT");
                for (int k = 0; k < 64; ++k) {
                    quant[id][k] = precision ? read16be(seg.data() + p + k * 2) : seg[p + k];
                }
                p += need;
            }
        } else if (marker == 0xC4) { // DHT
            std::size_t p = 0;
            while (p < seg.size()) {
                if (p + 17 > seg.size()) return fail(fmt, "JPEG: truncated DHT");
                const std::uint8_t tc_th = seg[p++];
                const int tc = tc_th >> 4, th = tc_th & 0x0F;
                if (tc > 1 || th >= 4) return fail(fmt, "JPEG: invalid DHT class/id");
                const int total = std::accumulate(seg.begin() + p, seg.begin() + p + 16, 0);
                if (p + 16 + total > seg.size()) return fail(fmt, "JPEG: truncated DHT symbols");
                if (!build_huff((tc == 0) ? dc_huff[th] : ac_huff[th], seg.subspan(p, 16 + total))) {
                    return fail(fmt, "JPEG: invalid Huffman table");
                }
                p += 16 + total;
            }
        } else if (marker == 0xC0) { // SOF0 baseline
            if (saw_sof) return fail(fmt, "JPEG: multiple SOF markers");
            if (seg.size() < 6 || seg[0] != 8) {
                return fail(fmt, "JPEG: only 8-bit baseline SOF0 is supported");
            }
            height = read16be(seg.data() + 1);
            width = read16be(seg.data() + 3);
            const std::uint8_t ncomp = seg[5];
            if (ncomp == 0 || ncomp > 3 || seg.size() != 6u + 3u * ncomp) {
                return fail(fmt, "JPEG: unsupported component count in SOF0");
            }
            comps.resize(ncomp);
            for (std::uint32_t i = 0; i < ncomp; ++i) {
                const std::uint8_t* c = seg.data() + 6 + i * 3;
                comps[i].id = c[0];
                comps[i].h = c[1] >> 4;
                comps[i].v = c[1] & 0x0F;
                comps[i].quant_id = c[2];
                if (comps[i].h == 0 || comps[i].h > 4 || comps[i].v == 0 || comps[i].v > 4 ||
                    comps[i].quant_id >= 4) {
                    return fail(fmt, "JPEG: invalid component sampling or quant table");
                }
            }
            saw_sof = true;
        } else if ((marker >= 0xC1 && marker <= 0xCF) && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
            return fail(fmt, "JPEG: only baseline SOF0 is supported (marker FF " +
                                 std::to_string(static_cast<int>(marker)) + ")");
        } else if (marker == 0xDD) { // DRI
            if (seg.size() != 2) return fail(fmt, "JPEG: invalid DRI segment");
            restart_interval = read16be(seg.data());
        } else if (marker == 0xDA) { // SOS
            if (!saw_sof || saw_sos) return fail(fmt, "JPEG: unexpected SOS marker");
            if (seg.size() < 4) return fail(fmt, "JPEG: truncated SOS");
            const std::uint8_t ns = seg[0];
            if (ns == 0 || ns > 3 || ns != comps.size() || seg.size() != 4u + 2u * ns) {
                return fail(fmt, "JPEG: multi-scan or unsupported SOS component count");
            }
            if (seg[seg.size() - 3] != 0 || seg[seg.size() - 2] != 63 || seg[seg.size() - 1] != 0) {
                return fail(fmt, "JPEG: unsupported spectral selection / successive approximation");
            }
            std::array<bool, 3> seen{};
            for (std::uint32_t i = 0; i < ns; ++i) {
                const std::uint8_t id = seg[1 + i * 2];
                const std::uint8_t tables = seg[2 + i * 2];
                bool found = false;
                for (std::uint32_t c = 0; c < comps.size(); ++c) {
                    if (comps[c].id == id) {
                        if (seen[c]) return fail(fmt, "JPEG: duplicate component in SOS");
                        seen[c] = true;
                        comps[c].dc_table = tables >> 4;
                        comps[c].ac_table = tables & 0x0F;
                        found = true;
                        break;
                    }
                }
                if (!found) return fail(fmt, "JPEG: SOS references unknown component");
            }
            for (const auto& c : comps) {
                if (c.dc_table >= 4 || c.ac_table >= 4 || !dc_huff[c.dc_table].valid ||
                    !ac_huff[c.ac_table].valid) {
                    return fail(fmt, "JPEG: missing Huffman table for component");
                }
            }
            saw_sos = true;

            std::string err;
            if (!check_dimensions(width, height, err)) return fail(fmt, "JPEG: " + err);

            int max_h = 1, max_v = 1;
            for (const auto& c : comps) {
                max_h = std::max(max_h, static_cast<int>(c.h));
                max_v = std::max(max_v, static_cast<int>(c.v));
            }
            const std::uint64_t mcus_x = (static_cast<std::uint64_t>(width) + max_h * 8 - 1) / (max_h * 8);
            const std::uint64_t mcus_y = (static_cast<std::uint64_t>(height) + max_v * 8 - 1) / (max_v * 8);
            std::uint64_t total_samples = 0;
            for (auto& c : comps) {
                c.stride = static_cast<std::uint32_t>(mcus_x * c.h * 8u);
                const std::uint64_t ch = mcus_y * c.v * 8u;
                total_samples += static_cast<std::uint64_t>(c.stride) * ch;
                if (c.stride > kMaxDimension * 4 || ch > kMaxDimension * 4 || total_samples > kMaxRawBytes) {
                    return fail(fmt, "JPEG: component sampling plane too large");
                }
                c.samples.assign(static_cast<std::size_t>(static_cast<std::uint64_t>(c.stride) * ch), 0);
            }

            JpegBitReader br{d.subspan(off), 0, 0, 0, 0, false};
            const std::uint64_t total_mcus = mcus_x * mcus_y;
            int restart_seq = 0;
            for (std::uint64_t mcu = 0; mcu < total_mcus; ++mcu) {
                const std::uint32_t mx = static_cast<std::uint32_t>(mcu % mcus_x);
                const std::uint32_t my = static_cast<std::uint32_t>(mcu / mcus_x);
                for (auto& c : comps) {
                    for (std::uint32_t vy = 0; vy < c.v; ++vy) {
                        for (std::uint32_t hx = 0; hx < c.h; ++hx) {
                            std::array<int, 64> coeff{};
                            bool ok = false;
                            const int dc_cat = huff_decode(dc_huff[c.dc_table], br, ok);
                            if (!ok || dc_cat > 11) return fail(fmt, "JPEG: invalid DC Huffman symbol");
                            const int diff = dc_cat ? br.receive(dc_cat) : 0;
                            if (diff < 0) return fail(fmt, "JPEG: truncated DC coefficient");
                            c.dc_pred += jpeg_extend(diff, dc_cat);
                            coeff[0] = c.dc_pred * quant[c.quant_id][0];

                            for (int k = 1; k < 64;) {
                                const int rs = huff_decode(ac_huff[c.ac_table], br, ok);
                                if (!ok) return fail(fmt, "JPEG: invalid AC Huffman symbol");
                                const int run = rs >> 4, size = rs & 0x0F;
                                if (size == 0) {
                                    if (run == 15) {
                                        k += 16;
                                        continue;
                                    }
                                    break; // EOB
                                }
                                k += run;
                                if (k >= 64 || size > 16) return fail(fmt, "JPEG: invalid AC run/size");
                                const int v = br.receive(size);
                                if (v < 0) return fail(fmt, "JPEG: truncated AC coefficient");
                                coeff[k] = jpeg_extend(v, size) * quant[c.quant_id][k];
                                ++k;
                            }

                            std::array<double, 64> natural{};
                            for (int k = 0; k < 64; ++k) natural[kJpegZigzag[k]] = static_cast<double>(coeff[k]);
                            std::array<std::uint8_t, 64> block{};
                            jpeg_idct(natural, block);
                            const std::uint32_t bx = mx * c.h + hx;
                            const std::uint32_t by = my * c.v + vy;
                            for (std::uint32_t y = 0; y < 8; ++y) {
                                std::uint8_t* dst = c.samples.data() +
                                                    (static_cast<std::size_t>(by * 8u + y) * c.stride + bx * 8u);
                                std::memcpy(dst, block.data() + y * 8u, 8);
                            }
                        }
                    }
                }
                if (restart_interval && (mcu + 1) % restart_interval == 0 && mcu + 1 < total_mcus) {
                    br.align();
                    while (br.pos < br.data.size() && br.data[br.pos] != 0xFF) ++br.pos;
                    if (br.pos + 1 >= br.data.size() || br.data[br.pos + 1] != 0xD0 + (restart_seq & 7)) {
                        return fail(fmt, "JPEG: expected restart marker");
                    }
                    br.pos += 2; // consume 0xFF + RSTn
                    br.marker_seen = false;
                    br.pending_marker = 0;
                    ++restart_seq;
                    for (auto& c : comps) c.dc_pred = 0;
                }
            }

            std::vector<std::uint8_t> rgba(static_cast<std::size_t>(width) * height * 4u);
            const bool rgb_direct = comps.size() == 3 && comps[0].id == 'R' && comps[1].id == 'G' &&
                                    comps[2].id == 'B';
            for (std::uint32_t y = 0; y < height; ++y) {
                for (std::uint32_t x = 0; x < width; ++x) {
                    std::array<int, 3> v{0, 0, 0};
                    for (std::size_t ci = 0; ci < comps.size(); ++ci) {
                        const auto& c = comps[ci];
                        const std::uint32_t cx = std::min(static_cast<std::uint32_t>(x * c.h / max_h),
                                                          c.stride - 1u);
                        const std::uint32_t cy = std::min(static_cast<std::uint32_t>(y * c.v / max_v),
                                                          static_cast<std::uint32_t>(c.samples.size() / c.stride) - 1u);
                        v[ci] = c.samples[static_cast<std::size_t>(cy) * c.stride + cx];
                    }
                    std::array<std::uint8_t, 4> px{0, 0, 0, 255};
                    if (comps.size() == 1) {
                        px = {static_cast<std::uint8_t>(v[0]), static_cast<std::uint8_t>(v[0]),
                              static_cast<std::uint8_t>(v[0]), 255};
                    } else if (rgb_direct) {
                        px = {static_cast<std::uint8_t>(v[0]), static_cast<std::uint8_t>(v[1]),
                              static_cast<std::uint8_t>(v[2]), 255};
                    } else {
                        const double yy = v[0], cb = v[1] - 128.0, cr = v[2] - 128.0;
                        px = {clamp8(yy + 1.402 * cr), clamp8(yy - 0.344136 * cb - 0.714136 * cr),
                              clamp8(yy + 1.772 * cb), 255};
                    }
                    const std::size_t dst = (static_cast<std::size_t>(y) * width + x) * 4u;
                    rgba[dst] = px[0];
                    rgba[dst + 1] = px[1];
                    rgba[dst + 2] = px[2];
                    rgba[dst + 3] = px[3];
                }
            }
            return make_result(fmt, width, height, std::move(rgba));
        }
    }
    return fail(fmt, "JPEG: missing SOS marker or truncated scan data");
}

} // namespace

std::string_view to_string(ImageFormat format) noexcept {
    switch (format) {
    case ImageFormat::Tga: return "TGA";
    case ImageFormat::Bmp: return "BMP";
    case ImageFormat::Png: return "PNG";
    case ImageFormat::Jpeg: return "JPEG";
    case ImageFormat::Unknown: break;
    }
    return "Unknown";
}

ImageFormat detect_image_format(std::span<const std::uint8_t> data) noexcept {
    static constexpr std::array<std::uint8_t, 8> kPngSig{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (data.size() >= 8 && std::equal(kPngSig.begin(), kPngSig.end(), data.begin())) return ImageFormat::Png;
    if (data.size() >= 3 && data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) return ImageFormat::Jpeg;
    if (data.size() >= 2 && data[0] == 'B' && data[1] == 'M') return ImageFormat::Bmp;
    if (tga_header_looks_valid(data)) return ImageFormat::Tga;
    return ImageFormat::Unknown;
}

ImageDecodeResult decode_image(std::span<const std::uint8_t> data) {
    switch (detect_image_format(data)) {
    case ImageFormat::Tga: return decode_tga(data);
    case ImageFormat::Bmp: return decode_bmp(data);
    case ImageFormat::Png: return decode_png(data);
    case ImageFormat::Jpeg: return decode_jpeg(data);
    case ImageFormat::Unknown:
        break;
    }
    return fail(ImageFormat::Unknown, "unrecognized image format (expected TGA, BMP, PNG or baseline JPEG)");
}

} // namespace dnt::viewers
