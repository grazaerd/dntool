#include "viewers/stage_ini.hpp"

#include "viewers/etworld.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {
namespace {

constexpr std::size_t kMaxElements = 16'000'000;
constexpr std::size_t kMaxSampleRecords = 8;
constexpr std::size_t kHexFallbackBytes = 2048;

struct Reader {
    std::span<const std::uint8_t> bytes;
    std::size_t pos = 0;
    std::string error;

    explicit Reader(std::span<const std::uint8_t> b) : bytes(b) {}

    std::size_t remaining() const { return bytes.size() - pos; }
    bool skip(std::size_t n) {
        if (n > remaining()) {
            error = "truncated (need " + std::to_string(n) + " bytes, have " +
                    std::to_string(remaining()) + ")";
            return false;
        }
        pos += n;
        return true;
    }
    bool raw(std::uint8_t* dst, std::size_t n) {
        if (!skip(n)) return false;
        std::memcpy(dst, bytes.data() + pos - n, n);
        return true;
    }
    bool u8(std::uint8_t& v) { return raw(&v, 1); }
    bool i16(std::int16_t& v) { return raw(reinterpret_cast<std::uint8_t*>(&v), 2); }
    bool u16(std::uint16_t& v) { return raw(reinterpret_cast<std::uint8_t*>(&v), 2); }
    bool i32(std::int32_t& v) { return raw(reinterpret_cast<std::uint8_t*>(&v), 4); }
    bool u32(std::uint32_t& v) { return raw(reinterpret_cast<std::uint8_t*>(&v), 4); }
    bool f32(float& v) { return raw(reinterpret_cast<std::uint8_t*>(&v), 4); }
    bool f32_array(float* dst, std::size_t n) {
        return raw(reinterpret_cast<std::uint8_t*>(dst), n * sizeof(float));
    }
};

std::string lower_ascii(std::string_view s) {
    std::string r(s);
    for (char& c : r) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return r;
}

std::string base_name(std::string_view s) {
    const std::size_t p = s.find_last_of("\\/");
    return p == std::string_view::npos ? std::string(s) : std::string(s.substr(p + 1));
}

std::string printable(std::span<const std::uint8_t> b) {
    std::string out;
    out.reserve(b.size());
    for (std::uint8_t c : b) {
        if (c >= 0x20 && c < 0x7f) out.push_back(static_cast<char>(c));
        else if (c == 0) break;
        else out.push_back('?');
    }
    return out;
}

std::string hex_dump(std::span<const std::uint8_t> bytes, std::size_t max_bytes = kHexFallbackBytes) {
    const std::size_t n = std::min(bytes.size(), max_bytes);
    std::string out;
    out.reserve(n * 4 + 128);
    char line[128];
    for (std::size_t off = 0; off < n; off += 16) {
        const std::size_t len = std::min<std::size_t>(16, n - off);
        std::snprintf(line, sizeof(line), "  %06zx: ", off);
        out += line;
        for (std::size_t j = 0; j < 16; ++j) {
            if (j < len) std::snprintf(line, sizeof(line), "%02x ", bytes[off + j]);
            else std::snprintf(line, sizeof(line), "   ");
            out += line;
        }
        out += " |";
        for (std::size_t j = 0; j < len; ++j) {
            const std::uint8_t c = bytes[off + j];
            out.push_back(c >= 0x20 && c < 0x7f ? static_cast<char>(c) : '.');
        }
        out += "|\n";
    }
    if (bytes.size() > n) {
        out += "  ... (" + std::to_string(bytes.size() - n) + " more bytes)\n";
    }
    return out;
}

std::string fmt_f(float v) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.5g", static_cast<double>(v));
    return buf;
}

std::string fmt_vec3(const float v[3]) {
    return "(" + fmt_f(v[0]) + ", " + fmt_f(v[1]) + ", " + fmt_f(v[2]) + ")";
}

// Dragon Nest ReadStdString convention: int32 byte length INCLUDING the trailing NUL,
// followed by that many bytes (not necessarily 4-byte aligned).
bool read_std_string(Reader& r, std::string& out, std::size_t max_len = 4096) {
    std::int32_t len = 0;
    if (!r.i32(len)) return false;
    if (len < 1 || static_cast<std::size_t>(len) > max_len ||
        static_cast<std::size_t>(len) > r.remaining()) {
        r.error = "invalid std::string length " + std::to_string(len);
        return false;
    }
    const std::uint8_t* p = r.bytes.data() + r.pos;
    const std::size_t n = static_cast<std::size_t>(len);
    if (p[n - 1] != 0) {
        r.error = "std::string missing NUL terminator";
        return false;
    }
    out = printable(std::span<const std::uint8_t>(p, n));
    r.pos += n;
    return true;
}

bool expect_eof(const Reader& r, StageIniResult& res) {
    if (r.remaining() != 0) {
        res.error = "unexpected trailing bytes: " + std::to_string(r.remaining());
        res.text += "WARNING: " + res.error + "\n";
        return false;
    }
    res.text += "Exact EOF: yes (size " + std::to_string(r.bytes.size()) + " bytes)\n";
    return true;
}

// --- default.ini -------------------------------------------------------------------------------
// server source: DnMainFrame.cpp preloads "0_0\\default.ini"; observed layout is a single
// ReadStdString sector label (int32 length incl. NUL + bytes), exact EOF (or empty tombstone).
StageIniResult parse_default_ini(std::span<const std::uint8_t> data) {
    StageIniResult res;
    res.kind = "default.ini";
    if (data.empty()) {
        res.ok = false;
        res.error = "empty default.ini (zero-length tombstone)";
        res.text = "default.ini — empty / tombstone (0 bytes)\n";
        return res;
    }
    Reader r(data);
    std::string label;
    res.text = "default.ini — sector default label\n";
    if (!read_std_string(r, label, 4096)) {
        res.error = "default.ini label: " + r.error;
        return res;
    }
    res.text += "Label: \"" + label + "\"\n";
    if (!expect_eof(r, res)) {
        res.error = "default.ini: " + res.error;
        return res;
    }
    res.ok = true;
    return res;
}

// --- grasstable.ini ----------------------------------------------------------------------------
// J:\dn-src\Common\EtWorldBase\EtWorldSector.cpp::CEtWorldSector::LoadTerrain:
//   float fGrassWidth[4], fGrassHeightMin[4], fGrassHeightMax[4], fGrassShakeMin, fGrassShakeMax;
//   ReadStdString(szGrassTexture); int32 nSize; char pGrass[nSize];
StageIniResult parse_grass_table(std::span<const std::uint8_t> data) {
    StageIniResult res;
    res.kind = "grasstable.ini";
    Reader r(data);
    float width[4]{}, hmin[4]{}, hmax[4]{}, shake_min = 0.0f, shake_max = 0.0f;
    if (!r.f32_array(width, 4) || !r.f32_array(hmin, 4) || !r.f32_array(hmax, 4) ||
        !r.f32(shake_min) || !r.f32(shake_max)) {
        res.error = "grasstable.ini header: " + r.error;
        return res;
    }
    std::string texture;
    if (!read_std_string(r, texture, 4096)) {
        res.error = "grasstable.ini texture: " + r.error;
        return res;
    }
    std::int32_t grass_size = 0;
    if (!r.i32(grass_size)) {
        res.error = "grasstable.ini grass byte count: " + r.error;
        return res;
    }
    if (grass_size < 0 || static_cast<std::size_t>(grass_size) > r.remaining()) {
        res.error = "grasstable.ini invalid grass byte count " + std::to_string(grass_size);
        return res;
    }
    const std::uint8_t* grass = r.bytes.data() + r.pos;
    r.skip(static_cast<std::size_t>(grass_size));

    res.text = "grasstable.ini — terrain grass parameters\n";
    res.text += "Grass width[4]     : " + fmt_vec3(width) + ", " + fmt_f(width[3]) + "\n";
    res.text += "Grass heightMin[4] : " + fmt_vec3(hmin) + ", " + fmt_f(hmin[3]) + "\n";
    res.text += "Grass heightMax[4] : " + fmt_vec3(hmax) + ", " + fmt_f(hmax[3]) + "\n";
    res.text += "Shake min/max      : " + fmt_f(shake_min) + ", " + fmt_f(shake_max) + "\n";
    res.text += "Texture            : \"" + texture + "\"\n";
    res.text += "Grass data bytes   : " + std::to_string(grass_size) + "\n";
    if (grass_size > 0) {
        std::array<std::uint32_t, 256> hist{};
        for (std::int32_t i = 0; i < grass_size; ++i) ++hist[grass[i]];
        std::size_t nonzero = 0;
        std::uint8_t min_v = 0, max_v = 0;
        for (int v = 1; v < 256; ++v) {
            if (hist[v]) {
                nonzero += static_cast<std::size_t>(hist[v]);
                min_v = static_cast<std::uint8_t>(v);
                break;
            }
        }
        for (int v = 255; v >= 1; --v) {
            if (hist[v]) { max_v = static_cast<std::uint8_t>(v); break; }
        }
        res.text += "Grass byte stats   : nonzero=" + std::to_string(nonzero) +
                    ", min=" + std::to_string(min_v) + ", max=" + std::to_string(max_v) + "\n";
        std::span<const std::uint8_t> preview(grass, std::min<std::size_t>(64, static_cast<std::size_t>(grass_size)));
        res.text += "Grass first bytes  :\n" + hex_dump(preview, preview.size());
    }
    if (!expect_eof(r, res)) {
        res.error = "grasstable.ini: " + res.error;
        return res;
    }
    res.ok = true;
    return res;
}

// --- colbuild.ini ------------------------------------------------------------------------------
// J:\dn-src\Common\EngineUtil\KdTree.h / KdTree.inl + EtCollisionPrimitive.h:
//   SKdTreeFileHeader (256-byte string + int32 version + 764 reserved = 1024 bytes)
//   int32 primitiveCount; each primitive: int32 CollisionType + payload:
//     CT_BOX 0: center(12) + 3 axes(36) + extent(12) = 60
//     CT_SPHERE 1: center(12) + radius(4) = 16
//     CT_CAPSULE 2: origin(12) + direction(12) + radius(4) = 28
//     CT_TRIANGLE 3: origin(12) + edge1(12) + edge2(12) = 36
//   int32 splitCount; SKdTreeSplit[splitCount] (8 bytes each)
//   int32 leafCount; int32[leafCount]
//   SAABox boundingBox (Min[3] + Max[3] floats = 24 bytes)
StageIniResult parse_col_build(std::span<const std::uint8_t> data) {
    StageIniResult res;
    res.kind = "colbuild.ini";
    Reader r(data);
    std::uint8_t hdr[1024]{};
    if (!r.raw(hdr, sizeof(hdr))) {
        res.error = "colbuild.ini header: " + r.error;
        return res;
    }
    const char* magic = reinterpret_cast<const char*>(hdr);
    const std::string_view magic_buf(magic, 256);
    const std::string_view magic_field = magic_buf.substr(0, magic_buf.find('\0'));
    if (magic_field.find("Eternity Engine Kd-Tree File") == std::string_view::npos) {
        res.error = "colbuild.ini: bad Kd-Tree magic";
        return res;
    }
    std::int32_t version = 0;
    std::memcpy(&version, hdr + 256, 4);
    if (version != 10) {
        res.error = "colbuild.ini: unsupported Kd-Tree version " + std::to_string(version) +
                    " (expected 10)";
        return res;
    }

    std::int32_t prim_count = 0;
    if (!r.i32(prim_count) || prim_count < 0 ||
        static_cast<std::size_t>(prim_count) > kMaxElements) {
        res.error = "colbuild.ini primitive count: " + (r.error.empty() ? "invalid count" : r.error);
        return res;
    }
    std::array<std::uint64_t, 4> type_counts{};
    struct Sample {
        std::int32_t type = 0;
        float a[3]{}, b[3]{}, c[3]{};
        float extra[3]{};
    };
    std::vector<Sample> samples;
    for (std::int32_t i = 0; i < prim_count; ++i) {
        std::int32_t type = 0;
        if (!r.i32(type)) {
            res.error = "colbuild.ini primitive " + std::to_string(i) + ": " + r.error;
            return res;
        }
        if (type < 0 || type > 3) {
            res.error = "colbuild.ini primitive " + std::to_string(i) +
                        ": unknown CollisionType " + std::to_string(type);
            return res;
        }
        const std::size_t payload = (type == 0) ? 60u : (type == 1) ? 16u :
                                    (type == 2) ? 28u : 36u;
        if (!r.skip(payload)) {
            res.error = "colbuild.ini primitive " + std::to_string(i) + ": " + r.error;
            return res;
        }
        ++type_counts[static_cast<std::size_t>(type)];
        if (samples.size() < kMaxSampleRecords) {
            Sample s;
            s.type = type;
            const std::uint8_t* p = r.bytes.data() + r.pos - payload;
            std::memcpy(s.a, p, 12);
            if (payload >= 28) std::memcpy(s.b, p + 12, 12);
            if (payload >= 36) std::memcpy(s.c, p + 24, 12);
            if (type == 0) std::memcpy(s.extra, p + 48, 12);
            else if (type == 1 || type == 2) std::memcpy(s.extra, p + payload - 4, 4);
            samples.push_back(s);
        }
    }

    std::int32_t split_count = 0;
    if (!r.i32(split_count) || split_count < 0 ||
        static_cast<std::size_t>(split_count) > kMaxElements ||
        static_cast<std::size_t>(split_count) > r.remaining() / 8u) {
        res.error = "colbuild.ini split count: " + (r.error.empty() ? "invalid count" : r.error);
        return res;
    }
    struct SplitSample { float split_point; std::uint32_t axis, child; };
    std::vector<SplitSample> split_samples;
    for (std::int32_t i = 0; i < split_count; ++i) {
        float sp = 0.0f;
        std::uint32_t ci = 0;
        if (!r.f32(sp) || !r.u32(ci)) {
            res.error = "colbuild.ini split " + std::to_string(i) + ": " + r.error;
            return res;
        }
        if (split_samples.size() < kMaxSampleRecords) {
            split_samples.push_back({sp, ci >> 30, ci & 0x3fffffffu});
        }
    }

    std::int32_t leaf_count = 0;
    if (!r.i32(leaf_count) || leaf_count < 0 ||
        static_cast<std::size_t>(leaf_count) > kMaxElements ||
        static_cast<std::size_t>(leaf_count) > r.remaining() / 4u) {
        res.error = "colbuild.ini leaf count: " + (r.error.empty() ? "invalid count" : r.error);
        return res;
    }
    std::vector<std::int32_t> leaf_samples;
    for (std::int32_t i = 0; i < leaf_count; ++i) {
        std::int32_t leaf = 0;
        if (!r.i32(leaf)) {
            res.error = "colbuild.ini leaf " + std::to_string(i) + ": " + r.error;
            return res;
        }
        if (leaf_samples.size() < kMaxSampleRecords) leaf_samples.push_back(leaf);
    }

    float bbox[6]{};
    if (!r.f32_array(bbox, 6)) {
        res.error = "colbuild.ini bounding box: " + r.error;
        return res;
    }

    res.text = "colbuild.ini — Eternity Engine collision Kd-Tree\n";
    res.text += "Magic      : \"" + std::string(magic_field) + "\"\n";
    res.text += "Version    : " + std::to_string(version) + "\n";
    res.text += "Primitives : " + std::to_string(prim_count) +
                " (BOX=" + std::to_string(type_counts[0]) +
                ", SPHERE=" + std::to_string(type_counts[1]) +
                ", CAPSULE=" + std::to_string(type_counts[2]) +
                ", TRIANGLE=" + std::to_string(type_counts[3]) + ")\n";
    res.text += "Splits     : " + std::to_string(split_count) +
                " (8 bytes each: float split/childCount + axis<<30 | childIndex)\n";
    res.text += "Leaves     : " + std::to_string(leaf_count) + "\n";
    res.text += "BoundingBox: min=" + fmt_vec3(bbox) + " max=" + fmt_vec3(bbox + 3) + "\n";
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const Sample& s = samples[i];
        const char* name = (s.type == 0) ? "BOX" : (s.type == 1) ? "SPHERE" :
                           (s.type == 2) ? "CAPSULE" : "TRIANGLE";
        res.text += "  prim[" + std::to_string(i) + "] " + name + " a=" + fmt_vec3(s.a);
        if (s.type == 0) res.text += " extent=" + fmt_vec3(s.extra);
        else if (s.type == 1) res.text += " radius=" + fmt_f(s.extra[0]);
        else if (s.type == 2) res.text += " dir=" + fmt_vec3(s.b) + " radius=" + fmt_f(s.extra[0]);
        else res.text += " edge1=" + fmt_vec3(s.b) + " edge2=" + fmt_vec3(s.c);
        res.text += "\n";
    }
    for (std::size_t i = 0; i < split_samples.size(); ++i) {
        const auto& s = split_samples[i];
        res.text += "  split[" + std::to_string(i) + "] point=" + fmt_f(s.split_point) +
                    " axis=" + std::to_string(s.axis) + " child=" + std::to_string(s.child) + "\n";
    }
    if (!leaf_samples.empty()) {
        res.text += "  first leaves:";
        for (std::int32_t v : leaf_samples) res.text += " " + std::to_string(v);
        res.text += "\n";
    }
    if (!expect_eof(r, res)) {
        res.error = "colbuild.ini: " + res.error;
        return res;
    }
    res.ok = true;
    return res;
}

// --- navigation.ini ----------------------------------------------------------------------------
// J:\dn-src\Common\EtWorldBase\navigationmesh.cpp::NavigationMesh::LoadFromStream and
// navigationcell.cpp::NavigationCell::LoadFromStream:
//   int32 0xEFEFEFEF + int32 version (10..12) + int32 cellCount (or legacy: int32 cellCount only)
//   per cell: 3x3 float vertices, int32 attribute, (v10) int32 type, (v11) 3 int32 wall attrs,
//             (v12) int32 navmesh type; then 3 int32 neighbor indices per cell;
//             optional int32 linkableNodeCount + 2*count int32 pairs.
StageIniResult parse_navigation(std::span<const std::uint8_t> data) {
    StageIniResult res;
    res.kind = "navigation.ini";
    res.text = "navigation.ini — EtWorld navigation mesh\n";
    Reader r(data);
    std::int32_t sig = 0;
    if (!r.i32(sig)) { res.error = "navigation.ini header: " + r.error; return res; }
    const bool signature = (sig == static_cast<std::int32_t>(0xEFEFEFEFu));
    std::int32_t version = 0, count = 0;
    if (signature) {
        if (!r.i32(version) || !r.i32(count)) {
            res.error = "navigation.ini header: " + r.error;
            return res;
        }
        if (version < 0 || version > 100) {
            res.error = "navigation.ini: invalid version " + std::to_string(version);
            return res;
        }
        // Cross-check against the existing EtWorld navmesh validator.
        EtNavMesh nav;
        std::string err;
        if (!parse_et_navmesh(data, nav, &err) || nav.cell_count != count) {
            res.error = "navigation.ini (parse_et_navmesh): " + err;
            return res;
        }
    } else {
        version = 0;
        count = sig; // legacy: cell count is the first int32, cells start at offset 4
    }
    if (count < 0 || static_cast<std::size_t>(count) > kMaxElements) {
        res.error = "navigation.ini: invalid cell count " + std::to_string(count);
        return res;
    }
    const std::size_t n = static_cast<std::size_t>(count);
    const std::size_t cell_size = 36u + 4u + (version >= 10 ? 4u : 0u) +
                                  (version >= 11 ? 12u : 0u) + (version >= 12 ? 4u : 0u);
    if (n != 0 && cell_size > r.remaining() / n) {
        res.error = "navigation.ini: truncated cell data";
        return res;
    }
    struct Sample {
        float verts[3][3]{};
        std::int32_t flag = 0, type = 0, wall[3]{}, navmesh_type = 0;
        std::int32_t neighbors[3]{-1, -1, -1};
    };
    std::vector<Sample> samples;
    std::size_t linked = 0;
    float mn[3] = {1e30f, 1e30f, 1e30f};
    float mx[3] = {-1e30f, -1e30f, -1e30f};
    for (std::size_t i = 0; i < n; ++i) {
        Sample s;
        for (int v = 0; v < 3; ++v) {
            if (!r.f32_array(s.verts[v], 3)) {
                res.error = "navigation.ini vertex: " + r.error;
                return res;
            }
            for (int k = 0; k < 3; ++k) {
                mn[k] = std::min(mn[k], s.verts[v][k]);
                mx[k] = std::max(mx[k], s.verts[v][k]);
            }
        }
        if (!r.i32(s.flag)) { res.error = "navigation.ini cell flag: " + r.error; return res; }
        if (version >= 10 && !r.i32(s.type)) {
            res.error = "navigation.ini v10 field: " + r.error;
            return res;
        }
        if (version >= 11 && (!r.i32(s.wall[0]) || !r.i32(s.wall[1]) || !r.i32(s.wall[2]))) {
            res.error = "navigation.ini v11 fields: " + r.error;
            return res;
        }
        if (version >= 12 && !r.i32(s.navmesh_type)) {
            res.error = "navigation.ini v12 field: " + r.error;
            return res;
        }
        if (samples.size() < kMaxSampleRecords) samples.push_back(s);
    }
    for (std::size_t i = 0; i < n; ++i) {
        std::int32_t nb[3]{};
        for (int k = 0; k < 3; ++k) {
            if (!r.i32(nb[k])) { res.error = "navigation.ini links: " + r.error; return res; }
            if (nb[k] >= 0) ++linked;
        }
        if (i < samples.size()) std::memcpy(samples[i].neighbors, nb, sizeof(nb));
    }
    std::int32_t link_count = 0;
    if (r.remaining() >= 4) {
        if (!r.i32(link_count) || link_count < 0 ||
            static_cast<std::size_t>(link_count) > kMaxElements ||
            static_cast<std::size_t>(link_count) * 8u > r.remaining()) {
            res.error = "navigation.ini link table: " + (r.error.empty() ? "invalid count" : r.error);
            return res;
        }
        r.pos += static_cast<std::size_t>(link_count) * 8u;
    }
    res.text += "Signature       : " + std::string(signature ? "0xEFEFEFEF" : "none (legacy)") + "\n";
    res.text += "Version         : " + std::to_string(version) + "\n";
    res.text += "Triangle cells  : " + std::to_string(count) + "\n";
    res.text += "Bounds          : min=" + fmt_vec3(mn) + " max=" + fmt_vec3(mx) + "\n";
    res.text += "Linked sides    : " + std::to_string(linked) + " / " + std::to_string(n * 3u) + "\n";
    res.text += "Linkable nodes  : " + std::to_string(link_count) + " pairs\n";
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const Sample& s = samples[i];
        res.text += "  cell[" + std::to_string(i) + "] flag=" + std::to_string(s.flag) +
                    " type=" + std::to_string(s.type) + " navType=" +
                    std::to_string(s.navmesh_type) + " wall=[" +
                    std::to_string(s.wall[0]) + "," + std::to_string(s.wall[1]) + "," +
                    std::to_string(s.wall[2]) + "] neighbors=[" +
                    std::to_string(s.neighbors[0]) + ", " + std::to_string(s.neighbors[1]) +
                    ", " + std::to_string(s.neighbors[2]) + "] verts=" +
                    fmt_vec3(s.verts[0]) + " / " + fmt_vec3(s.verts[1]) +
                    " / " + fmt_vec3(s.verts[2]) + "\n";
    }
    if (!expect_eof(r, res)) {
        res.error = "navigation.ini: " + res.error;
        return res;
    }
    res.ok = true;
    return res;
}

// --- copyinfo.ini ------------------------------------------------------------------------------
// IDA sub_140CE5070 (CEtWorldGrid::LoadCopyInfo): asserts
// L"sizeof(CopyInfo_Header) == Stream.Size()" (64 bytes) and reads a NUL-terminated
// source grid name from offset 0.
StageIniResult parse_copy_info(std::span<const std::uint8_t> data) {
    StageIniResult res;
    res.kind = "copyinfo.ini";
    if (data.size() != 64) {
        res.error = "copyinfo.ini: expected 64-byte CopyInfo_Header, got " +
                    std::to_string(data.size()) + " bytes";
        return res;
    }
    const std::size_t nul = static_cast<std::size_t>(
        std::memchr(data.data(), 0, data.size()) ?
        static_cast<const std::uint8_t*>(std::memchr(data.data(), 0, data.size())) - data.data() : -1);
    if (nul == static_cast<std::size_t>(-1)) {
        res.error = "copyinfo.ini: CopyInfo_Header name is not NUL-terminated";
        return res;
    }
    std::size_t nonzero_pad = 0;
    for (std::size_t i = nul + 1; i < data.size(); ++i) if (data[i]) ++nonzero_pad;
    res.text = "copyinfo.ini — CEtWorldGrid CopyInfo_Header (64 bytes)\n";
    res.text += "Source grid name: \"" + printable(data.subspan(0, nul)) + "\"\n";
    res.text += "Name field bytes: " + std::to_string(nul + 1) +
                ", non-zero padding bytes: " + std::to_string(nonzero_pad) + "\n";
    res.text += "Exact EOF: yes (size 64 bytes)\n";
    res.ok = true;
    return res;
}

// --- bakeventareainfo.ini ----------------------------------------------------------------------
// Editor-baked file; neither client exe nor dn-src contains a reader. All 13 client files are
// identical 16,055-byte blobs with a detected 16-byte leading header and 10 embedded
// length-prefixed names at ~1603-byte spacing plus a 25-byte tail. Do not guess the full layout;
// report header/size observations plus a bounded hex dump.
StageIniResult parse_bake_event_area_info(std::span<const std::uint8_t> data) {
    StageIniResult res;
    res.kind = "bakeventareainfo.ini";
    static constexpr std::array<std::uint8_t, 16> kObservedHeader = {
        0x42, 0, 0, 0, 0x04, 0, 0, 0, 0, 0, 0, 0, 0x08, 0, 0, 0
    };
    const bool header_match = data.size() >= 16 &&
        std::memcmp(data.data(), kObservedHeader.data(), kObservedHeader.size()) == 0;
    res.ok = true; // safe observation/hex fallback (never throws or reads out of bounds)
    res.text = "bakeventareainfo.ini — baked editor event-area info (opaque layout)\n";
    res.text += "Size            : " + std::to_string(data.size()) + " bytes";
    if (data.size() == 16055) res.text += " (exact client corpus size; 10 * 1603 + 25)";
    res.text += "\n";
    res.text += std::string("Detected header : ") +
                (header_match ? "observed 16-byte signature (66, 4, 0, 8)" : "none") + "\n";
    if (header_match) res.text += "Header hex      :\n" + hex_dump(data.subspan(0, 16), 16);

    // List embedded ReadStdString-style ASCII names with bounded offsets.
    res.text += "Embedded names  :\n";
    std::size_t names = 0;
    for (std::size_t off = 16; off + 4 <= data.size() && names < 32; ++off) {
        std::int32_t len = 0;
        std::memcpy(&len, data.data() + off, 4);
        if (len < 4 || len > 64 || static_cast<std::size_t>(len) > data.size() - (off + 4)) continue;
        const std::uint8_t* p = data.data() + off + 4;
        if (p[len - 1] != 0) continue;
        bool printable_name = true;
        for (std::int32_t k = 0; k < len - 1; ++k) {
            if (p[k] < 0x20 || p[k] >= 0x7f) { printable_name = false; break; }
        }
        if (!printable_name) continue;
        res.text += "  @" + std::to_string(off) + ": \"" +
                    std::string(reinterpret_cast<const char*>(p), static_cast<std::size_t>(len - 1)) +
                    "\" (len " + std::to_string(len) + ")\n";
        ++names;
        off += static_cast<std::size_t>(len) + 3;
    }
    if (!names) res.text += "  (none)\n";
    res.text += "Note: full binary layout is unknown (editor-only format); hex fallback:\n";
    res.text += hex_dump(data, 512);
    return res;
}

const char* known_kind(std::string_view lower_base) {
    static constexpr std::array<std::string_view, 20> kNames = {
        "default.ini", "soundinfo.ini", "sectorsize.ini", "heightattribute.ini",
        "propinfo.ini", "triggerdefine.ini", "eventareainfo.ini", "gridinfo.ini",
        "decalinfo.ini", "textable.ini", "trigger.ini", "grasstable.ini",
        "alphatable.ini", "height.ini", "navigation.ini", "colbuild.ini",
        "water.ini", "bakeventareainfo.ini", "copyinfo.ini", "ignorepropfolderinfo.ini"
    };
    for (std::string_view n : kNames) if (lower_base == n) return "stage_ini";
    return nullptr;
}

} // namespace

bool is_stage_ini_file(std::string_view fileName) {
    return known_kind(lower_ascii(base_name(fileName))) != nullptr;
}

StageIniResult parse_stage_ini(std::string_view fileName, std::span<const std::uint8_t> data) {
    const std::string lb = lower_ascii(base_name(fileName));
    if (lb == "default.ini") return parse_default_ini(data);
    if (lb == "grasstable.ini") return parse_grass_table(data);
    if (lb == "colbuild.ini") return parse_col_build(data);
    if (lb == "navigation.ini") return parse_navigation(data);
    if (lb == "copyinfo.ini") return parse_copy_info(data);
    if (lb == "bakeventareainfo.ini") return parse_bake_event_area_info(data);

    StageIniResult res;
    res.kind = lb;
    res.ok = false;
    res.error = "unrecognized or EtWorld-handled stage .ini format: " + lb;
    res.text = res.error + "\nSize: " + std::to_string(data.size()) + " bytes\n";
    res.text += hex_dump(data, 512);
    return res;
}

} // namespace dnt::viewers
