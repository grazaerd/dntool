// Standalone tests for the DDS decoder (src/viewers/dds.{hpp,cpp}).
//
// Build:
//   & "J:\clang\bin\clang++.exe" -std=c++20 -O2 -I J:\dntool\src ^
//       "J:\dntool\test\dds_test.cpp" "J:\dntool\src\viewers\dds.cpp" -o "J:\dntool\test\dds_test.exe"
//
// All inputs are synthetic DDS files assembled in memory; no external assets are needed.

#include "viewers/dds.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace dnt::viewers;

namespace {

int g_checks = 0;
int g_failures = 0;

void check_impl(bool ok, const char* expr, int line)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

// ---------------------------------------------------------------------------------------
// Byte / DDS builders
// ---------------------------------------------------------------------------------------

void put16(std::vector<std::uint8_t>& v, std::uint32_t x)
{
    v.push_back(static_cast<std::uint8_t>(x & 0xFFu));
    v.push_back(static_cast<std::uint8_t>((x >> 8) & 0xFFu));
}

void put32(std::vector<std::uint8_t>& v, std::uint32_t x)
{
    v.push_back(static_cast<std::uint8_t>(x & 0xFFu));
    v.push_back(static_cast<std::uint8_t>((x >> 8) & 0xFFu));
    v.push_back(static_cast<std::uint8_t>((x >> 16) & 0xFFu));
    v.push_back(static_cast<std::uint8_t>((x >> 24) & 0xFFu));
}

void append(std::vector<std::uint8_t>& v, std::initializer_list<std::uint32_t> bytes)
{
    for (std::uint32_t b : bytes)
        v.push_back(static_cast<std::uint8_t>(b));
}

void append(std::vector<std::uint8_t>& v, const std::vector<std::uint8_t>& more)
{
    v.insert(v.end(), more.begin(), more.end());
}

struct PfSpec {
    std::uint32_t flags = 0;
    std::array<char, 4> four_cc{};
    std::uint32_t bit_count = 0;
    std::uint32_t r = 0, g = 0, b = 0, a = 0;
};

PfSpec pf_rgba8(std::uint32_t r = 0x00FF0000u, std::uint32_t g = 0x0000FF00u, std::uint32_t b = 0x000000FFu,
                std::uint32_t a = 0xFF000000u)
{
    PfSpec p;
    p.flags = DDPF_RGB | DDPF_ALPHAPIXELS;
    p.bit_count = 32;
    p.r = r;
    p.g = g;
    p.b = b;
    p.a = a;
    return p;
}

PfSpec pf_fourcc(const char* cc) // cc must hold at least 4 chars (e.g. "DXT1")
{
    PfSpec p;
    p.flags = DDPF_FOURCC;
    p.four_cc = {cc[0], cc[1], cc[2], cc[3]};
    return p;
}

struct DdsSpec {
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    PfSpec pf{};
    std::uint32_t flags = 0; // extra dwFlags on top of CAPS|HEIGHT|WIDTH|PIXELFORMAT
    std::uint32_t caps = DDSCAPS_TEXTURE;
    std::uint32_t mip_count = 0;
    std::uint32_t pitch_or_linear = 0;
    std::uint32_t dw_size = DDS_HEADER_DW_SIZE;
    std::uint32_t pf_size = DDS_PIXELFORMAT_DW_SIZE;
    std::uint32_t caps2 = 0, caps3 = 0, caps4 = 0, reserved2 = 0;
    std::vector<std::uint8_t> dx10; // inserted after the 124-byte header when non-empty
    std::vector<std::uint8_t> data;
};

std::vector<std::uint8_t> make_dds(const DdsSpec& s)
{
    std::vector<std::uint8_t> v;
    v.reserve(DDS_BASE_HEADER_BYTES + s.dx10.size() + s.data.size());
    append(v, {'D', 'D', 'S', ' '});
    put32(v, s.dw_size);
    put32(v, DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | s.flags);
    put32(v, s.height);
    put32(v, s.width);
    put32(v, s.pitch_or_linear);
    put32(v, 0); // dwDepth
    put32(v, s.mip_count);
    for (int i = 0; i < 11; ++i)
        put32(v, 0); // dwReserved1
    put32(v, s.pf_size);
    put32(v, s.pf.flags);
    for (char c : s.pf.four_cc)
        v.push_back(static_cast<std::uint8_t>(c));
    put32(v, s.pf.bit_count);
    put32(v, s.pf.r);
    put32(v, s.pf.g);
    put32(v, s.pf.b);
    put32(v, s.pf.a);
    put32(v, s.caps);
    put32(v, s.caps2);
    put32(v, s.caps3);
    put32(v, s.caps4);
    put32(v, s.reserved2);
    append(v, s.dx10);
    append(v, s.data);
    return v;
}

// Raw bytes of N little-endian 32-bit words (e.g. 0xAARRGGBB pixel words).
std::vector<std::uint8_t> words32(std::initializer_list<std::uint32_t> words)
{
    std::vector<std::uint8_t> v;
    for (std::uint32_t w : words)
        put32(v, w);
    return v;
}

std::vector<std::uint8_t> words16(std::initializer_list<std::uint32_t> words)
{
    std::vector<std::uint8_t> v;
    for (std::uint32_t w : words)
        put16(v, w);
    return v;
}

constexpr std::uint8_t idx_row(int i0, int i1, int i2, int i3)
{
    return static_cast<std::uint8_t>(i0 | (i1 << 2) | (i2 << 4) | (i3 << 6));
}

// 8-byte BC1 block: two RGB565 endpoints + 4 row-bytes of 2-bit indices.
std::vector<std::uint8_t> bc1_block(std::uint32_t c0, std::uint32_t c1, std::uint8_t r0, std::uint8_t r1, std::uint8_t r2,
                                    std::uint8_t r3)
{
    std::vector<std::uint8_t> b;
    put16(b, c0);
    put16(b, c1);
    b.push_back(r0);
    b.push_back(r1);
    b.push_back(r2);
    b.push_back(r3);
    return b;
}

// 16-byte BC2 block: 4 row-shorts of 4-bit alphas + 8-byte BC1 colour block.
std::vector<std::uint8_t> bc2_block(const std::array<std::uint32_t, 4>& alpha_rows, std::uint32_t c0, std::uint32_t c1,
                                    std::uint8_t r0, std::uint8_t r1, std::uint8_t r2, std::uint8_t r3)
{
    std::vector<std::uint8_t> b;
    for (std::uint32_t row : alpha_rows)
        put16(b, row);
    append(b, bc1_block(c0, c1, r0, r1, r2, r3));
    return b;
}

// 16-byte BC3 block: alpha endpoints + 48-bit 3-bit indices + 8-byte BC1 colour block.
std::vector<std::uint8_t> bc3_block(std::uint32_t a0, std::uint32_t a1, const std::array<std::uint32_t, 16>& alpha_idx,
                                    std::uint32_t c0, std::uint32_t c1, std::uint8_t r0, std::uint8_t r1, std::uint8_t r2,
                                    std::uint8_t r3)
{
    std::vector<std::uint8_t> b;
    b.push_back(static_cast<std::uint8_t>(a0));
    b.push_back(static_cast<std::uint8_t>(a1));
    std::uint32_t lo = 0, hi = 0;
    for (int j = 0; j < 8; ++j) {
        lo |= (alpha_idx[j] & 7u) << (3 * j);
        hi |= (alpha_idx[j + 8] & 7u) << (3 * j);
    }
    append(b, {lo & 0xFFu, (lo >> 8) & 0xFFu, (lo >> 16) & 0xFFu, hi & 0xFFu, (hi >> 8) & 0xFFu, (hi >> 16) & 0xFFu});
    append(b, bc1_block(c0, c1, r0, r1, r2, r3));
    return b;
}

// ---------------------------------------------------------------------------------------
// Check helpers
// ---------------------------------------------------------------------------------------

struct Rgba {
    std::uint32_t r, g, b, a;
};

Rgba pixel_at(const std::vector<std::uint8_t>& px, std::uint32_t width, std::uint32_t x, std::uint32_t y)
{
    const std::size_t o = (static_cast<std::size_t>(y) * width + x) * 4;
    return {px[o], px[o + 1], px[o + 2], px[o + 3]};
}

void check_pixel_impl(const std::vector<std::uint8_t>& px, std::uint32_t width, std::uint32_t x, std::uint32_t y, int er,
                      int eg, int eb, int ea, int line)
{
    ++g_checks;
    const Rgba p = pixel_at(px, width, x, y);
    if (p.r != static_cast<std::uint32_t>(er) || p.g != static_cast<std::uint32_t>(eg) ||
        p.b != static_cast<std::uint32_t>(eb) || p.a != static_cast<std::uint32_t>(ea)) {
        ++g_failures;
        std::printf("FAIL line %d: pixel(%u,%u) expected (%d,%d,%d,%d) got (%u,%u,%u,%u)\n", line, x, y, er, eg, eb, ea,
                    p.r, p.g, p.b, p.a);
    }
}

#define CHECK_PIXEL(img, x, y, r, g, b, a)                                                                             \
    check_pixel_impl((img).rgba(), (img).width, (x), (y), (r), (g), (b), (a), __LINE__)
#define CHECK_MIP_PIXEL(mip, w, x, y, r, g, b, a) check_pixel_impl((mip).rgba, (w), (x), (y), (r), (g), (b), (a), __LINE__)

void check_float_impl(float actual, double expected, double eps, const char* what, int line)
{
    ++g_checks;
    if (!(std::fabs(static_cast<double>(actual) - expected) <= eps)) {
        ++g_failures;
        std::printf("FAIL line %d: %s expected %.8f got %.8f\n", line, what, expected, static_cast<double>(actual));
    }
}

void check_avg_impl(const DdsImage& img, double er, double eg, double eb, double ea, double eps, int line)
{
    check_float_impl(img.average_rgba[0], er, eps, "avg.r", line);
    check_float_impl(img.average_rgba[1], eg, eps, "avg.g", line);
    check_float_impl(img.average_rgba[2], eb, eps, "avg.b", line);
    check_float_impl(img.average_rgba[3], ea, eps, "avg.a", line);
}

// Independent re-implementation of the documented (DdsTexture) average formula.
std::array<double, 4> reference_average(const std::vector<std::uint8_t>& px)
{
    double r = 0, g = 0, b = 0, w = 0, alpha_sum = 0;
    const std::size_t n = px.size() / 4;
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t a = px[i * 4 + 3];
        alpha_sum += a;
        if (a == 0)
            continue;
        r += px[i * 4] * a;
        g += px[i * 4 + 1] * a;
        b += px[i * 4 + 2] * a;
        w += a;
    }
    std::array<double, 4> out{};
    if (w <= 0) {
        out[0] = out[1] = out[2] = 0.75;
    } else {
        out[0] = r / w / 255.0;
        out[1] = g / w / 255.0;
        out[2] = b / w / 255.0;
    }
    out[3] = n > 0 ? alpha_sum / (255.0 * n) : 0.0;
    return out;
}

void check_avg_matches_ref_impl(const DdsImage& img, int line)
{
    const auto ref = reference_average(img.rgba());
    check_avg_impl(img, ref[0], ref[1], ref[2], ref[3], 1e-6, line);
}

#define CHECK_AVG(img, r, g, b, a, eps) check_avg_impl((img), (r), (g), (b), (a), (eps), __LINE__)
#define CHECK_AVG_REF(img) check_avg_matches_ref_impl((img), __LINE__)

void check_error_impl(const DdsDecodeResult& res, const char* expected_substr, int line)
{
    ++g_checks;
    const bool ok = !res.ok() && !res.image.has_value() && !res.error.empty() &&
                    res.error.find(expected_substr) != std::string::npos;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: expected error containing \"%s\", got ok=%d error=\"%s\"\n", line, expected_substr,
                    res.ok() ? 1 : 0, res.error.c_str());
    }
}

#define CHECK_ERROR(res, substr) check_error_impl((res), (substr), __LINE__)

void run(const char* name, void (*fn)())
{
    const int before = g_failures;
    fn();
    std::printf("%s %s\n", g_failures == before ? "[PASS]" : "[FAIL]", name);
}

// ---------------------------------------------------------------------------------------
// Tests: uncompressed formats
// ---------------------------------------------------------------------------------------

void test_rgba8_uncompressed()
{
    DdsSpec s;
    s.width = 2;
    s.height = 2;
    s.pf = pf_rgba8();
    s.flags = DDSD_PITCH;
    s.pitch_or_linear = 8;
    // 0xAARRGGBB words: red opaque, green half alpha, blue fully transparent, blue-ish opaque.
    s.data = words32({0xFFFF0000u, 0x8000FF00u, 0x000000FFu, 0xFF6496C8u});

    const auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;

    CHECK(img.width == 2);
    CHECK(img.height == 2);
    CHECK(img.mip_count == 1);
    CHECK(img.file_mip_count == 1);
    CHECK(img.mips.size() == 1);
    CHECK(img.format == DdsFormat::UncompressedRgba);
    CHECK(to_string(img.format) == "RGBA");
    CHECK(img.rgba().size() == 2 * 2 * 4);
    CHECK(img.header.width == 2 && img.header.height == 2);
    CHECK(img.header.pixel_format.r_bit_mask == 0x00FF0000u);
    CHECK(img.header.pixel_format.a_bit_mask == 0xFF000000u);

    // Rows top-down: row 0 is the first row on disk.
    CHECK_PIXEL(img, 0, 0, 255, 0, 0, 255);
    CHECK_PIXEL(img, 1, 0, 0, 255, 0, 128);
    CHECK_PIXEL(img, 0, 1, 0, 0, 255, 0);
    CHECK_PIXEL(img, 1, 1, 100, 150, 200, 255);

    // DdsTexture-style average: premultiplied-by-alpha mean, then straight RGB.
    // r = 255*255 + 0 + 0 + 100*255 = 90525; g = 255*128 + 150*255 = 70890; b = 200*255 = 51000
    // weight = 255 + 128 + 0 + 255 = 638
    CHECK_AVG(img, 90525.0 / 638.0 / 255.0, 70890.0 / 638.0 / 255.0, 51000.0 / 638.0 / 255.0, 638.0 / (4.0 * 255.0),
              1e-6);
    CHECK_AVG_REF(img);
}

void test_rgba8_masks_and_order()
{
    // BGRA byte order on disk (common DDS layout): B=0x00FF0000, G=0x0000FF00, R=0x000000FF, A=0xFF000000.
    // Word 0xFF112233 -> R=0x33, G=0x22, B=0x11, A=0xFF.
    DdsSpec s;
    s.width = 1;
    s.height = 1;
    s.pf = pf_rgba8(0x000000FFu, 0x0000FF00u, 0x00FF0000u, 0xFF000000u);
    s.data = words32({0xFF112233u});
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (res.ok()) {
        CHECK(res.image->format == DdsFormat::UncompressedRgba);
        CHECK_PIXEL(*res.image, 0, 0, 0x33, 0x22, 0x11, 0xFF);
        CHECK_AVG_REF(*res.image);
    }

    // 10:10:10:2 masks: 10-bit channels are truncated to their top 8 bits.
    DdsSpec t;
    t.width = 1;
    t.height = 1;
    t.pf = pf_rgba8(0x3FF00000u, 0x000FFC00u, 0x000003FFu, 0xC0000000u);
    // R=1023 (0x3FF) -> 255, G=512 (0x200) -> 128, B=1023 -> 255, A=2 (0b10) -> 0xAA (170)
    t.data = words32({(0x3FFu << 20) | (0x200u << 10) | 0x3FFu | (2u << 30)});
    res = decode_dds(make_dds(t));
    CHECK(res.ok());
    if (res.ok()) {
        CHECK_PIXEL(*res.image, 0, 0, 255, 128, 255, 170);
        CHECK_AVG_REF(*res.image);
    }
}

void test_rgb_uncompressed_variants()
{
    // RGB565, 16-bit, no alpha: 5/6/5-bit values expand by bit replication to 0..255.
    {
        DdsSpec s;
        s.width = 3;
        s.height = 1;
        s.pf = {DDPF_RGB, {}, 16, 0xF800u, 0x07E0u, 0x001Fu, 0};
        s.data = words16({0xF800u, 0x07E0u, 0x001Fu});
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK(res.image->format == DdsFormat::UncompressedRgb);
            CHECK(to_string(res.image->format) == "RGB");
            CHECK_PIXEL(*res.image, 0, 0, 255, 0, 0, 255);
            CHECK_PIXEL(*res.image, 1, 0, 0, 255, 0, 255);
            CHECK_PIXEL(*res.image, 2, 0, 0, 0, 255, 255);
            CHECK_AVG_REF(*res.image);
        }
    }
    // ARGB4444, 16-bit RGBA.
    {
        DdsSpec s;
        s.width = 1;
        s.height = 1;
        s.pf = {DDPF_RGB | DDPF_ALPHAPIXELS, {}, 16, 0x0F00u, 0x00F0u, 0x000Fu, 0xF000u};
        s.data = words16({0x8F90u}); // A=8, R=F, G=9, B=0
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK(res.image->format == DdsFormat::UncompressedRgba);
            CHECK_PIXEL(*res.image, 0, 0, 255, 153, 0, 136);
        }
    }
    // 8-bit RGB332 (masks 0xE0 / 0x1C / 0x03).
    {
        DdsSpec s;
        s.width = 2;
        s.height = 1;
        s.pf = {DDPF_RGB, {}, 8, 0xE0u, 0x1Cu, 0x03u, 0};
        s.data = {0xE3u, 0x1Cu}; // (R=7,G=0,B=3) -> (255,0,255); (R=0,G=7,B=0) -> (0,255,0)
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK_PIXEL(*res.image, 0, 0, 255, 0, 255, 255);
            CHECK_PIXEL(*res.image, 1, 0, 0, 255, 0, 255);
        }
    }
    // 24-bit RGB, masks 0xFF0000 / 0xFF00 / 0xFF, stored as bytes B,G,R.
    {
        DdsSpec s;
        s.width = 2;
        s.height = 1;
        s.pf = {DDPF_RGB, {}, 24, 0xFF0000u, 0x00FF00u, 0x0000FFu, 0};
        s.data = {10, 20, 30, 255, 255, 255}; // (R=30,G=20,B=10), white
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK(res.image->format == DdsFormat::UncompressedRgb);
            CHECK_PIXEL(*res.image, 0, 0, 30, 20, 10, 255);
            CHECK_PIXEL(*res.image, 1, 0, 255, 255, 255, 255);
            CHECK_AVG_REF(*res.image);
        }
    }
    // 32-bit DDPF_RGB without ALPHAPIXELS -> alpha is opaque even if the unused byte is 0.
    {
        DdsSpec s;
        s.width = 1;
        s.height = 1;
        s.pf = {DDPF_RGB, {}, 32, 0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0};
        s.data = words32({0x00123456u});
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK(res.image->format == DdsFormat::UncompressedRgb);
            CHECK_PIXEL(*res.image, 0, 0, 0x12, 0x34, 0x56, 255);
        }
    }
    // DDPF_ALPHAPIXELS set but dwABitMask == 0 -> treated as opaque (documented deviation from
    // The reference's RGBADecoder, which would compute alpha 0 via a shift of 32).
    {
        DdsSpec s;
        s.width = 1;
        s.height = 1;
        s.pf = pf_rgba8(0x00FF0000u, 0x0000FF00u, 0x000000FFu, 0);
        s.data = words32({0x00010203u});
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK(res.image->format == DdsFormat::UncompressedRgb);
            CHECK_PIXEL(*res.image, 0, 0, 1, 2, 3, 255);
        }
    }
}

void test_alpha_and_luminance()
{
    // Alpha-only A8: alpha replicated into RGB (C++ extension; AlphaDecoder throws).
    {
        DdsSpec s;
        s.width = 2;
        s.height = 1;
        s.pf = {DDPF_ALPHA, {}, 8, 0, 0, 0, 0xFFu};
        s.data = {0x00u, 0x80u};
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK(res.image->format == DdsFormat::AlphaOnly);
            CHECK(to_string(res.image->format) == "A");
            CHECK_PIXEL(*res.image, 0, 0, 0, 0, 0, 0);
            CHECK_PIXEL(*res.image, 1, 0, 128, 128, 128, 128);
            // only the a>0 pixel contributes: 128*128 / (128*255) = 128/255; mean alpha = 128/(2*255)
            CHECK_AVG(*res.image, 128.0 / 255.0, 128.0 / 255.0, 128.0 / 255.0, 128.0 / 510.0, 1e-6);
        }
    }
    // Alpha-only with a zero aMask falls back to the full 8-bit mask.
    {
        DdsSpec s;
        s.width = 1;
        s.height = 1;
        s.pf = {DDPF_ALPHA, {}, 8, 0, 0, 0, 0};
        s.data = {0x40u};
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok())
            CHECK_PIXEL(*res.image, 0, 0, 64, 64, 64, 64);
    }
    // L8 luminance.
    {
        DdsSpec s;
        s.width = 2;
        s.height = 1;
        s.pf = {DDPF_LUMINANCE, {}, 8, 0xFFu, 0, 0, 0};
        s.data = {0x40u, 0xFFu};
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK(res.image->format == DdsFormat::Luminance);
            CHECK(to_string(res.image->format) == "LUMINANCE");
            CHECK_PIXEL(*res.image, 0, 0, 64, 64, 64, 255);
            CHECK_PIXEL(*res.image, 1, 0, 255, 255, 255, 255);
            CHECK_AVG_REF(*res.image);
        }
    }
    // A8L8 luminance+alpha: word 0x80C0 -> lum 0xC0 (192), alpha 0x80 (128).
    {
        DdsSpec s;
        s.width = 2;
        s.height = 1;
        s.pf = {DDPF_LUMINANCE | DDPF_ALPHAPIXELS, {}, 16, 0x00FFu, 0, 0, 0xFF00u};
        s.data = words16({0x80C0u, 0xFF20u});
        auto res = decode_dds(make_dds(s));
        CHECK(res.ok());
        if (res.ok()) {
            CHECK(res.image->format == DdsFormat::Luminance);
            CHECK_PIXEL(*res.image, 0, 0, 192, 192, 192, 128);
            CHECK_PIXEL(*res.image, 1, 0, 32, 32, 32, 255);
            CHECK_AVG_REF(*res.image);
        }
    }
}

// ---------------------------------------------------------------------------------------
// Tests: DXT1 / DXT3 / DXT5
// ---------------------------------------------------------------------------------------

void test_dxt1_4color()
{
    // c0 = 0xF800 red (248,0,0), c1 = 0x0000 black. c0 >= c1 -> 4-colour mode.
    // colours: 0=(248,0,0,255) 1=(0,0,0,255) 2=(165,0,0,255) 3=(82,0,0,255)
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT1");
    s.flags = DDSD_LINEARSIZE;
    s.pitch_or_linear = 8;
    s.data = bc1_block(0xF800, 0x0000, idx_row(0, 1, 2, 3), 0x00, 0x55, 0xAA);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;
    CHECK(img.format == DdsFormat::Dxt1);
    CHECK(to_string(img.format) == "DXT1");
    CHECK(img.width == 4 && img.height == 4);
    CHECK(img.rgba().size() == 4 * 4 * 4);

    // Row 0: indices 0,1,2,3 (LSB first).
    CHECK_PIXEL(img, 0, 0, 248, 0, 0, 255);
    CHECK_PIXEL(img, 1, 0, 0, 0, 0, 255);
    CHECK_PIXEL(img, 2, 0, 165, 0, 0, 255);
    CHECK_PIXEL(img, 3, 0, 82, 0, 0, 255);
    // Row 1: all index 0; row 2: all index 1; row 3: all index 2.
    for (int x = 0; x < 4; ++x) {
        CHECK_PIXEL(img, x, 1, 248, 0, 0, 255);
        CHECK_PIXEL(img, x, 2, 0, 0, 0, 255);
        CHECK_PIXEL(img, x, 3, 165, 0, 0, 255);
    }
    CHECK_AVG_REF(img);
}

void test_dxt1_solid_red()
{
    // Both endpoints red, all indices 0 -> every pixel (248,0,0,255) (5-bit 31 -> 248, no replication).
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT1");
    s.data = bc1_block(0xF800, 0xF800, 0x00, 0x00, 0x00, 0x00);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            CHECK_PIXEL(*res.image, x, y, 248, 0, 0, 255);
    CHECK_AVG(*res.image, 248.0 / 255.0, 0.0, 0.0, 1.0, 1e-6);
    CHECK_AVG_REF(*res.image);
}

void test_dxt1_1bit_alpha()
{
    // c0 = 0x0000 < c1 = 0xF800 -> 3-colour mode with transparent index 3.
    // colours: 0=(0,0,0,255) 1=(248,0,0,255) 2=(124,0,0,255) 3=(0,0,0,0)
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT1");
    s.data = bc1_block(0x0000, 0xF800, idx_row(0, 1, 2, 3), 0xFF, 0xFF, 0xFF);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;
    CHECK_PIXEL(img, 0, 0, 0, 0, 0, 255);
    CHECK_PIXEL(img, 1, 0, 248, 0, 0, 255);
    CHECK_PIXEL(img, 2, 0, 124, 0, 0, 255);
    CHECK_PIXEL(img, 3, 0, 0, 0, 0, 0);
    for (int y = 1; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            CHECK_PIXEL(img, x, y, 0, 0, 0, 0);
    // Only the 3 opaque pixels contribute to RGB: (0 + 248 + 124) / (3 * 255).
    CHECK_AVG(img, 372.0 / 765.0, 0.0, 0.0, 3.0 / 16.0, 1e-6);
    CHECK_AVG_REF(img);
}

void test_dxt1_all_transparent_average_fallback()
{
    // c0=0 < c1=0xFFFF, every index 3 -> fully transparent; DdsTexture falls back to 0.75 RGB.
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT1");
    s.data = bc1_block(0x0000, 0xFFFF, 0xFF, 0xFF, 0xFF, 0xFF);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            CHECK_PIXEL(*res.image, x, y, 0, 0, 0, 0);
    CHECK_AVG(*res.image, 0.75, 0.75, 0.75, 0.0, 0.0);
}

void test_dxt1_non_multiple_of_4()
{
    // 5x3 image = 2x1 blocks. Block 0: the 4-colour pattern above; block 1: solid blue.
    DdsSpec s;
    s.width = 5;
    s.height = 3;
    s.pf = pf_fourcc("DXT1");
    append(s.data, bc1_block(0xF800, 0x0000, idx_row(0, 1, 2, 3), 0x00, 0x55, 0xAA));
    append(s.data, bc1_block(0x001F, 0x001F, 0x00, 0x00, 0x00, 0x00));
    const auto bytes = make_dds(s);
    CHECK(bytes.size() == 128 + 16);
    auto res = decode_dds(bytes);
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;
    CHECK(img.width == 5 && img.height == 3);
    CHECK(img.rgba().size() == 5 * 3 * 4);
    CHECK_PIXEL(img, 0, 0, 248, 0, 0, 255);
    CHECK_PIXEL(img, 2, 0, 165, 0, 0, 255);
    CHECK_PIXEL(img, 3, 0, 82, 0, 0, 255);
    // Column 4 comes from block 1 (only its first column is visible).
    for (int y = 0; y < 3; ++y)
        CHECK_PIXEL(img, 4, y, 0, 0, 248, 255);
    CHECK_PIXEL(img, 0, 2, 0, 0, 0, 255);
    CHECK_AVG_REF(img);
}

void test_dxt3_alpha()
{
    // Explicit 4-bit alpha. The reference's BcHelper places the nibble directly in bits 28..31
    // ((nibble) << 28), so the 8-bit alpha is nibble * 0x10 (0x00 .. 0xF0, not 0xFF) -
    // the port reproduces that exactly. Colour is solid green 0x07E0 -> (0,252,0).
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT3");
    s.flags = DDSD_LINEARSIZE;
    s.data = bc2_block({0xF210u, 0x6543u, 0xA987u, 0xEDCBu}, 0x07E0, 0x07E0, 0x00, 0x00, 0x00, 0x00);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;
    CHECK(img.format == DdsFormat::Dxt3);
    CHECK(to_string(img.format) == "DXT3");

    const int alphas[16] = {0x00, 0x10, 0x20, 0xF0, 0x30, 0x40, 0x50, 0x60, 0x70, 0x80, 0x90, 0xA0, 0xB0, 0xC0, 0xD0, 0xE0};
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            CHECK_PIXEL(img, x, y, 0, 252, 0, alphas[x + y * 4]);

    // RGB is uniform (0,252,0) over all a>0 pixels; mean alpha = 1920 / (16*255).
    CHECK_AVG(img, 0.0, 252.0 / 255.0, 0.0, 1920.0 / 4080.0, 1e-6);
    CHECK_AVG_REF(img);
}

void test_dxt3_four_color_always()
{
    // DXT3 (BC2) has explicit 4-bit alpha, so its colour half is ALWAYS 4-colour mode even
    // when c0 < c1 (unlike DXT1). The reference's BcHelper reuses the BC1 helper here,
    // which decoded index 3 as opaque black; hardware (and the game) uses 4-colour mode:
    // c0=0x0000 -> (0,0,0), c1=0xF800 -> (248,0,0), c2=(2*c0+c1)/3 -> (82,0,0),
    // c3=(c0+2*c1)/3 -> (165,0,0). Alpha comes from the 4-bit nibbles (0xF -> 0xF0 = 240).
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT3");
    s.data = bc2_block({0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu}, 0x0000, 0xF800, idx_row(0, 1, 2, 3), 0xE4, 0xE4, 0xE4);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    CHECK_PIXEL(*res.image, 0, 0, 0, 0, 0, 240);
    CHECK_PIXEL(*res.image, 1, 0, 248, 0, 0, 240);
    CHECK_PIXEL(*res.image, 2, 0, 82, 0, 0, 240);
    CHECK_PIXEL(*res.image, 3, 0, 165, 0, 0, 240);
}

void test_dxt5_four_color_always()
{
    // DXT5 (BC3) colour half is always 4-colour mode too, even with c0 < c1.
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT5");
    s.data = bc3_block(40, 200, {0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7}, 0x0000, 0xF800, 0xE4, 0xE4,
                       0xE4, 0xE4);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;
    const int table[8] = {40, 200, 72, 104, 136, 168, 0, 255};
    const int rgb[4][3] = {{0, 0, 0}, {248, 0, 0}, {82, 0, 0}, {165, 0, 0}};
    for (int x = 0; x < 4; ++x) {
        CHECK_PIXEL(img, x, 0, rgb[x][0], rgb[x][1], rgb[x][2], table[x]);
    }
}

void test_dxt5_8alpha()
{
    // a0=200 > a1=40 -> 8-alpha mode, table {200,40,176,153,131,107,85,62}.
    // Colour: solid blue (0,0,248) for every pixel.
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT5");
    s.flags = DDSD_LINEARSIZE;
    s.data = bc3_block(200, 40, {0, 1, 2, 3, 4, 5, 6, 7, 7, 6, 5, 4, 3, 2, 1, 0}, 0x001F, 0x001F, 0x00, 0x00,
                       0x00, 0x00);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;
    CHECK(img.format == DdsFormat::Dxt5);
    CHECK(to_string(img.format) == "DXT5");

    const int table[8] = {200, 40, 176, 153, 131, 107, 85, 62};
    const int order[16] = {0, 1, 2, 3, 4, 5, 6, 7, 7, 6, 5, 4, 3, 2, 1, 0};
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            CHECK_PIXEL(img, x, y, 0, 0, 248, table[order[x + y * 4]]);
    CHECK_AVG_REF(img);
}

void test_dxt5_6alpha()
{
    // a0=40 < a1=200 -> 6-alpha mode, table {40,200,72,104,136,168,0,255}.
    // Colour: 0xFFFF -> r=248, g=252, b=248.
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_fourcc("DXT5");
    s.data = bc3_block(40, 200, {0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7}, 0xFFFF, 0xFFFF, 0x00, 0x00, 0x00,
                       0x00);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;
    const int table[8] = {40, 200, 72, 104, 136, 168, 0, 255};
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            const int a = table[(x + y * 4) & 7];
            CHECK_PIXEL(img, x, y, 248, 252, 248, a);
        }
    }
    // 0x00 alpha pixels are excluded from the RGB average; RGB is constant (248,252,248).
    // Alpha table sum = 40+200+72+104+136+168+0+255 = 975, each entry used twice -> 1950.
    CHECK_AVG(img, 248.0 / 255.0, 252.0 / 255.0, 248.0 / 255.0, 1950.0 / (16.0 * 255.0), 1e-6);
    CHECK_AVG_REF(img);
}

void test_dxt5_1x1()
{
    // Smallest possible BC3 mip: only pixel 0 of the block is visible.
    DdsSpec s;
    s.width = 1;
    s.height = 1;
    s.pf = pf_fourcc("DXT5");
    s.data = bc3_block(10, 250, {0, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7}, 0xF800, 0x0000, 0x00, 0x00,
                       0x00, 0x00);
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    CHECK(res.image->rgba().size() == 4);
    // alpha index 0 -> a0 = 10; colour index 0 -> red endpoint.
    CHECK_PIXEL(*res.image, 0, 0, 248, 0, 0, 10);
}

// ---------------------------------------------------------------------------------------
// Tests: mip chains, options, helpers
// ---------------------------------------------------------------------------------------

void test_mip_chains()
{
    // Uncompressed 4x4 RGBA8 with 3 mips: 4x4 red, 2x2 green, 1x1 blue (alpha 128).
    DdsSpec s;
    s.width = 4;
    s.height = 4;
    s.pf = pf_rgba8();
    s.flags = DDSD_MIPMAPCOUNT;
    s.caps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
    s.mip_count = 3;
    // A8R8G8B8 masks: pixel words 0xAARRGGBB (bytes B,G,R,A on disk).
    for (int i = 0; i < 16; ++i)
        put32(s.data, 0xFFFF0000u); // red
    for (int i = 0; i < 4; ++i)
        put32(s.data, 0xFF00FF00u); // green
    put32(s.data, 0x800000FFu);     // blue, alpha 128
    const auto bytes = make_dds(s);
    CHECK(bytes.size() == 128 + 64 + 16 + 4);

    // Default: mip 0 only, nothing after it is read.
    auto first = decode_dds(bytes);
    CHECK(first.ok());
    if (first.ok()) {
        const DdsImage& img = *first.image;
        CHECK(img.mip_count == 1);
        CHECK(img.mips.size() == 1);
        CHECK(img.file_mip_count == 3);
        CHECK(img.width == 4 && img.height == 4);
        CHECK_PIXEL(img, 3, 3, 255, 0, 0, 255);
        CHECK_AVG(img, 1.0, 0.0, 0.0, 1.0, 1e-6);
    }

    // All mips.
    DdsDecodeOptions all;
    all.mip_mode = DdsMipMode::All;
    auto full = decode_dds(bytes, all);
    CHECK(full.ok());
    if (full.ok()) {
        const DdsImage& img = *full.image;
        CHECK(img.mip_count == 3);
        CHECK(img.mips.size() == 3);
        CHECK(img.file_mip_count == 3);
        CHECK(img.mips[0].width == 4 && img.mips[0].height == 4 && img.mips[0].rgba.size() == 64);
        CHECK(img.mips[1].width == 2 && img.mips[1].height == 2 && img.mips[1].rgba.size() == 16);
        CHECK(img.mips[2].width == 1 && img.mips[2].height == 1 && img.mips[2].rgba.size() == 4);
        CHECK_MIP_PIXEL(img.mips[1], 2, 1, 1, 0, 255, 0, 255);
        CHECK_MIP_PIXEL(img.mips[2], 1, 0, 0, 0, 0, 255, 128);
        // Average always comes from mip 0.
        CHECK_AVG(img, 1.0, 0.0, 0.0, 1.0, 1e-6);
    }

    // Truncated chain: default decode still succeeds (mip 0 is complete), All fails cleanly.
    auto truncated = bytes;
    truncated.pop_back();
    first = decode_dds(truncated);
    CHECK(first.ok());
    full = decode_dds(truncated, all);
    CHECK_ERROR(full, "truncated pixel data");
    CHECK(!full.error.empty() && full.error.find("mip 2") != std::string::npos);

    // DXT1 4x4 (red) + 2x2 (green) chain.
    DdsSpec d;
    d.width = 4;
    d.height = 4;
    d.pf = pf_fourcc("DXT1");
    d.flags = DDSD_MIPMAPCOUNT | DDSD_LINEARSIZE;
    d.caps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
    d.mip_count = 2;
    append(d.data, bc1_block(0xF800, 0xF800, 0, 0, 0, 0));
    append(d.data, bc1_block(0x07E0, 0x07E0, 0, 0, 0, 0)); // 2x2 -> single 8-byte block
    const auto dbytes = make_dds(d);
    CHECK(dbytes.size() == 128 + 16);
    auto dfirst = decode_dds(dbytes);
    CHECK(dfirst.ok());
    if (dfirst.ok()) {
        CHECK(dfirst.image->mip_count == 1);
        CHECK(dfirst.image->file_mip_count == 2);
        CHECK_PIXEL(*dfirst.image, 0, 0, 248, 0, 0, 255);
    }
    auto dall = decode_dds(dbytes, all);
    CHECK(dall.ok());
    if (dall.ok()) {
        CHECK(dall.image->mips.size() == 2);
        CHECK(dall.image->mips[1].width == 2 && dall.image->mips[1].height == 2);
        CHECK(dall.image->mips[1].rgba.size() == 2 * 2 * 4);
        CHECK_MIP_PIXEL(dall.image->mips[1], 2, 1, 1, 0, 252, 0, 255);
    }

    // compute_average = false leaves the average zeroed but still decodes pixels.
    DdsDecodeOptions noavg;
    noavg.compute_average = false;
    auto plain = decode_dds(bytes, noavg);
    CHECK(plain.ok());
    if (plain.ok()) {
        CHECK_PIXEL(*plain.image, 0, 0, 255, 0, 0, 255);
        CHECK_AVG(*plain.image, 0.0, 0.0, 0.0, 0.0, 0.0);
    }
}

void test_bgra_helpers()
{
    DdsSpec s;
    s.width = 2;
    s.height = 2;
    s.pf = pf_rgba8();
    s.data = words32({0xFFFF0000u, 0x8000FF00u, 0x000000FFu, 0xFF6496C8u});
    auto res = decode_dds(make_dds(s));
    CHECK(res.ok());
    if (!res.ok())
        return;
    const DdsImage& img = *res.image;

    const auto bgra = to_bgra(img);
    CHECK(bgra.size() == 16);
    // Bytes B,G,R,A -> little-endian 0xAARRGGBB (int layout / DXGI B8G8R8A8).
    const std::uint32_t word0 = bgra[0] | (bgra[1] << 8) | (bgra[2] << 16) | (std::uint32_t(bgra[3]) << 24);
    const std::uint32_t word1 = bgra[4] | (bgra[5] << 8) | (bgra[6] << 16) | (std::uint32_t(bgra[7]) << 24);
    const std::uint32_t word2 = bgra[8] | (bgra[9] << 8) | (bgra[10] << 16) | (std::uint32_t(bgra[11]) << 24);
    const std::uint32_t word3 = bgra[12] | (bgra[13] << 8) | (bgra[14] << 16) | (std::uint32_t(bgra[15]) << 24);
    CHECK(word0 == 0xFFFF0000u);
    CHECK(word1 == 0x8000FF00u);
    CHECK(word2 == 0x000000FFu);
    CHECK(word3 == 0xFF6496C8u);
    CHECK(bgra[0] == 0 && bgra[1] == 0 && bgra[2] == 255 && bgra[3] == 255);

    std::vector<std::uint8_t> buf(16, 0xEE);
    rgba_to_bgra_copy(img.rgba(), buf);
    CHECK(buf == bgra);

    const auto bgra2 = rgba_to_bgra(img.rgba());
    CHECK(bgra2 == bgra);
    CHECK(rgba_to_bgra({}).empty());

    const DdsImage empty;
    CHECK(to_bgra(empty).empty());
}

void test_parse_header()
{
    DdsSpec s;
    s.width = 64;
    s.height = 32;
    s.pf = pf_fourcc("DXT5");
    s.pf.bit_count = 0;
    s.flags = DDSD_LINEARSIZE | DDSD_MIPMAPCOUNT;
    s.mip_count = 7;
    s.caps = DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX;
    s.pitch_or_linear = 4096;
    s.data.assign(16 * 8 * 7, 0); // enough for mip 0 only is fine for header parsing
    const auto bytes = make_dds(s);

    DdsHeaderInfo h;
    std::string err = "sentinel";
    CHECK(parse_dds_header(bytes, h, &err));
    CHECK(err.empty());
    CHECK(h.width == 64 && h.height == 32);
    CHECK(h.mip_map_count == 7);
    CHECK(h.declared_mip_count() == 7);
    CHECK(h.flags == (DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_LINEARSIZE | DDSD_MIPMAPCOUNT));
    CHECK(h.pitch_or_linear_size == 4096);
    CHECK(h.pixel_format.flags == DDPF_FOURCC);
    CHECK(h.pixel_format.four_cc_string() == "DXT5");
    CHECK(!h.pixel_format.is_dx10());
    CHECK(!h.has_dx10_header);
    CHECK(h.caps == (DDSCAPS_TEXTURE | DDSCAPS_MIPMAP | DDSCAPS_COMPLEX));

    // DX10 header is parsed for information even though decode_dds rejects it.
    DdsSpec d;
    d.width = 4;
    d.height = 4;
    d.pf = pf_fourcc("DX10");
    d.dx10 = words32({71, 3, 0, 1, 0}); // DXGI_FORMAT_BC1_UNORM, TEXTURE2D, arraySize 1
    d.data.assign(8, 0);
    const auto dbytes = make_dds(d);
    DdsHeaderInfo dh;
    err = "sentinel";
    CHECK(parse_dds_header(dbytes, dh, &err));
    CHECK(err.empty());
    CHECK(dh.has_dx10_header);
    CHECK(dh.pixel_format.is_dx10());
    CHECK(dh.dx10.dxgi_format == 71);
    CHECK(dh.dx10.resource_dimension == 3);
    CHECK(dh.dx10.array_size == 1);
    auto res = decode_dds(dbytes);
    CHECK_ERROR(res, "DX10");
    CHECK(res.error.find("dxgiFormat=71") != std::string::npos);

    // parse_dds_header failure leaves an error message.
    const std::vector<std::uint8_t> junk = {'N', 'O', 'P', 'E'};
    err.clear();
    CHECK(!parse_dds_header(junk, h, &err));
    CHECK(err.find("dwMagic") != std::string::npos);
}

// ---------------------------------------------------------------------------------------
// Tests: invalid input handling
// ---------------------------------------------------------------------------------------

void test_invalid_inputs()
{
    // Empty / tiny / bad magic.
    CHECK_ERROR(decode_dds(std::vector<std::uint8_t>{}), "too small");
    CHECK_ERROR(decode_dds(std::vector<std::uint8_t>{'D', 'D', 'S'}), "too small");
    {
        std::vector<std::uint8_t> v = {'D', 'D', 'S', 'X'};
        v.resize(200, 0);
        CHECK_ERROR(decode_dds(v), "dwMagic not 'DDS '");
    }

    // Valid baseline (1x1 RGBA8) used for field mutations.
    DdsSpec base;
    base.width = 1;
    base.height = 1;
    base.pf = pf_rgba8();
    base.data = words32({0xFF010203u});
    CHECK(decode_dds(make_dds(base)).ok());

    // Truncated header at every length from 4 to 127.
    {
        const auto good = make_dds(base);
        bool all_fail = true;
        for (std::size_t len = 4; len < DDS_BASE_HEADER_BYTES; ++len) {
            const auto res = decode_dds(std::span<const std::uint8_t>(good.data(), len));
            if (res.ok() || res.error.find("truncated header") == std::string::npos)
                all_fail = false;
        }
        CHECK(all_fail);
    }

    {
        DdsSpec s = base;
        s.dw_size = 123;
        CHECK_ERROR(decode_dds(make_dds(s)), "dwSize not 124");
    }
    {
        // Missing DDSD_WIDTH: zero the width bit by building flags manually through pf_size? Use raw patch.
        auto v = make_dds(base);
        const std::uint32_t flags = DDSD_CAPS | DDSD_HEIGHT | DDSD_PIXELFORMAT; // no DDSD_WIDTH
        v[8] = flags & 0xFF;
        v[9] = (flags >> 8) & 0xFF;
        v[10] = (flags >> 16) & 0xFF;
        v[11] = (flags >> 24) & 0xFF;
        CHECK_ERROR(decode_dds(v), "dwFlags missing required flags");
    }
    {
        DdsSpec s = base;
        s.width = 0;
        CHECK_ERROR(decode_dds(make_dds(s)), "invalid dimensions");
    }
    {
        DdsSpec s = base;
        s.height = 0;
        CHECK_ERROR(decode_dds(make_dds(s)), "invalid dimensions");
    }
    {
        DdsSpec s = base;
        s.width = 0x40000000u;
        s.height = 0x40000000u;
        CHECK_ERROR(decode_dds(make_dds(s)), "invalid dimensions");
    }
    {
        DdsSpec s = base;
        s.pf_size = 31;
        CHECK_ERROR(decode_dds(make_dds(s)), "dwSize not 32");
    }
    {
        DdsSpec s = base;
        s.pf.flags = 0;
        CHECK_ERROR(decode_dds(make_dds(s)), "dwFlags cannot be empty");
    }
    {
        DdsSpec s = base;
        s.caps = 0;
        CHECK_ERROR(decode_dds(make_dds(s)), "dwCaps missing required caps");
    }
    {
        DdsSpec s = base;
        s.caps3 = 1;
        CHECK_ERROR(decode_dds(make_dds(s)), "dwCaps3 is not empty");
    }
    {
        DdsSpec s = base;
        s.caps4 = 1;
        CHECK_ERROR(decode_dds(make_dds(s)), "dwCaps4 is not empty");
    }
    {
        DdsSpec s = base;
        s.reserved2 = 1;
        CHECK_ERROR(decode_dds(make_dds(s)), "dwReserved2 not zero");
    }
    {
        DdsSpec s = base;
        s.pf.flags = 0x80000000u; // no known colour-space flag
        CHECK_ERROR(decode_dds(make_dds(s)), "invalid dwFlags");
    }

    // Truncated / oversized pixel data.
    {
        DdsSpec s = base;
        s.data.pop_back(); // 3 of 4 bytes
        CHECK_ERROR(decode_dds(make_dds(s)), "truncated pixel data");
    }
    {
        DdsSpec s;
        s.width = 4;
        s.height = 4;
        s.pf = pf_fourcc("DXT1");
        s.data.assign(7, 0); // need 8
        CHECK_ERROR(decode_dds(make_dds(s)), "truncated pixel data");
    }
    {
        DdsSpec s;
        s.width = 4;
        s.height = 4;
        s.pf = pf_fourcc("DXT3");
        s.data.assign(15, 0); // need 16
        CHECK_ERROR(decode_dds(make_dds(s)), "truncated pixel data");
    }
    {
        // 5x5 DXT1 needs 2x2 = 4 blocks * 8 = 32 bytes, not 2*8.
        DdsSpec s;
        s.width = 5;
        s.height = 5;
        s.pf = pf_fourcc("DXT1");
        s.data.assign(24, 0);
        CHECK_ERROR(decode_dds(make_dds(s)), "truncated pixel data");
    }
    {
        // Huge declared image with tiny data: rejected via size check, no allocation attempted.
        DdsSpec s;
        s.width = 65536;
        s.height = 65536;
        s.pf = pf_rgba8();
        s.data.assign(16, 0);
        CHECK_ERROR(decode_dds(make_dds(s)), "truncated pixel data");
    }

    // Unsupported / empty fourCC.
    {
        DdsSpec s;
        s.width = 4;
        s.height = 4;
        s.pf = pf_fourcc("ATI2");
        s.data.assign(16, 0);
        auto res = decode_dds(make_dds(s));
        CHECK_ERROR(res, "Unsupported");
        CHECK(res.error.find("ATI2") != std::string::npos);
    }
    for (const char* cc : {"DXT2", "DXT4", "BC4U", "DX10"}) {
        DdsSpec s;
        s.width = 4;
        s.height = 4;
        s.pf = pf_fourcc(cc);
        if (std::string(cc) == "DX10") {
            s.dx10 = words32({80, 3, 0, 1, 0});
            s.data.assign(8, 0);
        } else {
            s.data.assign(16, 0);
        }
        const auto res = decode_dds(make_dds(s));
        CHECK_ERROR(res, "Unsupported");
    }
    {
        DdsSpec s;
        s.width = 4;
        s.height = 4;
        s.pf = pf_fourcc("\0\0\0\0");
        s.data.assign(16, 0);
        CHECK_ERROR(decode_dds(make_dds(s)), "dwFourCC is empty");
    }
    {
        // DX10 fourCC without room for the 20-byte extension.
        DdsSpec s;
        s.width = 4;
        s.height = 4;
        s.pf = pf_fourcc("DX10");
        s.data.assign(4, 0);
        CHECK_ERROR(decode_dds(make_dds(s)), "truncated DX10 extended header");
    }
    {
        // Non-printable fourCC is sanitised in the error message.
        DdsSpec s;
        s.width = 4;
        s.height = 4;
        s.pf = {DDPF_FOURCC, {'A', '\x01', 'B', '\0'}, 0, 0, 0, 0, 0};
        s.data.assign(16, 0);
        auto res = decode_dds(make_dds(s));
        CHECK_ERROR(res, "fourCC 'A.B.'");
    }

    // Uncompressed pixel-format validation.
    {
        DdsSpec s = base;
        s.pf.bit_count = 12;
        s.data.assign(4, 0);
        CHECK_ERROR(decode_dds(make_dds(s)), "dwRGBBitCount 12");
    }
    {
        DdsSpec s = base;
        s.pf.bit_count = 0;
        CHECK_ERROR(decode_dds(make_dds(s)), "dwRGBBitCount 0");
    }
    {
        DdsSpec s = base;
        s.pf.r = 0;
        s.pf.g = 0;
        s.pf.b = 0;
        CHECK_ERROR(decode_dds(make_dds(s)), "RGB bit masks are zero");
    }
    {
        DdsSpec s = base;
        s.pf.bit_count = 16; // masks need 32 bits
        CHECK_ERROR(decode_dds(make_dds(s)), "bit mask exceeds");
    }
    {
        DdsSpec s = base;
        s.pf.g = 0x00FF0000u; // same as R
        CHECK_ERROR(decode_dds(make_dds(s)), "overlap");
    }
    {
        DdsSpec s = base;
        s.pf.a = 0x0000FF00u; // alpha overlaps G
        CHECK_ERROR(decode_dds(make_dds(s)), "overlap");
    }
    {
        DdsSpec s = base;
        s.pf = {DDPF_YUV, {}, 16, 0xFF, 0xFF00, 0, 0};
        s.data.assign(2, 0);
        CHECK_ERROR(decode_dds(make_dds(s)), "YUV");
    }
    {
        // Alpha-only with a bad bit count.
        DdsSpec s = base;
        s.pf = {DDPF_ALPHA, {}, 4, 0, 0, 0, 0xF};
        s.data.assign(1, 0);
        CHECK_ERROR(decode_dds(make_dds(s)), "dwRGBBitCount 4");
    }
    {
        // Luminance mask outside 8 bits.
        DdsSpec s = base;
        s.pf = {DDPF_LUMINANCE, {}, 8, 0xFFF, 0, 0, 0};
        s.data.assign(1, 0);
        CHECK_ERROR(decode_dds(make_dds(s)), "bit mask exceeds");
    }
    {
        // Excessive mip count is only an error when All is requested.
        DdsSpec s;
        s.width = 4;
        s.height = 4;
        s.pf = pf_fourcc("DXT1");
        s.flags = DDSD_MIPMAPCOUNT;
        s.mip_count = 33;
        s.data.assign(8, 0);
        CHECK(decode_dds(make_dds(s)).ok());
        DdsDecodeOptions all;
        all.mip_mode = DdsMipMode::All;
        CHECK_ERROR(decode_dds(make_dds(s), all), "dwMipMapCount 33");
        s.mip_count = 0; // DDSD_MIPMAPCOUNT with count 0 -> treated as single level
        auto res = decode_dds(make_dds(s), all);
        CHECK(res.ok());
        if (res.ok())
            CHECK(res.image->mip_count == 1 && res.image->file_mip_count == 1);
    }

    // Garbage of various lengths, including things that start with the right magic.
    {
        std::uint32_t rng = 0x12345678u;
        auto next = [&rng]() {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            return rng;
        };
        int bad_ok = 0;
        for (int iter = 0; iter < 400; ++iter) {
            const std::size_t len = 1 + (next() % 600);
            std::vector<std::uint8_t> v(len);
            for (auto& b : v)
                b = static_cast<std::uint8_t>(next());
            if ((iter % 2) == 0 && len >= 4) {
                v[0] = 'D';
                v[1] = 'D';
                v[2] = 'S';
                v[3] = ' ';
            }
            const auto res = decode_dds(v);
            if (res.ok())
                ++bad_ok;
            else if (res.error.empty())
                ++g_failures;
        }
        // Random headers are essentially never valid; allow zero accidental successes.
        CHECK(bad_ok == 0);
    }
}

} // namespace

int main()
{
    std::printf("DDS decoder tests\n");
    run("rgba8_uncompressed", test_rgba8_uncompressed);
    run("rgba8_masks_and_order", test_rgba8_masks_and_order);
    run("rgb_uncompressed_variants", test_rgb_uncompressed_variants);
    run("alpha_and_luminance", test_alpha_and_luminance);
    run("dxt1_4color", test_dxt1_4color);
    run("dxt1_solid_red", test_dxt1_solid_red);
    run("dxt1_1bit_alpha", test_dxt1_1bit_alpha);
    run("dxt1_all_transparent_average_fallback", test_dxt1_all_transparent_average_fallback);
    run("dxt1_non_multiple_of_4", test_dxt1_non_multiple_of_4);
    run("dxt3_alpha", test_dxt3_alpha);
    run("dxt3_four_color_always", test_dxt3_four_color_always);
    run("dxt5_four_color_always", test_dxt5_four_color_always);
    run("dxt5_8alpha", test_dxt5_8alpha);
    run("dxt5_6alpha", test_dxt5_6alpha);
    run("dxt5_1x1", test_dxt5_1x1);
    run("mip_chains", test_mip_chains);
    run("bgra_helpers", test_bgra_helpers);
    run("parse_header", test_parse_header);
    run("invalid_inputs", test_invalid_inputs);
    std::printf("%d checks, %d failures -> %s\n", g_checks, g_failures, g_failures == 0 ? "ALL PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
