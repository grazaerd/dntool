#ifndef DNT_VIEWERS_IMAGE_FORMATS_HPP
#define DNT_VIEWERS_IMAGE_FORMATS_HPP

// Self-contained, bounds-checked decoder for non-DDS image formats found in Dragon Nest
// PAK / stage resources (TGA, BMP, PNG, baseline JPEG).
//
// Output matches the RGBA8 shape of dnt::viewers::DdsImage mip 0:
//   tightly packed bytes R,G,B,A, rows top-down (row 0 is the visual top row),
//   straight (non-premultiplied) alpha, average_rgba with the same weighting rule
//   as DdsImage (alpha-weighted RGB, unweighted alpha, 0.75 RGB fallback when
//   every pixel is fully transparent).
//
// Detection is magic-first, with TGA as a strictly validated fallback (TGA has no magic).
// Every function is allocation-safe on malformed input: sizes are checked against the
// input span and dimension caps before allocating, and failures are reported through
// ImageDecodeResult::error rather than exceptions.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

enum class ImageFormat : std::uint8_t {
    Unknown = 0,
    Tga,
    Bmp,
    Png,
    Jpeg,
};

std::string_view to_string(ImageFormat format) noexcept;

struct ImageDecodeResult {
    bool ok = false;
    ImageFormat format = ImageFormat::Unknown;
    std::string error; // empty on success
    std::vector<std::uint8_t> rgba; // width * height * 4, R,G,B,A, top-down
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint32_t file_mip_count = 1; // non-DDS formats have a single image level
    std::array<float, 4> average_rgba{0.75f, 0.75f, 0.75f, 0.0f};

    [[nodiscard]] const std::vector<std::uint8_t>& rgba_data() const noexcept { return rgba; }
};

// Detects the format from the leading magic bytes (plus TGA header validation).
// Returns ImageFormat::Unknown when the data does not look like a supported image.
ImageFormat detect_image_format(std::span<const std::uint8_t> data) noexcept;

// Decodes TGA / BMP / PNG / baseline JPEG to RGBA8. Thread-safe; no global state.
ImageDecodeResult decode_image(std::span<const std::uint8_t> data);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_IMAGE_FORMATS_HPP
