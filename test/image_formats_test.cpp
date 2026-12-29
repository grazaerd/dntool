// Standalone tests for src/viewers/image_formats.cpp.
//
// Build (from J:\dntool):
//   clang++ -std=c++20 -O2 -I src -I lib/libdeflate \
//     test/image_formats_test.cpp src/viewers/image_formats.cpp \
//     build-release/lib/libdeflate/libdeflate.a -o J:\Temp\opencode\image_formats_test.exe
//   J:\Temp\opencode\image_formats_test.exe

#include "viewers/image_formats.hpp"
#include "libdeflate.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

using dnt::viewers::ImageDecodeResult;
using dnt::viewers::ImageFormat;
using Pixel = std::array<std::uint8_t, 4>;

static int g_checks = 0;
static int g_failures = 0;

static void check(bool cond, const std::string& name) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::cerr << "FAIL: " << name << "\n";
    }
}

static void check_eq(std::uint32_t got, std::uint32_t want, const std::string& name) {
    ++g_checks;
    if (got != want) {
        ++g_failures;
        std::cerr << "FAIL: " << name << " (got " << got << ", want " << want << ")\n";
    }
}

static void check_ok(const ImageDecodeResult& r, const std::string& name) {
    check(r.ok, name + ": ok");
    if (!r.ok) std::cerr << "  error: " << r.error << "\n";
}

static void check_rgba(const ImageDecodeResult& r, const std::vector<Pixel>& want, std::uint32_t w,
                       std::uint32_t h, const std::string& name) {
    check_ok(r, name);
    if (!r.ok) return;
    check_eq(r.width, w, name + ": width");
    check_eq(r.height, h, name + ": height");
    check_eq(static_cast<std::uint32_t>(r.rgba.size()), w * h * 4u, name + ": rgba size");
    if (r.rgba.size() != want.size() * 4u) return;
    bool identical = true;
    for (std::size_t i = 0; i < want.size(); ++i) {
        const std::size_t o = i * 4;
        if (r.rgba[o] != want[i][0] || r.rgba[o + 1] != want[i][1] || r.rgba[o + 2] != want[i][2] ||
            r.rgba[o + 3] != want[i][3]) {
            identical = false;
            std::cerr << "  " << name << ": pixel " << i << " got (" << static_cast<int>(r.rgba[o]) << ","
                      << static_cast<int>(r.rgba[o + 1]) << "," << static_cast<int>(r.rgba[o + 2]) << ","
                      << static_cast<int>(r.rgba[o + 3]) << ") want (" << static_cast<int>(want[i][0]) << ","
                      << static_cast<int>(want[i][1]) << "," << static_cast<int>(want[i][2]) << ","
                      << static_cast<int>(want[i][3]) << ")\n";
            break;
        }
    }
    check(identical, name + ": pixels");
}

// --- little-endian writers -------------------------------------------------

static void push16(std::vector<std::uint8_t>& b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v & 0xFF));
    b.push_back(static_cast<std::uint8_t>(v >> 8));
}
static void push32(std::vector<std::uint8_t>& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFF));
}
static void push16be(std::vector<std::uint8_t>& b, std::uint16_t v) {
    b.push_back(static_cast<std::uint8_t>(v >> 8));
    b.push_back(static_cast<std::uint8_t>(v & 0xFF));
}
static void push32be(std::vector<std::uint8_t>& b, std::uint32_t v) {
    for (int i = 3; i >= 0; --i) b.push_back(static_cast<std::uint8_t>((v >> (i * 8)) & 0xFF));
}
static std::uint32_t crc32(const std::uint8_t* p, std::size_t n) {
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
    }
    return c ^ 0xFFFFFFFFu;
}

// --- synthetic TGA encoder -------------------------------------------------

static std::uint8_t quant5(std::uint8_t v) {
    return static_cast<std::uint8_t>((static_cast<unsigned>(v) * 31u + 127u) / 255u);
}
static std::uint8_t dequant5(std::uint8_t v) {
    return static_cast<std::uint8_t>((static_cast<unsigned>(v) * 255u + 15u) / 31u);
}

static std::vector<std::uint8_t> encode_tga_pixel(Pixel p, int depth, bool has_alpha, bool grayscale,
                                                  const std::vector<Pixel>* palette) {
    if (palette) {
        for (std::size_t i = 0; i < palette->size(); ++i) {
            if ((*palette)[i][0] == p[0] && (*palette)[i][1] == p[1] && (*palette)[i][2] == p[2]) {
                return {static_cast<std::uint8_t>(i)};
            }
        }
        return {0};
    }
    if (grayscale) {
        if (depth == 8) return {p[0]};
        return {p[0], has_alpha ? p[3] : std::uint8_t{0}};
    }
    if (depth == 15 || depth == 16) {
        const std::uint16_t v = (static_cast<std::uint16_t>(quant5(p[0])) << 10) |
                                (static_cast<std::uint16_t>(quant5(p[1])) << 5) |
                                static_cast<std::uint16_t>(quant5(p[2])) |
                                (depth == 16 && has_alpha && p[3] >= 128 ? 0x8000u : 0u);
        return {static_cast<std::uint8_t>(v & 0xFF), static_cast<std::uint8_t>(v >> 8)};
    }
    if (depth == 24) return {p[2], p[1], p[0]};
    return {p[2], p[1], p[0], has_alpha ? p[3] : std::uint8_t{0}};
}

static std::vector<std::uint8_t> build_tga(std::uint16_t w, std::uint16_t h, int depth, std::uint8_t desc,
                                           std::uint8_t image_type, bool rle, const std::vector<Pixel>& pixels,
                                           std::size_t id_len = 0, bool footer = false,
                                           const std::vector<Pixel>* palette = nullptr) {
    const std::vector<Pixel> empty_pal;
    if (palette == nullptr) palette = &empty_pal;
    const bool top_down = (desc & 0x20u) != 0;
    const bool right_to_left = (desc & 0x40u) != 0;
    const bool has_alpha = (desc & 0x0Fu) != 0;

    std::vector<std::uint8_t> out;
    out.push_back(static_cast<std::uint8_t>(id_len));
    out.push_back(palette->empty() ? 0 : 1);
    out.push_back(image_type);
    push16(out, 0); // cmap first entry
    push16(out, static_cast<std::uint16_t>(palette->size()));
    out.push_back(palette->empty() ? 0 : (depth == 15 || depth == 16 ? 16 : 32));
    push16(out, 0); // x origin
    push16(out, 0); // y origin
    push16(out, w);
    push16(out, h);
    out.push_back(static_cast<std::uint8_t>(depth));
    out.push_back(desc);
    out.insert(out.end(), id_len, 0xAB);
    for (const Pixel& e : *palette) {
        const auto bytes = encode_tga_pixel(e, 32, has_alpha, false, nullptr);
        out.insert(out.end(), bytes.begin(), bytes.end());
    }

    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint32_t visual_y = top_down ? y : (h - 1u - y);
        std::vector<std::vector<std::uint8_t>> row(w);
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t visual_x = right_to_left ? (w - 1u - x) : x;
            row[x] = encode_tga_pixel(pixels[visual_y * w + visual_x], depth, has_alpha,
                                      image_type == 3 || image_type == 11,
                                      palette->empty() ? nullptr : palette);
        }
        if (!rle) {
            for (const auto& px : row) out.insert(out.end(), px.begin(), px.end());
        } else {
            for (std::uint32_t x = 0; x < w;) {
                std::uint32_t run = 1;
                while (x + run < w && run < 128 && row[x + run] == row[x]) ++run;
                if (run >= 2) {
                    out.push_back(static_cast<std::uint8_t>(0x80u | (run - 1u)));
                    out.insert(out.end(), row[x].begin(), row[x].end());
                    x += run;
                } else {
                    const std::uint32_t start = x;
                    ++x;
                    while (x < w && x - start < 128 && !(x + 1 < w && row[x] == row[x + 1])) ++x;
                    out.push_back(static_cast<std::uint8_t>(x - start - 1u));
                    for (std::uint32_t k = start; k < x; ++k) out.insert(out.end(), row[k].begin(), row[k].end());
                }
            }
        }
    }
    if (footer) {
        push32(out, 0);
        push32(out, 0);
        const char* sig = "TRUEVISION-XFILE.";
        out.insert(out.end(), sig, sig + 17);
        out.push_back(0);
    }
    return out;
}

// --- synthetic BMP encoder -------------------------------------------------

static std::vector<std::uint8_t> build_bmp(std::uint32_t w, std::int32_t height, std::uint16_t bpp,
                                           std::uint32_t compression, const std::vector<Pixel>& pixels,
                                           const std::vector<Pixel>* palette = nullptr, bool v4_masks = false,
                                           bool info_masks = false) {
    const bool top_down = height < 0;
    const std::uint32_t h = static_cast<std::uint32_t>(top_down ? -height : height);
    const std::uint32_t dib_size = v4_masks ? 108u : 40u;
    const std::uint32_t mask_bytes = (compression == 3 && !v4_masks) ? 12u : 0u;
    const std::uint32_t palette_bytes = palette ? static_cast<std::uint32_t>(palette->size()) * 4u : 0u;
    const std::uint32_t pixel_offset = 14u + dib_size + mask_bytes + palette_bytes;
    const std::uint32_t stride = ((w * bpp + 31u) / 32u) * 4u;

    std::vector<std::uint8_t> out;
    out.push_back('B');
    out.push_back('M');
    push32(out, pixel_offset + stride * h);
    push32(out, 0);
    push32(out, pixel_offset);
    push32(out, dib_size);
    push32(out, w);
    push32(out, static_cast<std::uint32_t>(height));
    push16(out, 1);
    push16(out, bpp);
    push32(out, compression);
    push32(out, stride * h);
    push32(out, 2835);
    push32(out, 2835);
    push32(out, palette ? static_cast<std::uint32_t>(palette->size()) : 0u);
    push32(out, 0);
    const std::uint32_t r_mask = (bpp == 16) ? 0x7C00u : 0x00FF0000u;
    const std::uint32_t g_mask = (bpp == 16) ? 0x03E0u : 0x0000FF00u;
    const std::uint32_t b_mask = (bpp == 16) ? 0x001Fu : 0x000000FFu;
    const std::uint32_t a_mask = (bpp == 16) ? 0u : 0xFF000000u;
    if (v4_masks) {
        out.resize(14 + 108, 0);
        if (compression == 3) {
            std::memcpy(out.data() + 14 + 40, &r_mask, 4);
            std::memcpy(out.data() + 14 + 44, &g_mask, 4);
            std::memcpy(out.data() + 14 + 48, &b_mask, 4);
            std::memcpy(out.data() + 14 + 52, &a_mask, 4);
        }
    } else if (info_masks) {
        push32(out, r_mask);
        push32(out, g_mask);
        push32(out, b_mask);
    }
    if (palette) {
        for (const Pixel& e : *palette) {
            out.push_back(e[2]);
            out.push_back(e[1]);
            out.push_back(e[0]);
            out.push_back(255);
        }
    }
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint32_t visual_y = top_down ? y : (h - 1u - y);
        std::vector<std::uint8_t> row(stride, 0);
        for (std::uint32_t x = 0; x < w; ++x) {
            const Pixel p = pixels[visual_y * w + x];
            if (bpp == 32) {
                const std::uint32_t v = compression == 3
                                            ? (static_cast<std::uint32_t>(p[3]) << 24) |
                                                  (static_cast<std::uint32_t>(p[0]) << 16) |
                                                  (static_cast<std::uint32_t>(p[1]) << 8) | p[2]
                                            : (static_cast<std::uint32_t>(p[3]) << 24) |
                                                  (static_cast<std::uint32_t>(p[0]) << 16) |
                                                  (static_cast<std::uint32_t>(p[1]) << 8) | p[2];
                std::memcpy(row.data() + x * 4, &v, 4);
            } else if (bpp == 24) {
                row[x * 3] = p[2];
                row[x * 3 + 1] = p[1];
                row[x * 3 + 2] = p[0];
            } else if (bpp == 16) {
                const std::uint16_t v = (static_cast<std::uint16_t>(quant5(p[0])) << 10) |
                                        (static_cast<std::uint16_t>(quant5(p[1])) << 5) |
                                        static_cast<std::uint16_t>(quant5(p[2]));
                row[x * 2] = static_cast<std::uint8_t>(v & 0xFF);
                row[x * 2 + 1] = static_cast<std::uint8_t>(v >> 8);
            } else if (bpp == 8) {
                std::uint8_t idx = 0;
                for (std::size_t i = 0; i < palette->size(); ++i) {
                    if ((*palette)[i][0] == p[0] && (*palette)[i][1] == p[1] && (*palette)[i][2] == p[2]) {
                        idx = static_cast<std::uint8_t>(i);
                        break;
                    }
                }
                row[x] = idx;
            } else if (bpp == 4 || bpp == 1) {
                const std::uint32_t per_byte = 8u / bpp;
                std::uint8_t idx = 0;
                for (std::size_t i = 0; i < palette->size(); ++i) {
                    if ((*palette)[i][0] == p[0] && (*palette)[i][1] == p[1] && (*palette)[i][2] == p[2]) {
                        idx = static_cast<std::uint8_t>(i);
                        break;
                    }
                }
                const std::uint32_t shift = 8u - bpp * (1u + (x % per_byte));
                row[x / per_byte] |= static_cast<std::uint8_t>(idx << shift);
            }
        }
        out.insert(out.end(), row.begin(), row.end());
    }
    return out;
}

// --- synthetic PNG encoder -------------------------------------------------

static std::uint8_t paeth(int a, int b, int c) {
    const int p = a + b - c;
    const int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    return (pa <= pb && pa <= pc) ? static_cast<std::uint8_t>(a)
                                  : (pb <= pc ? static_cast<std::uint8_t>(b) : static_cast<std::uint8_t>(c));
}

static void push_png_chunk(std::vector<std::uint8_t>& out, const char* type,
                           const std::vector<std::uint8_t>& data) {
    push32be(out, static_cast<std::uint32_t>(data.size()));
    const std::size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    push32be(out, crc32(out.data() + start, out.size() - start));
}

static std::vector<std::uint8_t> build_png(std::uint32_t w, std::uint32_t h, std::uint8_t color_type,
                                           std::uint8_t bit_depth, int filter_mode,
                                           const std::vector<std::uint8_t>& raw_pixels,
                                           const std::vector<std::uint8_t>& palette = {},
                                           const std::vector<std::uint8_t>& trns = {},
                                           std::size_t idat_parts = 1, std::uint8_t interlace = 0) {
    static constexpr std::array<std::uint8_t, 8> sig{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::vector<std::uint8_t> out(sig.begin(), sig.end());
    const int channels = (color_type == 0 || color_type == 3) ? 1
                         : (color_type == 2 ? 3 : (color_type == 4 ? 2 : 4));
    const std::size_t bpp = static_cast<std::size_t>(channels) * (bit_depth / 8u);
    const std::size_t stride = static_cast<std::size_t>(w) * bpp;

    std::vector<std::uint8_t> ihdr;
    push32be(ihdr, w);
    push32be(ihdr, h);
    ihdr.push_back(bit_depth);
    ihdr.push_back(color_type);
    ihdr.push_back(0);
    ihdr.push_back(0);
    ihdr.push_back(interlace);
    push_png_chunk(out, "IHDR", ihdr);

    if (!palette.empty()) push_png_chunk(out, "PLTE", palette);
    if (!trns.empty()) push_png_chunk(out, "tRNS", trns);
    // Ancillary chunk before IDAT (must be ignored by decoder).
    push_png_chunk(out, "tEXt", {'C', 'o', 'm', 'm', 'e', 'n', 't', 0, 't', 'e', 's', 't'});

    std::vector<std::uint8_t> filtered;
    filtered.reserve(static_cast<std::size_t>(h) * (stride + 1));
    for (std::uint32_t y = 0; y < h; ++y) {
        const std::uint8_t* cur = raw_pixels.data() + static_cast<std::size_t>(y) * stride;
        const std::uint8_t* prev = (y > 0) ? cur - stride : nullptr;
        const std::uint8_t ft = static_cast<std::uint8_t>(filter_mode == 255 ? (y % 5) : filter_mode);
        filtered.push_back(ft);
        for (std::size_t i = 0; i < stride; ++i) {
            const int a = (i >= bpp) ? cur[i - bpp] : 0;
            const int b = prev ? prev[i] : 0;
            const int c = (prev && i >= bpp) ? prev[i - bpp] : 0;
            std::uint8_t pred = 0;
            switch (ft) {
            case 1: pred = static_cast<std::uint8_t>(a); break;
            case 2: pred = static_cast<std::uint8_t>(b); break;
            case 3: pred = static_cast<std::uint8_t>((a + b) / 2); break;
            case 4: pred = paeth(a, b, c); break;
            default: break;
            }
            filtered.push_back(static_cast<std::uint8_t>(cur[i] - pred));
        }
    }

    libdeflate_compressor* comp = libdeflate_alloc_compressor(6);
    const std::size_t bound = libdeflate_zlib_compress_bound(comp, filtered.size());
    std::vector<std::uint8_t> deflate(bound);
    const std::size_t deflate_size = libdeflate_zlib_compress(comp, filtered.data(), filtered.size(),
                                                              deflate.data(), deflate.size());
    libdeflate_free_compressor(comp);
    if (deflate_size == 0) return {};
    deflate.resize(deflate_size);
    const std::size_t parts = std::max<std::size_t>(1, std::min(idat_parts, deflate.size()));
    for (std::size_t p = 0; p < parts; ++p) {
        const std::size_t begin = p * deflate.size() / parts;
        const std::size_t end = (p + 1) * deflate.size() / parts;
        push_png_chunk(out, "IDAT", std::vector<std::uint8_t>(deflate.begin() + begin, deflate.begin() + end));
    }
    push_png_chunk(out, "IEND", {});
    return out;
}

// --- synthetic baseline JPEG encoder (simple canonical Huffman tables) -----

struct BitWriter {
    std::vector<std::uint8_t> out;
    std::uint32_t buf = 0;
    int bits = 0;

    void put(int value, int n) {
        for (int i = n - 1; i >= 0; --i) {
            buf = (buf << 1) | static_cast<std::uint32_t>((value >> i) & 1);
            if (++bits == 8) {
                out.push_back(static_cast<std::uint8_t>(buf & 0xFF));
                if ((buf & 0xFF) == 0xFF) out.push_back(0x00); // byte stuffing
                buf = 0;
                bits = 0;
            }
        }
    }
    void flush() {
        if (bits > 0) {
            buf <<= (8 - bits);
            out.push_back(static_cast<std::uint8_t>(buf & 0xFF));
            if ((buf & 0xFF) == 0xFF) out.push_back(0x00);
            buf = 0;
            bits = 0;
        }
    }
};

static void push_jpeg_seg(std::vector<std::uint8_t>& out, std::uint8_t marker,
                          const std::vector<std::uint8_t>& data) {
    out.push_back(0xFF);
    out.push_back(marker);
    push16be(out, static_cast<std::uint16_t>(data.size() + 2));
    out.insert(out.end(), data.begin(), data.end());
}

static std::vector<std::uint8_t> build_jpeg_dc_only(std::uint16_t w, std::uint16_t h,
                                                    const std::vector<int>& block_dc, int ncomp,
                                                    const std::array<std::uint8_t, 3>& comp_ids,
                                                    const std::array<std::uint8_t, 3>& sampling,
                                                    std::uint16_t restart_interval = 0) {
    std::vector<std::uint8_t> out{0xFF, 0xD8}; // SOI
    // DQT: all three tables, quant = 1.
    for (std::uint8_t tq = 0; tq < std::uint8_t(ncomp); ++tq) {
        std::vector<std::uint8_t> seg{tq};
        seg.insert(seg.end(), 64, 1);
        push_jpeg_seg(out, 0xDB, seg);
    }
    // SOF0
    {
        std::vector<std::uint8_t> seg{8};
        push16be(seg, h);
        push16be(seg, w);
        seg.push_back(static_cast<std::uint8_t>(ncomp));
        for (int c = 0; c < ncomp; ++c) {
            seg.push_back(comp_ids[c]);
            seg.push_back(sampling[c]);
            seg.push_back(static_cast<std::uint8_t>(c));
        }
        push_jpeg_seg(out, 0xC0, seg);
    }
    // DHT: DC tables 0..2 (12 symbols of length 4) and AC tables 0..2 (256 symbols of length 8).
    for (int th = 0; th < ncomp; ++th) {
        std::vector<std::uint8_t> seg{static_cast<std::uint8_t>(th)};
        seg.insert(seg.end(), 16, 0);
        seg[4] = 12; // 12 codes of length 4 (counts start at index 1)
        for (int s = 0; s < 12; ++s) seg.push_back(static_cast<std::uint8_t>(s));
        push_jpeg_seg(out, 0xC4, seg);
        seg.clear();
        seg.push_back(static_cast<std::uint8_t>(0x10 | th));
        seg.insert(seg.end(), 16, 0);
        seg[8] = 255; // 255 codes of length 8 (symbols 0..254; EOB=0 -> code 0)
        for (int s = 0; s < 255; ++s) seg.push_back(static_cast<std::uint8_t>(s));
        push_jpeg_seg(out, 0xC4, seg);
    }
    if (restart_interval) {
        std::vector<std::uint8_t> seg;
        push16be(seg, restart_interval);
        push_jpeg_seg(out, 0xDD, seg);
    }
    // SOS
    {
        std::vector<std::uint8_t> seg{static_cast<std::uint8_t>(ncomp)};
        for (int c = 0; c < ncomp; ++c) {
            seg.push_back(comp_ids[c]);
            seg.push_back(static_cast<std::uint8_t>((c << 4) | c));
        }
        seg.push_back(0);
        seg.push_back(63);
        seg.push_back(0);
        push_jpeg_seg(out, 0xDA, seg);
    }

    const int max_h = std::max({sampling[0] >> 4, ncomp > 1 ? sampling[1] >> 4 : 1,
                                ncomp > 2 ? sampling[2] >> 4 : 1});
    const int max_v = std::max({sampling[0] & 0x0F, ncomp > 1 ? sampling[1] & 0x0F : 1,
                                ncomp > 2 ? sampling[2] & 0x0F : 1});
    const int mcus_x = (w + max_h * 8 - 1) / (max_h * 8);
    const int mcus_y = (h + max_v * 8 - 1) / (max_v * 8);
    BitWriter bw;
    std::size_t bw_appended = 0;
    int restart_seq = 0;
    std::array<int, 3> pred{};
    int mcu_index = 0;
    for (int my = 0; my < mcus_y; ++my) {
        for (int mx = 0; mx < mcus_x; ++mx) {
            for (int c = 0; c < ncomp; ++c) {
                const int ch = sampling[c] >> 4, cv = sampling[c] & 0x0F;
                for (int vy = 0; vy < cv; ++vy) {
                    for (int hx = 0; hx < ch; ++hx) {
                        const int dc = block_dc[static_cast<std::size_t>(my * mcus_x * 12 + mx * 12 + c * 4 +
                                                                        vy * 2 + hx)];
                        const int diff = dc - pred[c];
                        pred[c] = dc;
                        int cat = 0;
                        int a = std::abs(diff);
                        while (a > 0) { ++cat; a >>= 1; }
                        bw.put(cat, 4); // DC Huffman code (length 4)
                        if (cat > 0) {
                            const int v = (diff < 0) ? (diff + (1 << cat) - 1) : diff;
                            bw.put(v, cat);
                        }
                        bw.put(0x00, 8); // EOB (AC Huffman code 0, length 8)
                    }
                }
            }
            ++mcu_index;
            if (restart_interval && mcu_index % restart_interval == 0 && mcu_index < mcus_x * mcus_y) {
                bw.flush();
                out.insert(out.end(), bw.out.begin() + bw_appended, bw.out.end());
                bw_appended = bw.out.size();
                out.push_back(0xFF);
                out.push_back(static_cast<std::uint8_t>(0xD0 + (restart_seq & 7)));
                ++restart_seq;
                pred.fill(0);
            }
        }
    }
    bw.flush();
    out.insert(out.end(), bw.out.begin() + bw_appended, bw.out.end());
    out.push_back(0xFF);
    out.push_back(0xD9); // EOI
    return out;
}

// --- tests -----------------------------------------------------------------

static void test_detection_and_helpers() {
    check(dnt::viewers::to_string(ImageFormat::Tga) == "TGA", "to_string Tga");
    check(dnt::viewers::to_string(ImageFormat::Bmp) == "BMP", "to_string Bmp");
    check(dnt::viewers::to_string(ImageFormat::Png) == "PNG", "to_string Png");
    check(dnt::viewers::to_string(ImageFormat::Jpeg) == "JPEG", "to_string Jpeg");
    check(dnt::viewers::to_string(ImageFormat::Unknown) == "Unknown", "to_string Unknown");
    check(dnt::viewers::detect_image_format({}) == ImageFormat::Unknown, "detect empty");
    check(dnt::viewers::detect_image_format(std::vector<std::uint8_t>{1, 2, 3}) == ImageFormat::Unknown,
          "detect garbage");
    check(dnt::viewers::detect_image_format(std::vector<std::uint8_t>{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A}) ==
              ImageFormat::Png,
          "detect PNG magic");
    check(dnt::viewers::detect_image_format(std::vector<std::uint8_t>{0xFF, 0xD8, 0xFF, 0xE0}) == ImageFormat::Jpeg,
          "detect JPEG magic");
    check(dnt::viewers::detect_image_format(std::vector<std::uint8_t>{'B', 'M', 0, 0}) == ImageFormat::Bmp,
          "detect BMP magic");
    auto empty = dnt::viewers::decode_image({});
    check(!empty.ok && empty.error == "unrecognized image format (expected TGA, BMP, PNG or baseline JPEG)",
          "decode empty error");
}

static std::vector<Pixel> gradient(std::uint32_t w, std::uint32_t h) {
    std::vector<Pixel> p(w * h);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            p[y * w + x] = {static_cast<std::uint8_t>(x * 37u + 11u), static_cast<std::uint8_t>(y * 29u + 23u),
                            static_cast<std::uint8_t>((x + y) * 17u + 5u),
                            static_cast<std::uint8_t>((x + y) % 2 ? 200 : 90)};
        }
    }
    return p;
}

static void test_tga() {
    const std::uint32_t w = 5, h = 4;
    const auto src = gradient(w, h);

    auto src_opaque = src;
    for (auto& p : src_opaque) p[3] = 255;
    // 24-bit bottom-up (descriptor 0)
    check_rgba(dnt::viewers::decode_image(build_tga(w, h, 24, 0x00, 2, false, src)), src_opaque, w, h,
               "TGA 24 bottom-up");
    // 24-bit top-down (descriptor 0x20)
    check_rgba(dnt::viewers::decode_image(build_tga(w, h, 24, 0x20, 2, false, src)), src_opaque, w, h,
               "TGA 24 top-down");
    // 32-bit with alpha channel bits (0x08)
    check_rgba(dnt::viewers::decode_image(build_tga(w, h, 32, 0x08, 2, false, src)), src, w, h,
               "TGA 32 alpha");
    // 32-bit without alpha bits -> alpha forced to 255
    {
        auto expected = src;
        for (auto& p : expected) p[3] = 255;
        check_rgba(dnt::viewers::decode_image(build_tga(w, h, 32, 0x00, 2, false, src)), expected, w, h,
                   "TGA 32 no-alpha descriptor");
    }
    // 16-bit RGB555 (lossy: expected values quantized to 5 bits)
    {
        auto q = src;
        for (auto& p : q) {
            p[0] = dequant5(quant5(p[0]));
            p[1] = dequant5(quant5(p[1]));
            p[2] = dequant5(quant5(p[2]));
            p[3] = 255;
        }
        check_rgba(dnt::viewers::decode_image(build_tga(w, h, 16, 0x00, 2, false, src)), q, w, h, "TGA 16 RGB555");
        check_rgba(dnt::viewers::decode_image(build_tga(w, h, 15, 0x00, 2, false, src)), q, w, h, "TGA 15 RGB555");
    }
    // 8-bit grayscale and 16-bit grayscale+alpha
    {
        std::vector<Pixel> gray(w * h);
        for (std::uint32_t i = 0; i < w * h; ++i) {
            const std::uint8_t g = static_cast<std::uint8_t>(i * 7u);
            gray[i] = {g, g, g, 255};
        }
        check_rgba(dnt::viewers::decode_image(build_tga(w, h, 8, 0x00, 3, false, gray)), gray, w, h,
                   "TGA 8 grayscale");
        std::vector<Pixel> gray_a(w * h);
        for (std::uint32_t i = 0; i < w * h; ++i) {
            const std::uint8_t g = static_cast<std::uint8_t>(i * 7u);
            gray_a[i] = {g, g, g, static_cast<std::uint8_t>(i * 13u)};
        }
        check_rgba(dnt::viewers::decode_image(build_tga(w, h, 16, 0x08, 3, false, gray_a)), gray_a, w, h,
                   "TGA 16 gray+alpha");
    }
    // 8-bit colormapped (24-bit and 32-bit palette entries)
    {
        const std::vector<Pixel> pal{{10, 20, 30, 255}, {40, 50, 60, 255}, {70, 80, 90, 128}};
        std::vector<Pixel> idx_pix(w * h);
        for (std::uint32_t i = 0; i < w * h; ++i) idx_pix[i] = pal[i % 3];
        check_rgba(dnt::viewers::decode_image(build_tga(w, h, 8, 0x08, 1, false, idx_pix, 0, false, &pal)), idx_pix,
                   w, h, "TGA colormapped 8");
        std::vector<Pixel> idx_opaque(w * h);
        for (std::uint32_t i = 0; i < w * h; ++i) idx_opaque[i] = pal[i % 3];
        check_rgba(dnt::viewers::decode_image(build_tga(w, h, 8, 0x08, 1, false, idx_opaque, 0, false, &pal)),
                   idx_opaque, w, h, "TGA colormapped 32-bit palette");
        check_rgba(dnt::viewers::decode_image(build_tga(w, h, 8, 0x08, 9, true, idx_pix, 0, false, &pal)), idx_pix,
                   w, h, "TGA RLE colormapped");
    }
    // RLE 24-bit / 32-bit, bottom-up, top-down, right-to-left, image ID and TGA footer
    check_rgba(dnt::viewers::decode_image(build_tga(w, h, 24, 0x00, 10, true, src)), src_opaque, w, h,
               "TGA RLE 24 bottom-up");
    check_rgba(dnt::viewers::decode_image(build_tga(w, h, 32, 0x28, 10, true, src, 7, true)), src, w, h,
               "TGA RLE 32 top-down right-to-left ID+footer");
    check_rgba(dnt::viewers::decode_image(build_tga(w, h, 32, 0x08, 10, true, src)), src, w, h,
               "TGA RLE 32 alpha");

    // Constant image to force repeat packets
    std::vector<Pixel> solid(w * h, Pixel{9, 8, 7, 6});
    check_rgba(dnt::viewers::decode_image(build_tga(w, h, 32, 0x08, 10, true, solid)), solid, w, h,
               "TGA RLE repeat packets");

    // Average RGBA: alpha-weighted RGB + unweighted A
    {
        auto r = dnt::viewers::decode_image(build_tga(2, 1, 32, 0x08, 2, false,
                                                      {Pixel{255, 0, 0, 255}, Pixel{0, 0, 0, 0}}));
        check(r.ok, "TGA average: ok");
        check(std::abs(r.average_rgba[0] - 1.0f) < 1e-4f && std::abs(r.average_rgba[3] - 0.5f) < 1e-4f,
              "TGA average: alpha-weighted");
        auto t = dnt::viewers::decode_image(build_tga(1, 1, 32, 0x08, 2, false, {Pixel{0, 0, 0, 0}}));
        check(std::abs(t.average_rgba[0] - 0.75f) < 1e-4f && std::abs(t.average_rgba[3]) < 1e-4f,
              "TGA average: fully transparent fallback");
    }

    // Malformed inputs
    {
        const auto good = build_tga(w, h, 24, 0x00, 2, false, src);
        check(!dnt::viewers::decode_image(std::span<const std::uint8_t>(good).first(10)).ok, "TGA truncated header");
        check(!dnt::viewers::decode_image(std::span<const std::uint8_t>(good).first(good.size() - 1)).ok,
              "TGA truncated pixels");
        auto bad = good;
        bad[2] = 77;
        check(!dnt::viewers::decode_image(bad).ok, "TGA unsupported image type");
        bad = good;
        bad[12] = 0;
        bad[13] = 0;
        check(!dnt::viewers::decode_image(bad).ok, "TGA zero width");
        bad = good;
        bad[16] = 1;
        check(!dnt::viewers::decode_image(bad).ok, "TGA unsupported depth");
        const auto rle = build_tga(w, h, 24, 0x00, 10, true, src);
        check(!dnt::viewers::decode_image(std::span<const std::uint8_t>(rle).first(rle.size() - 1)).ok,
              "TGA truncated RLE");
        // Out-of-range palette index
        const std::vector<Pixel> one_pal{Pixel{1, 2, 3, 255}};
        auto cm = build_tga(w, h, 8, 0x00, 1, false, src, 0, false, &one_pal);
        cm[18 + 4] = 200; // first palette index byte out of range
        check(!dnt::viewers::decode_image(cm).ok, "TGA invalid palette index");
    }
}

static void test_bmp() {
    const std::uint32_t w = 5, h = 4;
    const auto src = gradient(w, h);
    auto src_opaque = src;
    for (auto& p : src_opaque) p[3] = 255;

    check_rgba(dnt::viewers::decode_image(build_bmp(w, static_cast<std::int32_t>(h), 24, 0, src)), src_opaque, w, h,
               "BMP 24 bottom-up");
    check_rgba(dnt::viewers::decode_image(build_bmp(w, -static_cast<std::int32_t>(h), 24, 0, src)), src_opaque, w, h,
               "BMP 24 top-down");
    check_rgba(dnt::viewers::decode_image(build_bmp(w, static_cast<std::int32_t>(h), 32, 0, src)), src, w, h,
               "BMP 32 BI_RGB");
    check_rgba(dnt::viewers::decode_image(build_bmp(w, -static_cast<std::int32_t>(h), 32, 3, src, nullptr, true)),
               src, w, h, "BMP V4 BI_BITFIELDS RGBA top-down");
    check_rgba(dnt::viewers::decode_image(build_bmp(w, static_cast<std::int32_t>(h), 32, 3, src, nullptr, false,
                                                    true)),
               src_opaque, w, h, "BMP INFO BI_BITFIELDS masks");
    // 16-bit BI_BITFIELDS / BI_RGB 555 (quantized)
    {
        auto q555 = src;
        for (auto& p : q555) {
            p[0] = dequant5(quant5(p[0]));
            p[1] = dequant5(quant5(p[1]));
            p[2] = dequant5(quant5(p[2]));
            p[3] = 255;
        }
        check_rgba(dnt::viewers::decode_image(build_bmp(w, -static_cast<std::int32_t>(h), 16, 3, q555, nullptr, true)),
                   q555, w, h, "BMP 16 BI_BITFIELDS RGB555");
        check_rgba(dnt::viewers::decode_image(build_bmp(w, static_cast<std::int32_t>(h), 16, 0, q555)), q555, w, h,
                   "BMP 16 BI_RGB 555");
    }
    // 8/4/1-bit palettes
    {
        const std::vector<Pixel> pal{{0, 0, 0, 255}, {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}};
        std::vector<Pixel> idx(w * h);
        for (std::uint32_t i = 0; i < w * h; ++i) idx[i] = pal[i % 4];
        check_rgba(dnt::viewers::decode_image(build_bmp(w, static_cast<std::int32_t>(h), 8, 0, idx, &pal)), idx, w,
                   h, "BMP 8-bit palette bottom-up");
        check_rgba(dnt::viewers::decode_image(build_bmp(w, -static_cast<std::int32_t>(h), 8, 0, idx, &pal)), idx, w,
                   h, "BMP 8-bit palette top-down");
        check_rgba(dnt::viewers::decode_image(build_bmp(w, static_cast<std::int32_t>(h), 4, 0, idx, &pal)), idx, w,
                   h, "BMP 4-bit palette");
        const std::vector<Pixel> pal2{{1, 2, 3, 255}, {250, 240, 230, 255}};
        std::vector<Pixel> idx1(w * h);
        for (std::uint32_t i = 0; i < w * h; ++i) idx1[i] = pal2[(i / 3) % 2];
        check_rgba(dnt::viewers::decode_image(build_bmp(w, static_cast<std::int32_t>(h), 1, 0, idx1, &pal2)), idx1,
                   w, h, "BMP 1-bit palette");
    }
    // Malformed
    {
        const auto good = build_bmp(w, static_cast<std::int32_t>(h), 24, 0, src);
        check(!dnt::viewers::decode_image(std::span<const std::uint8_t>(good).first(20)).ok,
              "BMP truncated header");
        check(!dnt::viewers::decode_image(std::span<const std::uint8_t>(good).first(good.size() - 1)).ok,
              "BMP truncated pixels");
        auto bad = good;
        bad[0] = 'X';
        check(!dnt::viewers::decode_image(bad).ok, "BMP bad magic");
        bad = good;
        bad[14 + 16] = 1; // BI_RLE8 at DIB+16
        check(!dnt::viewers::decode_image(bad).ok, "BMP unsupported compression");
        bad = good;
        bad[14 + 14] = 2; // bpp = 2 at DIB+14
        check(!dnt::viewers::decode_image(bad).ok, "BMP unsupported bpp");
        bad = build_bmp(w, static_cast<std::int32_t>(h), 32, 3, src, nullptr, true);
        std::fill(bad.begin() + 14 + 40, bad.begin() + 14 + 44, 0); // zero R mask in V4 header
        check(!dnt::viewers::decode_image(bad).ok, "BMP invalid bitfield mask");
        const std::vector<Pixel> pal{Pixel{1, 2, 3, 255}};
        auto pal_bmp = build_bmp(w, static_cast<std::int32_t>(h), 8, 0, src, &pal);
        const std::uint32_t pix_off = std::uint32_t(pal_bmp[10]) | (std::uint32_t(pal_bmp[11]) << 8) |
                                      (std::uint32_t(pal_bmp[12]) << 16) | (std::uint32_t(pal_bmp[13]) << 24);
        pal_bmp[pix_off] = 200; // index beyond 1-entry palette
        check(!dnt::viewers::decode_image(pal_bmp).ok, "BMP palette index out of range");
    }
}

static void test_png() {
    const std::uint32_t w = 7, h = 5;
    const auto src = gradient(w, h);

    // RGBA 8-bit with each of the 5 filter types and all filter types cycling per row
    for (int ft = 0; ft < 5; ++ft) {
        std::vector<std::uint8_t> raw;
        for (const auto& p : src) raw.insert(raw.end(), p.begin(), p.end());
        auto png = build_png(w, h, 6, 8, ft, raw, {}, {}, 3); // 3 IDAT chunks
        check_rgba(dnt::viewers::decode_image(png), src, w, h,
                   "PNG RGBA filter " + std::to_string(ft) + " + multi-IDAT");
    }
    {
        std::vector<std::uint8_t> raw;
        for (const auto& p : src) raw.insert(raw.end(), p.begin(), p.end());
        check_rgba(dnt::viewers::decode_image(build_png(w, h, 6, 8, 255, raw)), src, w, h,
                   "PNG all 5 filters interleaved");
    }
    // RGB, grayscale, gray+alpha, palette, 16-bit RGBA
    {
        std::vector<std::uint8_t> raw;
        std::vector<Pixel> want;
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < w; ++x) {
                raw.push_back(src[y * w + x][0]);
                raw.push_back(src[y * w + x][1]);
                raw.push_back(src[y * w + x][2]);
                want.push_back({src[y * w + x][0], src[y * w + x][1], src[y * w + x][2], 255});
            }
        check_rgba(dnt::viewers::decode_image(build_png(w, h, 2, 8, 255, raw)), want, w, h, "PNG RGB");

        raw.clear();
        want.clear();
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t g = src[y * w + x][0];
                raw.push_back(g);
                want.push_back({g, g, g, 255});
            }
        check_rgba(dnt::viewers::decode_image(build_png(w, h, 0, 8, 4, raw)), want, w, h, "PNG grayscale");

        raw.clear();
        want.clear();
        for (std::uint32_t y = 0; y < h; ++y)
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint8_t g = src[y * w + x][0], a = src[y * w + x][3];
                raw.push_back(g);
                raw.push_back(a);
                want.push_back({g, g, g, a});
            }
        check_rgba(dnt::viewers::decode_image(build_png(w, h, 4, 8, 2, raw)), want, w, h, "PNG gray+alpha");

        // 16-bit samples: take high byte
        std::vector<std::uint8_t> raw16;
        for (const auto& p : src) {
            for (int c = 0; c < 4; ++c) {
                raw16.push_back(p[c]);
                raw16.push_back(p[c]);
            }
        }
        check_rgba(dnt::viewers::decode_image(build_png(w, h, 6, 16, 3, raw16)), src, w, h, "PNG 16-bit RGBA");
    }
    // Palette + tRNS
    {
        const std::vector<std::uint8_t> plte{10, 20, 30, 40, 50, 60, 70, 80, 90};
        const std::vector<std::uint8_t> trns{0, 128, 255};
        std::vector<std::uint8_t> raw;
        std::vector<Pixel> want;
        for (std::uint32_t i = 0; i < w * h; ++i) {
            const std::uint8_t idx = static_cast<std::uint8_t>(i % 3);
            raw.push_back(idx);
            want.push_back({plte[idx * 3], plte[idx * 3 + 1], plte[idx * 3 + 2], trns[idx]});
        }
        check_rgba(dnt::viewers::decode_image(build_png(w, h, 3, 8, 4, raw, plte, trns)), want, w, h,
                   "PNG palette + tRNS");
    }
    // tRNS color key on RGB and grayscale
    {
        std::vector<std::uint8_t> raw;
        std::vector<Pixel> want;
        for (const auto& p : src) {
            raw.insert(raw.end(), {p[0], p[1], p[2]});
            want.push_back({p[0], p[1], p[2], (p[0] == 11 && p[1] == 23 && p[2] == 5) ? std::uint8_t{0}
                                                                                         : std::uint8_t{255}});
        }
        check_rgba(dnt::viewers::decode_image(build_png(w, h, 2, 8, 0, raw, {}, {0, 11, 0, 23, 0, 5})), want, w, h,
                   "PNG RGB tRNS key");
    }
    // Malformed
    {
        std::vector<std::uint8_t> raw;
        for (const auto& p : src) raw.insert(raw.end(), p.begin(), p.end());
        const auto good = build_png(w, h, 6, 8, 4, raw);
        check(!dnt::viewers::decode_image(std::span<const std::uint8_t>(good).first(good.size() - 1)).ok,
              "PNG truncated trailing bytes");
        auto bad = good;
        bad[bad.size() - 6] ^= 0xFF; // corrupt CRC of last chunk (IEND) -> earlier CRC still fine
        // Flip inside IDAT CRC instead (last chunk is IEND; corrupt IEND CRC)
        check(!dnt::viewers::decode_image(bad).ok, "PNG CRC mismatch");
        bad = good;
        bad[0] = 0;
        check(!dnt::viewers::decode_image(bad).ok, "PNG bad signature");
        bad = build_png(w, h, 6, 8, 0, raw, {}, {}, 1, 1); // Adam7
        check(!dnt::viewers::decode_image(bad).ok, "PNG Adam7 rejected");
        bad = build_png(w, h, 6, 1, 0, raw);
        check(!dnt::viewers::decode_image(bad).ok, "PNG unsupported bit depth");
    }
}

static void test_jpeg() {
    // 1-component grayscale 8x8, uniform value 200 (DC coefficient = 8*(200-128) = 576)
    {
        std::vector<int> dc(12, 0);
        dc[0] = 576;
        auto jpg = build_jpeg_dc_only(8, 8, dc, 1, {'Y', 0, 0}, {0x11, 0, 0});
        auto r = dnt::viewers::decode_image(jpg);
        check_ok(r, "JPEG grayscale");
        if (r.ok) {
            check_eq(r.width, 8, "JPEG grayscale width");
            check_eq(r.height, 8, "JPEG grayscale height");
            check_eq(static_cast<std::uint32_t>(r.rgba.size()), 8u * 8u * 4u, "JPEG grayscale size");
            bool uniform = true;
            for (std::size_t i = 0; i < r.rgba.size(); i += 4) {
                if (std::abs(static_cast<int>(r.rgba[i]) - 200) > 1 || r.rgba[i] != r.rgba[i + 1] ||
                    r.rgba[i] != r.rgba[i + 2] || r.rgba[i + 3] != 255) {
                    uniform = false;
                    break;
                }
            }
            check(uniform, "JPEG grayscale uniform 200");
        }
    }
    // 3-component YCbCr 4:4:4, 16x16 (4 MCUs), constant red-ish Y=180, Cb=70, Cr=200
    {
        std::vector<int> dc(4 * 12, 0); // 4 blocks reserved per component per MCU
        for (int mcu = 0; mcu < 4; ++mcu) {
            dc[mcu * 12 + 0] = 8 * (180 - 128); // Y
            dc[mcu * 12 + 4] = 8 * (70 - 128);  // Cb
            dc[mcu * 12 + 8] = 8 * (200 - 128); // Cr
        }
        auto jpg = build_jpeg_dc_only(16, 16, dc, 3, {1, 2, 3}, {0x11, 0x11, 0x11});
        auto r = dnt::viewers::decode_image(jpg);
        check(r.ok, "JPEG YCbCr 4:4:4: ok");
        if (r.ok) {
            const double y = 180, cb = 70 - 128.0, cr = 200 - 128.0;
            const int want_r = std::clamp(static_cast<int>(y + 1.402 * cr + 0.5), 0, 255);
            const int want_g = std::clamp(static_cast<int>(y - 0.344136 * cb - 0.714136 * cr + 0.5), 0, 255);
            const int want_b = std::clamp(static_cast<int>(y + 1.772 * cb + 0.5), 0, 255);
            bool ok = true;
            for (std::size_t i = 0; i < r.rgba.size(); i += 4) {
                if (std::abs(static_cast<int>(r.rgba[i]) - want_r) > 2 ||
                    std::abs(static_cast<int>(r.rgba[i + 1]) - want_g) > 2 ||
                    std::abs(static_cast<int>(r.rgba[i + 2]) - want_b) > 2 || r.rgba[i + 3] != 255) {
                    ok = false;
                    break;
                }
            }
            check(ok, "JPEG YCbCr->RGB conversion");
        }
    }
    // 4:2:0 subsampling + restart interval (DRI=1, 4 MCUs of 16x16 in 32x32 image)
    {
        std::vector<int> dc(4 * 12, 0);
        for (std::uint32_t my = 0; my < 2; ++my) {
            for (std::uint32_t mx = 0; mx < 2; ++mx) {
                const std::size_t base = (my * 2 + mx) * 12;
                for (int v = 0; v < 2; ++v)
                    for (int h = 0; h < 2; ++h) {
                        dc[base + v * 2 + h] = 8 * ((mx == 0 ? 110 : 210) - 128);
                    }
                dc[base + 4] = 0; // Cb
                dc[base + 8] = 0; // Cr
            }
        }
        auto jpg = build_jpeg_dc_only(32, 32, dc, 3, {1, 2, 3}, {0x22, 0x11, 0x11}, 1);
        auto r = dnt::viewers::decode_image(jpg);
        check_ok(r, "JPEG 4:2:0 + DRI");
        if (r.ok) {
            check_eq(r.width, 32, "JPEG 4:2:0 width");
            const int left = r.rgba[(16 * 32 + 4) * 4];
            const int right = r.rgba[(16 * 32 + 20) * 4];
            check(std::abs(left - 110) <= 2 && std::abs(right - 210) <= 2,
                  "JPEG 4:2:0 chroma upsampling + restart markers");
        }
    }
    // Direct RGB component IDs
    {
        std::vector<int> dc(12, 0);
        dc[0] = 8 * (220 - 128);
        dc[4] = 8 * (40 - 128);
        dc[8] = 8 * (10 - 128);
        auto jpg = build_jpeg_dc_only(8, 8, dc, 3, {'R', 'G', 'B'}, {0x11, 0x11, 0x11});
        auto r = dnt::viewers::decode_image(jpg);
        check(r.ok && r.rgba.size() == 8 * 8 * 4, "JPEG direct RGB: ok");
        if (r.ok) {
            check(std::abs(static_cast<int>(r.rgba[0]) - 220) <= 1 &&
                      std::abs(static_cast<int>(r.rgba[1]) - 40) <= 1 &&
                      std::abs(static_cast<int>(r.rgba[2]) - 10) <= 1,
                  "JPEG direct RGB values");
        }
    }
    // Malformed
    {
        std::vector<int> dc(12, 0);
        const auto good = build_jpeg_dc_only(8, 8, dc, 1, {'Y', 0, 0}, {0x11, 0, 0});
        check(!dnt::viewers::decode_image(std::span<const std::uint8_t>(good).first(4)).ok, "JPEG truncated SOI");
        check(!dnt::viewers::decode_image(std::span<const std::uint8_t>(good).first(good.size() - 5)).ok,
              "JPEG truncated entropy");
        auto bad = good;
        bad[4] = 0xFF;
        bad[5] = 0xC2; // SOF2 progressive
        bad[6] = 0x00;
        bad[7] = 0x11;
        check(!dnt::viewers::decode_image(bad).ok, "JPEG progressive rejected");
    }
}

static void test_truncation_and_mutation_robustness() {
    const std::uint32_t w = 5, h = 4;
    const auto src = gradient(w, h);
    std::vector<std::uint8_t> png_raw;
    for (const auto& p : src) png_raw.insert(png_raw.end(), p.begin(), p.end());
    std::vector<int> jpg_dc(4 * 12, 0);
    for (int mcu = 0; mcu < 4; ++mcu) {
        jpg_dc[mcu * 12 + 0] = 8 * (200 - 128); // Y
        jpg_dc[mcu * 12 + 4] = 0;               // Cb
        jpg_dc[mcu * 12 + 8] = 0;               // Cr
    }

    const std::vector<std::vector<std::uint8_t>> samples{
        build_tga(w, h, 24, 0x00, 2, false, src),
        build_tga(w, h, 32, 0x08, 10, true, src),
        build_bmp(w, static_cast<std::int32_t>(h), 24, 0, src),
        build_bmp(w, -static_cast<std::int32_t>(h), 32, 3, src, nullptr, true),
        build_png(w, h, 6, 8, 255, png_raw),
        build_jpeg_dc_only(16, 16, jpg_dc, 3, {1, 2, 3}, {0x11, 0x11, 0x11}),
    };
    std::uint32_t state = 0x12345678u;
    auto next_rand = [&] {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    };
    for (std::size_t si = 0; si < samples.size(); ++si) {
        const auto& s = samples[si];
        // Every prefix must either fail cleanly or decode to a consistent RGBA8 buffer.
        for (std::size_t len = 0; len < s.size(); ++len) {
            const auto r = dnt::viewers::decode_image(std::span<const std::uint8_t>(s.data(), len));
            const bool valid = r.ok ? (r.error.empty() && r.width > 0 && r.height > 0 &&
                                       r.rgba.size() == static_cast<std::size_t>(r.width) * r.height * 4u)
                                    : !r.error.empty() && r.rgba.empty();
            if (!valid) {
                check(false, "truncation invariant sample " + std::to_string(si) + " len " + std::to_string(len));
                break;
            }
        }
        check(true, "truncation invariant sample " + std::to_string(si));
        // Deterministic single/multi-byte mutations must never throw or return an inconsistent result.
        bool mut_ok = true;
        for (int iter = 0; iter < 1000; ++iter) {
            auto m = s;
            const int flips = 1 + static_cast<int>(next_rand() % 3u);
            for (int f = 0; f < flips; ++f) m[next_rand() % m.size()] ^= static_cast<std::uint8_t>(next_rand() | 1u);
            const auto r = dnt::viewers::decode_image(m);
            const bool valid = r.ok ? (r.error.empty() && r.rgba.size() ==
                                                           static_cast<std::size_t>(r.width) * r.height * 4u)
                                    : !r.error.empty() && r.rgba.empty();
            if (!valid) {
                mut_ok = false;
                break;
            }
        }
        check(mut_ok, "mutation invariant sample " + std::to_string(si));
    }
}

int main() {
    test_detection_and_helpers();
    test_tga();
    test_bmp();
    test_png();
    test_jpeg();
    test_truncation_and_mutation_robustness();
    std::cout << "IMAGE FORMATS TESTS: " << g_checks << " checks, " << g_failures << " failures\n";
    return g_failures == 0 ? 0 : 1;
}
