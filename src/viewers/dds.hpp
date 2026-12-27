#ifndef DNT_VIEWERS_DDS_HPP
#define DNT_VIEWERS_DDS_HPP

// Dragon Nest DDS texture decoder.
//
// C++20 DDS decoder (Dds, DdsHeader, DdsPixelFormat, DdsImageDecoder, decoder/*)
// and DdsTexture image conversion.
//
// Decoded output is tightly packed RGBA8 (byte order R,G,B,A), rows top-down
// (row 0 is the first row stored in the file, DirectX convention v=0 at top).
// The decoder emits one RGBA line per row in the same order and uploads them without
// flipping, so no vertical flip is performed here either.
//
// Intentional divergence from the reference (verified against the game client capture):
// BC2 (DXT3) and BC3 (DXT5) colour halves are ALWAYS decoded as 4-colour blocks. The reference's
// BcHelper reused the BC1 helper for them, turning index-3 pixels opaque black whenever
// c0 < c1 and corrupting most DXT3/DXT5 effect textures. BC1 (DXT1) keeps the 3-colour +
// transparent mode.
//
// Every function is allocation-safe on malformed input: sizes are computed and
// checked against the input span before any pixel buffer is allocated, and all
// failures are reported through an error string instead of throwing.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

inline constexpr std::uint32_t DDS_MAGIC = 0x20534444u; // "DDS " (bytes 'D','D','S',' ')
inline constexpr std::uint32_t DDS_HEADER_DW_SIZE = 124;
inline constexpr std::uint32_t DDS_PIXELFORMAT_DW_SIZE = 32;
inline constexpr std::size_t DDS_BASE_HEADER_BYTES = 4 + 124; // magic + DDS_HEADER
inline constexpr std::size_t DDS_DX10_HEADER_BYTES = 20;

// DdsHeader.dwFlags
inline constexpr std::uint32_t DDSD_CAPS = 0x1u;
inline constexpr std::uint32_t DDSD_HEIGHT = 0x2u;
inline constexpr std::uint32_t DDSD_WIDTH = 0x4u;
inline constexpr std::uint32_t DDSD_PITCH = 0x8u;
inline constexpr std::uint32_t DDSD_PIXELFORMAT = 0x1000u;
inline constexpr std::uint32_t DDSD_MIPMAPCOUNT = 0x20000u;
inline constexpr std::uint32_t DDSD_LINEARSIZE = 0x80000u;
inline constexpr std::uint32_t DDSD_DEPTH = 0x800000u;

// DdsPixelFormat.dwFlags
inline constexpr std::uint32_t DDPF_ALPHAPIXELS = 0x1u;
inline constexpr std::uint32_t DDPF_ALPHA = 0x2u;
inline constexpr std::uint32_t DDPF_FOURCC = 0x4u;
inline constexpr std::uint32_t DDPF_RGB = 0x40u;
inline constexpr std::uint32_t DDPF_YUV = 0x200u;
inline constexpr std::uint32_t DDPF_LUMINANCE = 0x20000u;

// DdsHeader.dwCaps
inline constexpr std::uint32_t DDSCAPS_COMPLEX = 0x8u;
inline constexpr std::uint32_t DDSCAPS_TEXTURE = 0x1000u;
inline constexpr std::uint32_t DDSCAPS_MIPMAP = 0x400000u;

enum class DdsFormat : std::uint8_t {
    Unknown = 0,
    UncompressedRgba, // DDPF_RGB (+ DDPF_ALPHAPIXELS with a non-zero alpha mask)
    UncompressedRgb,  // DDPF_RGB without usable alpha mask
    AlphaOnly,        // DDPF_ALPHA
    Luminance,        // DDPF_LUMINANCE
    Dxt1,             // FOURCC "DXT1" (BC1)
    Dxt3,             // FOURCC "DXT3" (BC2)
    Dxt5,             // FOURCC "DXT5" (BC3)
};

std::string_view to_string(DdsFormat format) noexcept;

struct DdsPixelFormatInfo {
    std::uint32_t size = 0;
    std::uint32_t flags = 0;
    std::array<char, 4> four_cc{};
    std::uint32_t rgb_bit_count = 0;
    std::uint32_t r_bit_mask = 0;
    std::uint32_t g_bit_mask = 0;
    std::uint32_t b_bit_mask = 0;
    std::uint32_t a_bit_mask = 0;

    [[nodiscard]] bool is_fourcc() const noexcept { return (flags & DDPF_FOURCC) != 0; }
    [[nodiscard]] bool is_dx10() const noexcept {
        return is_fourcc() && four_cc[0] == 'D' && four_cc[1] == 'X' && four_cc[2] == '1' && four_cc[3] == '0';
    }
    // Printable form of four_cc; non-printable bytes become '.'.
    [[nodiscard]] std::string four_cc_string() const;
};

struct DdsHeaderInfo {
    std::uint32_t size = 0;
    std::uint32_t flags = 0;
    std::uint32_t height = 0;
    std::uint32_t width = 0;
    std::uint32_t pitch_or_linear_size = 0;
    std::uint32_t depth = 0;
    std::uint32_t mip_map_count = 0; // raw dwMipMapCount
    DdsPixelFormatInfo pixel_format{};
    std::uint32_t caps = 0;
    std::uint32_t caps2 = 0;
    std::uint32_t caps3 = 0;
    std::uint32_t caps4 = 0;
    std::uint32_t reserved2 = 0;

    // Only filled in when pixel_format is FOURCC "DX10" and the 20-byte extension is present.
    // The reference decoder reads this header as an empty object and then fails to pick a decoder
    // for "DX10"; decode_dds() reports the same situation as an unsupported-format error.
    bool has_dx10_header = false;
    struct Dx10 {
        std::uint32_t dxgi_format = 0;
        std::uint32_t resource_dimension = 0;
        std::uint32_t misc_flag = 0;
        std::uint32_t array_size = 0;
        std::uint32_t misc_flags2 = 0;
    } dx10{};

    // Mip levels declared by the header (DDSD_MIPMAPCOUNT + dwMipMapCount, else 1).
    [[nodiscard]] std::uint32_t declared_mip_count() const noexcept {
        return ((flags & DDSD_MIPMAPCOUNT) != 0 && mip_map_count > 0) ? mip_map_count : 1u;
    }
};

enum class DdsMipMode : std::uint8_t {
    FirstOnly, // decode mip 0 only and read no further data (what the decoder does)
    All,       // decode every mip level declared by the header; requires the full chain to be present
};

struct DdsDecodeOptions {
    DdsMipMode mip_mode = DdsMipMode::FirstOnly;
    bool compute_average = true; // average colour is computed from mip 0 only
};

struct DdsMipLevel {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // width * height * 4 bytes, byte order R,G,B,A, tightly packed, rows top-down.
    std::vector<std::uint8_t> rgba;
};

struct DdsImage {
    std::uint32_t width = 0;  // mip 0 width
    std::uint32_t height = 0; // mip 0 height
    std::uint32_t mip_count = 0;      // number of levels actually decoded in `mips` (1 for FirstOnly)
    std::uint32_t file_mip_count = 1; // number of levels declared by the file header
    DdsFormat format = DdsFormat::Unknown;
    DdsHeaderInfo header{};
    // Average colour of mip 0, components in [0,1], straight (NOT premultiplied).
    //   RGB: identical to DdsTexture: alpha-weighted mean of R,G,B over pixels with
    //        a > 0: sum(c*a) / sum(a) / 255; each channel falls back to 0.75 when every
    //        pixel is fully transparent.
    //   A:   unweighted mean of alpha over all pixels (sum(a) / (n * 255)). Not present in
    //        (the reference's DdsTexture only stores avgR/avgG/avgB); added for convenience.
    // Zeroed when DdsDecodeOptions::compute_average is false.
    std::array<float, 4> average_rgba{0.75f, 0.75f, 0.75f, 0.0f};
    // mips[0] is always the base level (mip 0). More entries only with DdsMipMode::All.
    std::vector<DdsMipLevel> mips;

    [[nodiscard]] const std::vector<std::uint8_t>& rgba() const noexcept { return mips[0].rgba; }
};

struct DdsDecodeResult {
    std::optional<DdsImage> image;
    std::string error; // empty on success
    [[nodiscard]] bool ok() const noexcept { return image.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return image.has_value(); }
};

// Parses and validates the 128-byte base header (magic, dwSize, required flags/caps,
// pixel format, optional 20-byte DX10 extension). Does not check or decode pixel data.
// Returns false and fills *error (when non-null) on failure.
bool parse_dds_header(std::span<const std::uint8_t> bytes, DdsHeaderInfo& out, std::string* error = nullptr);

// Decodes the DDS image to RGBA8. Thread-safe; no global state.
DdsDecodeResult decode_dds(std::span<const std::uint8_t> bytes, const DdsDecodeOptions& options = {});

// --- Display helpers (optional) -------------------------------------------------------
// RGBA8 (bytes R,G,B,A) -> BGRA8 (bytes B,G,R,A). In memory on little-endian this is
// 0xAARRGGBB per pixel, the int[] layout, DXGI_FORMAT_B8G8R8A8_UNORM and what
// ImGui's D3D11 backend expects by default. `bgra` must be at least as large as `rgba`.
void rgba_to_bgra_copy(std::span<const std::uint8_t> rgba, std::span<std::uint8_t> bgra) noexcept;
std::vector<std::uint8_t> rgba_to_bgra(std::span<const std::uint8_t> rgba);
std::vector<std::uint8_t> to_bgra(const DdsImage& image); // mip 0 as BGRA8

} // namespace dnt::viewers

#endif // DNT_VIEWERS_DDS_HPP
