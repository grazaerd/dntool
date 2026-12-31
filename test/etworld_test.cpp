// Tests for the EtWorld map/grid parser (src/viewers/etworld.{hpp,cpp}) and CPU scene builder
// (src/viewers/etworld_scene.{hpp,cpp}).
//
// Build (from J:\dntool):
//   clang++ -std=c++20 -O2 -I src -I lib/zlib-turbo -I build-release/lib/zlib-turbo test/etworld_test.cpp \
//     src/viewers/etworld.cpp src/viewers/etworld_scene.cpp src/viewers/prop_table.cpp \
//     src/dnt/dnt_table.cpp src/viewers/act.cpp src/viewers/act_library.cpp \
//     src/viewers/ani.cpp src/viewers/msh.cpp src/viewers/skn.cpp \
//     src/viewers/material.cpp src/viewers/skeleton.cpp \
//     src/pak/pak_io.cpp src/pak/aes256.cpp src/pak/ewaf256.cpp src/pak/zlib_codec.cpp \
//     build-release/lib/zlib-turbo/libzs.a -o test/etworld_test.exe
//
// Usage: etworld_test.exe [--no-pak] [--pak-dir <dir>]
//   Scans all client mapdata grids (L:\DragonNest\Resource*.pak, override with DN_PAK_DIR
//   or --pak-dir), parses all 1,069 GridInfo.ini files, loads representative full grids
//   (1-1a, 100_1a, 32_3a WATE v1, nested 2-2a\27_gwang2, gm_map tile 200), verifies terrain/
//   prop/event/water/decal/sound values, and builds terrain/prop preview scenes.

#include "viewers/etworld.hpp"
#include "viewers/etworld_scene.hpp"

#include "pak/pak_core.hpp"
#include "dnt/dnt_table.hpp"
#include "viewers/msh.hpp"
#include "viewers/prop_table.hpp"
#include "viewers/skn.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace dnt::viewers;

namespace {

int gChecks = 0;
int gFailures = 0;
void checkImpl(bool ok, const char* expr, int line) {
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::printf("[FAIL] line %d: %s\n", line, expr);
    }
}
#define check(expr) checkImpl((expr), #expr, __LINE__)

std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

std::string normalizeKey(std::string s) {
    s = lowerAscii(std::move(s));
    std::size_t a = 0;
    while (a < s.size() && (s[a] == '\\' || s[a] == '/')) ++a;
    s.erase(0, a);
    for (char& c : s) {
        if (c == '/') c = '\\';
    }
    return s;
}

std::string baseName(std::string_view p) {
    const std::size_t s = p.rfind('\\');
    return std::string(s == std::string_view::npos ? p : p.substr(s + 1));
}

struct Corpus {
    bool ok = false;
    std::vector<pak::PakFile> paks;
    std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> refs; // lower path -> (pak, entry)
    std::unordered_map<std::string, std::vector<std::string>> by_base;        // lower basename -> paths
    std::size_t gridinfo_count = 0;

    bool load(const fs::path& dir) {
        std::vector<fs::path> paths;
        std::error_code ec;
        for (const auto& de : fs::directory_iterator(dir, ec)) {
            if (!de.is_regular_file(ec)) continue;
            if (lowerAscii(pak::pathToUtf8(de.path().extension())) == ".pak") paths.push_back(de.path());
        }
        std::sort(paths.begin(), paths.end());
        if (paths.empty()) return false;
        paks = pak::loadPaks(paths);
        for (std::size_t pi = 0; pi < paks.size(); ++pi) {
            const auto& es = paks[pi].entries();
            for (std::size_t ei = 0; ei < es.size(); ++ei) {
                const std::string key = normalizeKey(es[ei].fullPath);
                if (key.rfind("mapdata\\", 0) != 0) continue;
                refs[key] = {pi, ei};
            }
        }
        for (const auto& kv : refs) by_base[baseName(kv.first)].push_back(kv.first);
        for (auto& kv : by_base) std::sort(kv.second.begin(), kv.second.end());
        for (const auto& kv : refs) {
            if (kv.first.size() > 13 && kv.first.rfind("\\gridinfo.ini") == kv.first.size() - 13) {
                ++gridinfo_count;
            }
        }
        ok = true;
        return true;
    }

    bool exists(const std::string& path) const { return refs.find(normalizeKey(path)) != refs.end(); }

    std::vector<std::uint8_t> read(const std::string& path) const {
        auto it = refs.find(normalizeKey(path));
        if (it == refs.end()) return {};
        const std::size_t pi = it->second.first, ei = it->second.second;
        if (pi >= paks.size()) return {};
        try {
            const pak::Entry& e = paks[pi].entry(ei);
            if (e.isTombstone()) return {};
            return paks[pi].readSubfile(e);
        } catch (...) {
            return {};
        }
    }

    std::string resolve(const std::string& name, const std::string& prefer_dir) const {
        std::string clean = name;
        while (!clean.empty() && (clean.back() == ' ' || clean.back() == '\t' || clean.back() == '\r' ||
                                  clean.back() == '\n')) {
            clean.pop_back();
        }
        if (clean.empty()) return {};
        const std::string nkey = normalizeKey(clean);
        if (!prefer_dir.empty()) {
            const std::string exact = normalizeKey(prefer_dir + "\\" + clean);
            if (refs.find(exact) != refs.end()) return exact;
        }
        auto it = by_base.find(baseName(nkey));
        if (it == by_base.end()) return {};
        const std::string pref = prefer_dir.empty() ? std::string() : normalizeKey(prefer_dir) + "\\";
        for (const std::string& p : it->second) {
            if (!pref.empty() && p.rfind(pref, 0) == 0) return p;
        }
        return it->second.front();
    }
};

std::vector<std::uint8_t> makeBytes(std::initializer_list<int> vals) {
    std::vector<std::uint8_t> out;
    out.reserve(vals.size());
    for (int v : vals) out.push_back(static_cast<std::uint8_t>(v & 0xFF));
    return out;
}

void appendU32(std::vector<std::uint8_t>& b, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFF));
}
void appendI32(std::vector<std::uint8_t>& b, std::int32_t v) { appendU32(b, static_cast<std::uint32_t>(v)); }
void appendF32(std::vector<std::uint8_t>& b, float v) {
    std::uint32_t u = 0;
    std::memcpy(&u, &v, 4);
    appendU32(b, u);
}
void appendStr(std::vector<std::uint8_t>& b, const std::string& s) {
    appendI32(b, static_cast<std::int32_t>(s.size() + 1));
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}

void testSynthetic() {
    // World info: malformed magic/version/size.
    {
        std::vector<std::uint8_t> info(36, 0);
        const char* magic = "Eternity World Infomation File";
        std::memcpy(info.data(), magic, std::strlen(magic));
        info[32] = 100;
        EtWorldInfo wi;
        std::string err;
        check(parse_etworld_info(info, wi, &err));
        check(wi.version == 100 && wi.magic == magic);
        info[32] = 101;
        check(!parse_etworld_info(info, wi, &err));
        info[32] = 100;
        info[0] = 'X';
        check(!parse_etworld_info(info, wi, &err));
        check(!parse_etworld_info(std::span<const std::uint8_t>(info.data(), 20), wi, &err));
    }
    // GridInfo 84 bytes and 89_bossa's 88-byte variant.
    {
        std::vector<std::uint8_t> gi;
        gi.resize(64, 0);
        std::memcpy(gi.data(), "Root", 4);
        appendU32(gi, 1); appendU32(gi, 1); appendU32(gi, 100); appendU32(gi, 100); appendU32(gi, 50);
        EtGridInfo g;
        std::string err;
        check(parse_etgrid_info(gi, g, &err));
        check(g.parent_name == "Root" && g.grid_x == 1 && g.grid_width == 100 && g.tile_size == 50);
        int wv = 0, hv = 0;
        check(etworld_tile_counts(g, wv, hv, &err));
        check(wv == 201 && hv == 201);
        appendU32(gi, 0);
        check(parse_etgrid_info(gi, g, &err));
        g.tile_size = 0;
        check(!etworld_tile_counts(g, wv, hv, &err));
    }
    // Path helpers incl. nested grid.
    {
        std::string wf, gn;
        check(etworld_split_grid_info_path("mapdata\\grid\\2-2a\\27_gwang2\\gridinfo.ini", wf, gn));
        check(wf == "mapdata" && gn == "2-2a\\27_gwang2");
        check(!etworld_split_grid_info_path("mapdata\\grid\\foo\\other.ini", wf, gn));
        check(etworld_grid_info_path("mapdata", "1-1a") == "mapdata\\Grid\\1-1a\\GridInfo.ini");
        check(etworld_sector_path("mapdata", "1-1a", 2, 3) == "mapdata\\Grid\\1-1a\\2_3");
    }
    // Height: with and without collision array; truncated count.
    {
        std::vector<std::uint8_t> h;
        appendF32(h, 0.5f);
        appendI32(h, 4);
        for (int i = 0; i < 4; ++i) { h.push_back(static_cast<std::uint8_t>(i)); h.push_back(0); }
        EtTerrainHeights th;
        std::string err;
        check(parse_et_height(h, 4, th, &err));
        check(th.height_multiply == 0.5f && th.heights.size() == 4 && !th.has_collisions);
        check(th.heights[3] == 3);
        for (int i = 0; i < 4; ++i) { h.push_back(static_cast<std::uint8_t>(10 + i)); h.push_back(0); }
        th = EtTerrainHeights{};
        check(parse_et_height(h, 4, th, &err));
        check(th.has_collisions && th.collisions.size() == 4 && th.collisions[0] == 10);
        check(!parse_et_height(h, 5, th, &err));
        h.resize(10);
        check(!parse_et_height(h, 4, th, &err));
    }
    // Alpha table weights B,G,R,A bytes -> packed DWORD A,R,G,B.
    {
        std::vector<std::uint8_t> a;
        appendI32(a, 2);
        a.insert(a.end(), {0x01, 0x02, 0x03, 0x04}); // B=1 G=2 R=3 A=4 -> 0x04030201
        a.insert(a.end(), {0, 0, 0, 0xFF});
        std::vector<std::uint32_t> out;
        std::string err;
        check(parse_et_alpha_table(a, 2, out, &err));
        check(out.size() == 2 && out[0] == 0x04030201u && out[1] == 0xFF000000u);
        check(!parse_et_alpha_table(a, 3, out, &err));
        a.pop_back();
        check(!parse_et_alpha_table(a, 2, out, &err));
    }
    // TexTable: one block with 2 layers and optional rotation section.
    {
        std::vector<std::uint8_t> t;
        appendI32(t, 1);        // blockCount
        appendI32(t, 1);        // type cliff
        appendI32(t, 2);        // layers
        appendStr(t, "A\\a.dds");
        appendStr(t, "B\\b.dds");
        appendI32(t, 2);
        appendF32(t, 500.0f); appendF32(t, 1000.0f);
        EtTexTable tt;
        std::string err;
        check(parse_et_tex_table(t, 1, 1, tt, &err));
        check(tt.block_count == 1 && tt.blocks[0].layers.size() == 2 && tt.blocks[0].rotations.empty());
        check(tt.blocks[0].layers[1] == "B\\b.dds" && tt.blocks[0].distances[1] == 1000.0f);
        appendI32(t, 2); appendF32(t, 30.0f); appendF32(t, 60.0f);
        tt = EtTexTable{};
        check(parse_et_tex_table(t, 1, 1, tt, &err));
        check(tt.blocks[0].rotations.size() == 2 && tt.blocks[0].rotations[1] == 60.0f);
        check(!parse_et_tex_table(t, 2, 1, tt, &err));
        t.push_back(0);
        check(!parse_et_tex_table(t, 1, 1, tt, &err));
    }
    // Water: old enabled plane and WATE v1 with two extra maps.
    {
        std::vector<std::uint8_t> w;
        w.push_back(1); // enable
        appendI32(w, 2); appendI32(w, 2);
        appendF32(w, 200.0f); appendF32(w, 5.0f); appendF32(w, 5.0f); appendF32(w, -15.0f);
        w.insert(w.end(), 4, 128); // alpha 2x2
        appendI32(w, 0); appendI32(w, 0); appendF32(w, 0.0f); appendI32(w, 0); appendI32(w, 255); appendF32(w, 1.0f);
        appendStr(w, "water.fx");
        appendI32(w, 0); // custom params
        appendI32(w, 0); // rivers
        EtWater water;
        std::string err;
        check(parse_et_water(w, water, &err));
        check(water.present && water.enabled && !water.new_format && water.alpha_width == 2 && water.alpha_height == 2);
        check(water.water_level == -15.0f && water.shader_name == "water.fx" && water.alpha.size() == 4);
        std::vector<std::uint8_t> w1;
        w1.insert(w1.end(), {'W', 'A', 'T', 'E'});
        appendI32(w1, 1);
        w1.insert(w1.end(), w.begin(), w.end());
        // Insert the two extra 2x2 maps after the alpha map (offset 25 + 4).
        w1.insert(w1.begin() + 4 + 4 + 25 + 4, 8, 64);
        water = EtWater{};
        check(parse_et_water(w1, water, &err));
        check(water.new_format && water.enabled && water.alpha.size() == 4);
        check(water.extra_maps.size() == 8);
        check(!parse_et_water(makeBytes({1, 2, 3}), water, &err));
    }
    // WATE v1 with a full river record (points, alpha map, revision alpha, shader, custom params).
    {
        std::vector<std::uint8_t> w;
        w.insert(w.end(), {'W', 'A', 'T', 'E'});
        appendI32(w, 1);
        w.push_back(1); // enable
        appendI32(w, 2); appendI32(w, 2);
        appendF32(w, 200.0f); appendF32(w, 5.0f); appendF32(w, 5.0f); appendF32(w, -15.0f);
        w.insert(w.end(), 4, 200); // main alpha 2x2
        w.insert(w.end(), 8, 128); // WATE v1 flow maps (2 * 2 * 2)
        appendI32(w, 10); appendI32(w, 5); appendF32(w, 3.0f);
        appendI32(w, 0); appendI32(w, 200); appendF32(w, 1.1f);
        appendStr(w, "water.fx");
        appendI32(w, 0); // custom params
        appendI32(w, 1); // river count
        appendStr(w, "River - #000");
        appendI32(w, 1); // interpolation
        appendF32(w, 1500.0f);
        appendI32(w, 2); appendI32(w, 2); // river alpha 2x2
        appendF32(w, 25.0f); appendF32(w, 25.0f);
        appendI32(w, 2); // points
        appendF32(w, 10.0f); appendF32(w, -5.0f); appendF32(w, 20.0f);
        appendF32(w, 30.0f); appendF32(w, -6.0f); appendF32(w, 40.0f);
        w.insert(w.end(), 4, 100); // river alpha bytes
        appendI32(w, 10); appendI32(w, 5); appendF32(w, 3.0f);
        appendI32(w, 0); appendI32(w, 200); appendF32(w, 0.75f);
        appendStr(w, "water.fx");
        appendI32(w, 0); // river custom params
        EtWater water;
        std::string err;
        check(parse_et_water(w, water, &err));
        check(water.revision_alpha == 1.1f && water.river_count == 1 && water.rivers.size() == 1);
        if (water.rivers.size() == 1) {
            const EtWaterRiver& rv = water.rivers[0];
            check(rv.name == "River - #000" && rv.interpolation == 1 && rv.width == 1500.0f);
            check(rv.alpha_width == 2 && rv.alpha_height == 2 && rv.alpha.size() == 4 && rv.alpha[0] == 100);
            check(rv.points.size() == 2 && rv.points[0][0] == 10.0f && rv.points[0][1] == -5.0f &&
                  rv.points[1][2] == 40.0f);
            check(rv.revision_alpha == 0.75f && rv.shader_name == "water.fx");
        }
        check(!parse_et_water(std::span<const std::uint8_t>(w.data(), w.size() - 1), water, &err));
    }
    // Navigation.ini v11 (0xEFEFEFEF + version + count) and legacy (count only).
    {
        std::vector<std::uint8_t> nb;
        appendI32(nb, static_cast<std::int32_t>(0xEFEFEFEFu));
        appendI32(nb, 11);
        appendI32(nb, 2);
        std::array<std::array<float, 3>, 3> v0{{{1, 2, 3}, {4, 5, 6}, {7, 8, 9}}};
        auto header_bytes = [](const std::array<std::array<float, 3>, 3>& v, std::int32_t flag) {
            std::vector<std::uint8_t> b;
            for (int k = 0; k < 3; ++k) {
                appendF32(b, v[k][0]); appendF32(b, v[k][1]); appendF32(b, v[k][2]);
            }
            appendI32(b, flag);
            appendI32(b, 0); // v10
            appendI32(b, 0); appendI32(b, 8); appendI32(b, 2); // v11
            return b;
        };
        auto c0h = header_bytes(v0, 0), c1h = header_bytes(v0, 1);
        nb.insert(nb.end(), c0h.begin(), c0h.end());
        nb.insert(nb.end(), c1h.begin(), c1h.end());
        appendI32(nb, 13); appendI32(nb, -1); appendI32(nb, -1);
        appendI32(nb, -1); appendI32(nb, 0);  appendI32(nb, -1);
        EtNavMesh nm;
        std::string err;
        check(parse_et_navmesh(nb, nm, &err));
        check(nm.present && nm.version == 11 && nm.cell_count == 2 && nm.cells.size() == 2);
        if (nm.cells.size() == 2) {
            check(nm.cells[0].vertex[1][2] == 6.0f && nm.cells[0].neighbors[0] == 13 && nm.cells[0].neighbors[1] == -1);
            check(nm.cells[1].flag == 1 && nm.cells[1].neighbors[1] == 0);
        }
        check(!parse_et_navmesh(std::span<const std::uint8_t>(nb.data(), nb.size() - 1), nm, &err));
        std::vector<std::uint8_t> legacy;
        appendI32(legacy, 1); // count only (version 0)
        for (int k = 0; k < 3; ++k) { appendF32(legacy, float(k)); appendF32(legacy, 0); appendF32(legacy, 0); }
        appendI32(legacy, 2); // flag
        appendI32(legacy, -1); appendI32(legacy, -1); appendI32(legacy, -1); // neighbors
        check(parse_et_navmesh(legacy, nm, &err));
        check(nm.version == 0 && nm.cell_count == 1 && nm.cells.size() == 1 && nm.cells[0].flag == 2);
        // Empty v12 navigation.ini (12 bytes) must not divide by zero.
        std::vector<std::uint8_t> empty_v12;
        appendI32(empty_v12, static_cast<std::int32_t>(0xEFEFEFEFu));
        appendI32(empty_v12, 12);
        appendI32(empty_v12, 0);
        check(parse_et_navmesh(empty_v12, nm, &err));
        check(nm.version == 12 && nm.cells.empty());
    }
    // PropInfo PROP v3: one record with tables.
    {
        std::vector<std::uint8_t> p;
        p.insert(p.end(), {'P', 'R', 'O', 'P'});
        appendI32(p, 3);      // version
        appendI32(p, 77);     // unique counter
        appendI32(p, 1);      // prop count
        appendI32(p, 644 + 1024 + 16); // record size (struct + custom block + 4 empty table counts)
        const std::size_t payload = p.size();
        p.resize(payload + 644, 0);
        std::memcpy(p.data() + payload, "Test_Prop.skn", 13);
        auto putF = [&](std::size_t off, float v) { std::memcpy(p.data() + payload + off, &v, 4); };
        auto putI = [&](std::size_t off, std::int32_t v) { std::memcpy(p.data() + payload + off, &v, 4); };
        putF(64, 1.0f); putF(68, 2.0f); putF(72, 3.0f);
        putF(76, 10.0f); putF(80, 20.0f); putF(84, 30.0f);
        putF(88, 2.0f); putF(92, 3.0f); putF(96, 4.0f);
        p[payload + 100] = 1; p[payload + 101] = 1;
        putI(104, 9);
        p[payload + 108] = 1;
        putI(112, 4);
        p.resize(p.size() + 1024, 0);
        appendI32(p, 0); appendI32(p, 0); appendI32(p, 0); appendI32(p, 0);
        EtPropInfo pi;
        std::string err;
        check(parse_et_prop_info(p, pi, &err));
        check(pi.version == 3 && pi.unique_counter == 77 && pi.props.size() == 1);
        if (!pi.props.empty()) {
            const EtProp& pr = pi.props[0];
            check(pr.name == "Test_Prop.skn" && pr.position[0] == 1.0f && pr.rotation[1] == 20.0f &&
                  pr.scale[2] == 4.0f && pr.unique_id == 9 && pr.nav_type == 4 && pr.cast_shadow && pr.ignore_build_nav);
        }
        check(!parse_et_prop_info(std::span<const std::uint8_t>(p.data(), p.size() - 1), pi, &err));
    }
    // EventAreaInfo old and EVENT v1.
    {
        std::vector<std::uint8_t> e;
        appendI32(e, 5); // counter
        appendI32(e, 1); // controls
        appendI32(e, 1); // control id
        appendI32(e, 1); // areas
        appendStr(e, "Gate 1");
        appendF32(e, -10.0f); appendF32(e, 0.0f); appendF32(e, -20.0f);
        appendF32(e, 10.0f); appendF32(e, 0.0f); appendF32(e, 20.0f);
        appendF32(e, 45.0f); appendI32(e, 123);
        e.resize(e.size() + 508 + 1024, 0);
        appendI32(e, 0); appendI32(e, 0); appendI32(e, 0); appendI32(e, 0);
        EtEventInfo ev;
        std::string err;
        check(parse_et_event_info(e, ev, &err));
        check(!ev.new_format && ev.counter == 5 && ev.areas.size() == 1);
        if (!ev.areas.empty()) {
            check(ev.areas[0].control_id == 1 && ev.areas[0].name == "Gate 1" && ev.areas[0].min[2] == -20.0f &&
                  ev.areas[0].rotate == 45.0f && ev.areas[0].unique_id == 123);
        }
        std::vector<std::uint8_t> e1;
        e1.insert(e1.end(), {'E', 'V', 'E', 'N', 'T'});
        appendI32(e1, 1);
        e1.insert(e1.end(), e.begin(), e.end());
        // Insert extra0/extra1 after area unique id: header 5+4+8=17? Old area starts after header; locate by rebuild easier:
        std::vector<std::uint8_t> e2;
        e2.insert(e2.end(), {'E', 'V', 'E', 'N', 'T'});
        appendI32(e2, 1);
        appendI32(e2, 5); appendI32(e2, 1); appendI32(e2, 1); appendI32(e2, 1);
        appendStr(e2, "Gate 1");
        appendF32(e2, -10.0f); appendF32(e2, 0.0f); appendF32(e2, -20.0f);
        appendF32(e2, 10.0f); appendF32(e2, 0.0f); appendF32(e2, 20.0f);
        appendF32(e2, 45.0f); appendI32(e2, 123);
        appendI32(e2, 0); appendI32(e2, 360);
        e2.resize(e2.size() + 508 + 1024, 0);
        appendI32(e2, 0); appendI32(e2, 0); appendI32(e2, 0); appendI32(e2, 0);
        ev = EtEventInfo{};
        check(parse_et_event_info(e2, ev, &err));
        check(ev.new_format && ev.version == 1 && ev.areas.size() == 1 && ev.areas[0].name == "Gate 1");
    }
    // DecalInfo and SoundInfo.
    {
        std::vector<std::uint8_t> d;
        appendI32(d, 1);
        d.resize(4 + 228, 0);
        float pos[2] = {-4505.5f, 4504.5f}, radius = 2500.0f, rot = 0.0f, alpha = 0.5f;
        std::memcpy(d.data() + 4 + 0, pos, 8);
        std::memcpy(d.data() + 4 + 8, &radius, 4);
        std::memcpy(d.data() + 4 + 12, &rot, 4);
        std::memcpy(d.data() + 4 + 32, &alpha, 4);
        std::memcpy(d.data() + 4 + 36, "DefaultLayerTexture.dds", 24);
        std::vector<EtDecal> dec;
        std::string err;
        check(parse_et_decal_info(d, dec, &err));
        check(dec.size() == 1 && dec[0].texture == "DefaultLayerTexture.dds" && dec[0].radius == 2500.0f);
        check(!parse_et_decal_info(std::span<const std::uint8_t>(d.data(), 100), dec, &err));
        std::vector<std::uint8_t> s;
        appendStr(s, "bgm.ogg");
        appendF32(s, 0.75f);
        appendI32(s, 1);
        appendStr(s, "SoundObject - 000");
        appendStr(s, "Waterfall.ogg");
        appendF32(s, 1.0f); appendF32(s, 2.0f); appendF32(s, 3.0f);
        appendF32(s, 500.0f); appendF32(s, 0.5f); appendF32(s, 0.8f);
        s.push_back(1);
        EtSoundInfo si;
        check(parse_et_sound_info(s, si, &err));
        check(si.bgm == "bgm.ogg" && si.volume == 0.75f && si.envs.size() == 1 && si.envs[0].file == "Waterfall.ogg" &&
              si.envs[0].stream && si.envs[0].range == 500.0f);
    }
}

struct GridExpect {
    std::string name;
    std::uint32_t width = 0;
    std::uint32_t tile = 50;
    int wv = 0;
    int blocks = 0;
    int prop_version = -1;
    std::size_t props = 0;
    bool expect_water = false;
    bool water_new = false;
};

void testGrid(const Corpus& c, const GridExpect& ex) {
    EtWorld world;
    std::string err;
    const EtWorldProvider provider = [&](const std::string& p) { return c.read(p); };
    const bool ok = load_etworld_grid("mapdata", ex.name, provider, world, &err);
    check(ok);
    if (!ok) {
        std::printf("  grid %s: %s\n", ex.name.c_str(), err.c_str());
        return;
    }
    check(world.grid.grid_x == 1 && world.grid.grid_y == 1);
    if (ex.width != 0) check(world.grid.grid_width == ex.width && world.grid.grid_height == ex.width);
    if (ex.tile != 0) check(world.grid.tile_size == ex.tile);
    check(world.sectors.size() == 1);
    if (world.sectors.empty()) return;
    const EtSector& sec = world.sectors[0];
    if (ex.wv != 0) check(sec.terrain.width_vertices == ex.wv && sec.terrain.height_vertices == ex.wv);
    check(sec.terrain.has_heights && !sec.terrain.heights.empty());
    if (ex.blocks != 0) check(sec.terrain.blocks_x * sec.terrain.blocks_y == ex.blocks);
    if (ex.blocks != 0 && sec.terrain.has_tex) check(sec.terrain.tex.block_count == ex.blocks);
    if (ex.prop_version >= 0) {
        check(sec.has_prop_info && sec.prop_info.version == ex.prop_version);
        check(sec.prop_info.props.size() == ex.props);
    }
    if (ex.expect_water) {
        check(sec.water.present);
        check(sec.water.new_format == ex.water_new);
    }
    if (!world.warnings.empty()) {
        std::printf("  grid %s warnings (%zu):\n", ex.name.c_str(), world.warnings.size());
        for (const std::string& w : world.warnings) std::printf("    %s\n", w.c_str());
    }
    check(world.warnings.empty());
}

std::uint32_t u32le(const std::vector<std::uint8_t>& b, std::size_t off) {
    return static_cast<std::uint32_t>(b[off]) | (static_cast<std::uint32_t>(b[off + 1]) << 8) |
           (static_cast<std::uint32_t>(b[off + 2]) << 16) | (static_cast<std::uint32_t>(b[off + 3]) << 24);
}

const SknParameter* find_param(const SknEntry& e, const char* name) {
    const std::string want = lowerAscii(name);
    for (const SknParameter& p : e.parameters) {
        if (lowerAscii(p.name) == want) return &p;
    }
    return nullptr;
}

void testWaterAndOverlays(const Corpus& c) {
    const EtWorldProvider provider = [&](const std::string& p) { return c.read(p); };
    const EtWorldReadFn read_fn = [&](const std::string& p) { return c.read(p); };
    const EtWorldResolveFn resolve_fn = [&](const std::string& n, const std::string& prefer) {
        return c.resolve(n, prefer);
    };
    // Full corpus: all Water.ini and Navigation.ini files parse strictly.
    std::size_t water_ok = 0, water_bad = 0, water_rivers = 0, nav_ok = 0, nav_bad = 0, nav_cells = 0;
    for (const auto& kv : c.refs) {
        const std::string& k = kv.first;
        const std::string ws = "\\water.ini", ns = "\\navigation.ini";
        if (k.size() > ws.size() && k.compare(k.size() - ws.size(), ws.size(), ws) == 0) {
            EtWater w;
            std::string err;
            if (parse_et_water(c.read(k), w, &err)) {
                ++water_ok;
                water_rivers += w.rivers.size();
            } else {
                ++water_bad;
            }
        } else if (k.size() > ns.size() && k.compare(k.size() - ns.size(), ns.size(), ns) == 0) {
            const std::vector<std::uint8_t> bytes = c.read(k);
            if (bytes.empty()) continue; // zero-length tombstone
            EtNavMesh nm;
            std::string err;
            if (parse_et_navmesh(bytes, nm, &err)) {
                ++nav_ok;
                nav_cells += nm.cells.size();
            } else {
                ++nav_bad;
            }
        }
    }
    std::printf("Water.ini parsed: %zu ok, %zu bad, %zu rivers | Navigation.ini: %zu ok, %zu bad, %zu cells\n",
                water_ok, water_bad, water_rivers, nav_ok, nav_bad, nav_cells);
    check(water_ok == 959 && water_bad == 0 && water_rivers == 74);
    check(nav_ok == 1059 && nav_bad == 0 && nav_cells == 663840);

    // WATE v1 rivers (138_1a: 2 rivers, 4 + 2 points) and legacy river (105_1a).
    {
        EtWorld w;
        std::string err;
        check(load_etworld_grid("mapdata", "138_1a", provider, w, &err));
        if (!w.sectors.empty()) {
            const EtWater& wt = w.sectors[0].water;
            check(wt.new_format && wt.river_count == 2 && wt.rivers.size() == 2);
            check(wt.extra_maps.size() == static_cast<std::size_t>(wt.alpha_width) * wt.alpha_height * 2u);
            if (wt.rivers.size() == 2) {
                check(wt.rivers[0].points.size() == 4 && wt.rivers[0].width == 3000.0f);
                check(wt.rivers[1].points.size() == 2 && wt.rivers[1].revision_alpha == 0.700f);
                check(!wt.rivers[0].name.empty() && wt.rivers[0].alpha.size() == 256u * 256u);
            }
            EtWorldSceneOptions o;
            o.terrain = false; o.props = false; o.water = true;
            EtWorldScene sc;
            check(build_etworld_scene(w, o, read_fn, resolve_fn, sc, &err));
            check(sc.stats.water_planes == 0); // water disabled, rivers still built
            check(sc.stats.river_count == 2 && sc.stats.river_quads == 4);
            check(sc.stats.water_alpha_textures == 2 && sc.msh.meshes.size() == 2 && sc.skn.entries.size() == 2);
            check(sc.textures.count("__world_river_alpha_0_0_0.dds") == 1);
            check(sc.textures.count("__world_river_alpha_0_0_1.dds") == 1);
            // Check river vertex transform includes prop vOffset and point Y.
            const auto [off_x, off_z] = std::make_pair(
                w.sectors[0].center_x - (w.sectors[0].terrain.width_vertices * w.sectors[0].tile_size) * 0.5f,
                w.sectors[0].center_z - (w.sectors[0].terrain.height_vertices * w.sectors[0].tile_size) * 0.5f);
            if (!sc.msh.meshes.empty()) {
                const Mesh& m = sc.msh.meshes[0];
                const float* p0 = m.data.vertexData.data();
                const float* p1 = p0 + 3;
                const float mx = (p0[0] + p1[0]) * 0.5f;
                const float mz = (p0[2] + p1[2]) * 0.5f;
                check(std::fabs(mx - (wt.rivers[0].points[0][0] + off_x)) < 0.1f);
                check(std::fabs(mz - (wt.rivers[0].points[0][2] + off_z)) < 0.1f);
                check(std::fabs(p0[1] - wt.rivers[0].points[0][1]) < 0.01f);
                check(std::fabs(p1[0] - p0[0]) > 100.0f || std::fabs(p1[2] - p0[2]) > 100.0f);
            }
        }
        EtWorld w105;
        check(load_etworld_grid("mapdata", "105_1a", provider, w105, &err));
        if (!w105.sectors.empty()) {
            check(!w105.sectors[0].water.new_format && w105.sectors[0].water.extra_maps.empty());
            check(w105.sectors[0].water.rivers.size() == 1 && w105.sectors[0].water.rivers[0].points.size() == 2);
            EtWorldSceneOptions o;
            o.terrain = false; o.props = false; o.water = true;
            EtWorldScene sc;
            check(build_etworld_scene(w105, o, read_fn, resolve_fn, sc, &err));
            check(sc.stats.water_planes == 0 && sc.stats.river_count == 1 && sc.stats.river_quads == 1);
        }
    }
    // Water alpha DDS generation on 100_1a (enabled plane, 512x512 alpha map).
    {
        EtWorld w;
        std::string err;
        check(load_etworld_grid("mapdata", "100_1a", provider, w, &err));
        EtWorldSceneOptions o;
        o.terrain = false; o.props = false; o.water = true;
        EtWorldScene sc;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, sc, &err));
        check(sc.stats.water_planes == 1 && sc.stats.river_count == 0);
        check(sc.stats.water_alpha_textures == 1 && sc.msh.meshes.size() == 1 && sc.skn.entries.size() == 1);
        const std::string key = "__world_water_alpha_0_0.dds";
        const auto it = sc.textures.find(key);
        check(it != sc.textures.end());
        if (it != sc.textures.end()) {
            const std::vector<std::uint8_t>& dds = it->second;
            check(dds.size() == 128u + 512u * 512u * 4u);
            check(u32le(dds, 0) == 0x20534444u && u32le(dds, 4) == 124u);
            check(u32le(dds, 8) == 0x100Fu); // CAPS|HEIGHT|WIDTH|PITCH|PIXELFORMAT
            check(u32le(dds, 12) == 512u && u32le(dds, 16) == 512u && u32le(dds, 20) == 512u * 4u);
            check(u32le(dds, 76) == 32u && u32le(dds, 80) == 0x41u); // PF size, RGB|ALPHAPIXELS
            check(u32le(dds, 88) == 32u);
            check(u32le(dds, 92) == 0x00FF0000u && u32le(dds, 96) == 0x0000FF00u &&
                  u32le(dds, 100) == 0x000000FFu && u32le(dds, 104) == 0xFF000000u);
            check(u32le(dds, 108) == 0x1000u); // DDSCAPS_TEXTURE
            const EtWater& wt = w.sectors[0].water;
            const float rev = wt.revision_alpha;
            bool alpha_ok = true, rgb_ok = true;
            for (std::size_t i = 0; i < 4096; ++i) {
                const std::size_t off = 128u + i * 4u;
                const float want = std::clamp(static_cast<float>(wt.alpha[i]) * rev, 0.0f, 255.0f);
                if (std::fabs(static_cast<float>(dds[off + 3]) - want) > 2.0f) alpha_ok = false;
                // Stored as BGRA words: byte0=B, byte1=G, byte2=R, byte3=A.
                if (dds[off + 2] != 56 || dds[off + 1] != 122 || dds[off + 0] != 199) rgb_ok = false;
            }
            check(alpha_ok && rgb_ok);
        }
        check(!sc.skn.entries.empty());
        if (!sc.skn.entries.empty()) {
            const SknEntry& e = sc.skn.entries[0];
            check(e.fxFileName == "Flat.fx" && e.unknownB[0] == 1);
            const SknParameter* tex = find_param(e, "g_DiffuseTex");
            const SknParameter* amb = find_param(e, "g_MaterialAmbient");
            check(tex && tex->type == SknParamType::String && tex->stringVal == key);
            check(amb && amb->type == SknParamType::Vec4 && std::fabs(amb->vec4[3] - 0.75f) < 1e-4f);
        }
        // Empty alpha map falls back to a valid 1x1 opaque RGBA8 DDS.
        EtWorld wEmpty = w;
        wEmpty.sectors[0].water.alpha.clear();
        wEmpty.sectors[0].water.alpha_width = wEmpty.sectors[0].water.alpha_height = 0;
        EtWorldScene scEmpty;
        check(build_etworld_scene(wEmpty, o, read_fn, resolve_fn, scEmpty, &err));
        const auto itE = scEmpty.textures.find(key);
        check(itE != scEmpty.textures.end() && itE->second.size() == 132u);
        if (itE != scEmpty.textures.end()) {
            check(u32le(itE->second, 12) == 1u && u32le(itE->second, 16) == 1u && itE->second[131] == 255);
        }
    }
    // Event area overlays (103_1a EVENT v1) + cap + default off.
    {
        EtWorld w;
        std::string err;
        check(load_etworld_grid("mapdata", "103_1a", provider, w, &err));
        check(!w.sectors.empty() && w.sectors[0].has_event_info);
        const std::size_t area_count = w.sectors[0].event_info.areas.size();
        EtWorldSceneOptions off;
        off.terrain = false; off.props = false; off.water = false;
        EtWorldScene scOff;
        check(build_etworld_scene(w, off, read_fn, resolve_fn, scOff, &err));
        check(scOff.stats.event_area_overlays == 0 && scOff.msh.meshes.empty());
        EtWorldSceneOptions on = off;
        on.show_event_areas = true;
        EtWorldScene scOn;
        check(build_etworld_scene(w, on, read_fn, resolve_fn, scOn, &err));
        check(scOn.stats.event_area_overlays == static_cast<int>(area_count));
        check(scOn.msh.meshes.size() == scOn.skn.entries.size() && !scOn.msh.meshes.empty());
        bool all_blend = true;
        for (const SknEntry& e : scOn.skn.entries) {
            if (e.fxFileName != "Flat.fx" || e.unknownB[0] == 0) all_blend = false;
        }
        check(all_blend);
        check(scOn.stats.has_bounds);
        // Cap respected on a larger sector.
        EtWorld wBig;
        check(load_etworld_grid("mapdata", "frozen_nightmare", provider, wBig, &err));
        on.max_event_areas = 10;
        EtWorldScene scCap;
        check(build_etworld_scene(wBig, on, read_fn, resolve_fn, scCap, &err));
        check(scCap.stats.event_area_overlays == 10);
        check(!scCap.stats.warnings.empty());
    }
    // Trigger hitboxes: EventAreaInfo boxes whose unique_id is referenced by Trigger.ini param_type 6.
    {
        EtWorld w;
        std::string err;
        check(load_etworld_grid("mapdata", "11-1a", provider, w, &err));
        check(!w.sectors.empty() && w.sectors[0].has_trigger_info && !w.sectors[0].triggers.empty());
        std::size_t refs = 0;
        for (const auto& tg : w.sectors[0].triggers) refs += tg.event_area_refs.size();
        check(refs == 70); // verified against shipped 11-1a/0_0 Trigger.ini
        EtWorldSceneOptions o;
        o.terrain = false; o.props = false; o.water = false;
        EtWorldScene scOff;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, scOff, &err));
        check(scOff.stats.trigger_boxes == 0 && scOff.msh.meshes.empty());
        o.show_triggers = true;
        EtWorldScene scOn;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, scOn, &err));
        check(scOn.stats.trigger_refs_matched == static_cast<int>(refs));
        check(scOn.stats.trigger_areas_referenced > 0);
        check(scOn.stats.trigger_boxes > 0 && scOn.stats.trigger_boxes <= 28);
        check(scOn.msh.meshes.size() == scOn.skn.entries.size() && !scOn.msh.meshes.empty());
        check(scOn.stats.has_bounds);
        bool blend = true;
        for (const SknEntry& e : scOn.skn.entries) if (e.fxFileName != "Flat.fx") blend = false;
        check(blend);
        o.max_trigger_boxes = 3;
        EtWorldScene scCap;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, scCap, &err));
        check(scCap.stats.trigger_boxes == 3 && !scCap.stats.warnings.empty());
    }
    // Decal overlays (107_1a: 1 decal with DefaultLayerTexture.dds).
    {
        EtWorld w;
        std::string err;
        check(load_etworld_grid("mapdata", "107_1a", provider, w, &err));
        check(!w.sectors.empty() && w.sectors[0].has_decal_info && w.sectors[0].decals.size() == 1);
        EtWorldSceneOptions o;
        o.terrain = false; o.props = false; o.water = false;
        EtWorldScene scOff;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, scOff, &err));
        check(scOff.stats.decal_overlays == 0);
        o.show_decals = true;
        EtWorldScene scOn;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, scOn, &err));
        check(scOn.stats.decal_overlays == 1 && scOn.msh.meshes.size() == 1 && scOn.skn.entries.size() == 1);
        check(scOn.skn.entries[0].unknownB[0] == 1);
        check(std::fabs(scOn.skn.entries[0].unknownA - 0.5f) < 1e-4f);
        check(scOn.stats.has_bounds);
    }
    // Navigation overlay on 1-1a (71 cells, v11).
    {
        EtWorld w;
        std::string err;
        check(load_etworld_grid("mapdata", "1-1a", provider, w, &err));
        check(!w.sectors.empty() && w.sectors[0].has_navmesh);
        check(w.sectors[0].navmesh.version == 11 && w.sectors[0].navmesh.cell_count == 71 &&
              w.sectors[0].navmesh.cells.size() == 71);
        EtWorldSceneOptions o;
        o.terrain = false; o.props = false; o.water = false;
        EtWorldScene scOff;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, scOff, &err));
        check(scOff.stats.navmesh_cells == 0 && scOff.stats.navmesh_triangles == 0);
        o.show_navmesh = true;
        EtWorldScene scOn;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, scOn, &err));
        check(scOn.stats.navmesh_cells == 71 && scOn.stats.navmesh_triangles == 71);
        check(scOn.msh.meshes.size() == 1 && scOn.skn.entries.size() == 1);
        check(scOn.msh.meshes[0].data.vertexData.size() == 71u * 9u);
        check(scOn.msh.meshes[0].data.faceIndex.size() == 71u * 3u);
        check(scOn.skn.entries[0].unknownB[0] == 1);
        // World XZ = vertex.xz + sector center (0 for 1-1a).
        const EtNavCell& c0 = w.sectors[0].navmesh.cells[0];
        const float* v0 = scOn.msh.meshes[0].data.vertexData.data();
        check(std::fabs(v0[0] - (c0.vertex[0][0] + w.sectors[0].center_x)) < 1e-4f &&
              std::fabs(v0[1] - c0.vertex[0][1]) < 1e-4f &&
              std::fabs(v0[2] - (c0.vertex[0][2] + w.sectors[0].center_z)) < 1e-4f);
        // All overlays enabled together: 1:1 mesh/material pairing.
        o.show_event_areas = true;
        o.show_decals = true;
        EtWorldScene scAll;
        check(build_etworld_scene(w, o, read_fn, resolve_fn, scAll, &err));
        check(scAll.msh.meshes.size() == scAll.skn.entries.size());
        check(scAll.stats.event_area_overlays > 0 && scAll.stats.navmesh_cells == 71);
    }
}

void testAnimatedProps(const Corpus& c) {
    std::vector<std::uint8_t> pt_bytes;
    for (const auto& pak : c.paks) {
        for (const auto& e : pak.entries()) {
            if (e.isTombstone()) continue;
            if (lowerAscii(e.fullPath) == "resource\\ext\\proptable.dnt") {
                pt_bytes = pak.readSubfile(e);
                break;
            }
        }
        if (!pt_bytes.empty()) break;
    }
    check(!pt_bytes.empty());
    auto pt = dnt::viewers::PropTable::parse(pt_bytes);
    check(pt.ok && pt.table.size() == 7483);
    if (!pt.ok) return;

    const EtWorldProvider provider = [&](const std::string& p) { return c.read(p); };
    const EtWorldReadFn read_fn = [&](const std::string& p) { return c.read(p); };
    const EtWorldResolveFn resolve_fn = [&](const std::string& n, const std::string& prefer) {
        return c.resolve(n, prefer);
    };
    EtWorld w;
    std::string err;
    check(load_etworld_grid("mapdata", "1-1a", provider, w, &err));
    EtWorldSceneOptions off;
    off.terrain = false; off.water = false; off.props = true;
    EtWorldScene scOff;
    check(build_etworld_scene(w, off, read_fn, resolve_fn, scOff, &err));
    check(scOff.dynamic_slots.empty() && scOff.stats.props_animated == 0);

    EtWorldSceneOptions on = off;
    on.animate_props = true;
    on.prop_table = &pt.table;
    EtWorldScene scOn;
    check(build_etworld_scene(w, on, read_fn, resolve_fn, scOn, &err));
    std::printf("  animated props (1-1a): total=%d loaded=%d animated=%d/%d skins=%d slots=%zu verts=%d\n",
                scOn.stats.props_total, scOn.stats.props_loaded, scOn.stats.props_animated_loaded,
                scOn.stats.props_animated, scOn.stats.animated_prop_skins, scOn.dynamic_slots.size(),
                scOn.stats.animated_prop_vertices);
    check(scOn.stats.props_animated > 0 && scOn.stats.props_animated_loaded > 0);
    check(scOn.stats.animated_prop_skins > 0);
    check(scOn.dynamic_slots.size() == static_cast<std::size_t>(scOn.stats.animated_prop_skins));
    check(scOn.stats.animated_prop_vertices > 0);
    check(scOn.msh.meshes.size() == scOn.skn.entries.size());
    check(!update_etworld_animated(scOff, 20.0f)); // no runtime
    check(update_etworld_animated(scOn, 0.0f));
    std::vector<std::vector<float>> snap0;
    for (const auto& s : scOn.dynamic_slots) {
        std::vector<float> flat;
        for (const auto& v : s.vertices) flat.insert(flat.end(), {v.pos[0], v.pos[1], v.pos[2]});
        snap0.push_back(std::move(flat));
        for (const auto& v : s.vertices) {
            check(std::isfinite(v.pos[0]) && std::isfinite(v.pos[1]) && std::isfinite(v.pos[2]));
        }
    }
    check(update_etworld_animated(scOn, 20.0f));
    std::size_t changed_v = 0;
    for (std::size_t si = 0; si < scOn.dynamic_slots.size(); ++si) {
        const auto& s = scOn.dynamic_slots[si];
        const auto& a = snap0[si];
        for (std::size_t vi = 0; vi < s.vertices.size() && vi * 3 + 2 < a.size(); ++vi) {
            if (std::fabs(s.vertices[vi].pos[0] - a[vi * 3]) > 1e-4f ||
                std::fabs(s.vertices[vi].pos[1] - a[vi * 3 + 1]) > 1e-4f ||
                std::fabs(s.vertices[vi].pos[2] - a[vi * 3 + 2]) > 1e-4f) ++changed_v;
        }
    }
    check(changed_v > 0);
    std::vector<std::vector<float>> snap20;
    for (const auto& s : scOn.dynamic_slots) {
        std::vector<float> flat;
        for (const auto& v : s.vertices) flat.insert(flat.end(), {v.pos[0], v.pos[1], v.pos[2]});
        snap20.push_back(std::move(flat));
    }
    check(update_etworld_animated(scOn, 20.0f)); // deterministic seek
    std::size_t diffs = 0;
    for (std::size_t si = 0; si < scOn.dynamic_slots.size(); ++si) {
        const auto& s = scOn.dynamic_slots[si];
        for (std::size_t vi = 0; vi < s.vertices.size() && vi * 3 + 2 < snap20[si].size(); ++vi) {
            if (std::fabs(s.vertices[vi].pos[0] - snap20[si][vi * 3]) > 1e-4f ||
                std::fabs(s.vertices[vi].pos[1] - snap20[si][vi * 3 + 1]) > 1e-4f ||
                std::fabs(s.vertices[vi].pos[2] - snap20[si][vi * 3 + 2]) > 1e-4f) ++diffs;
        }
    }
    check(diffs == 0);
}

void testCorpus(const fs::path& pak_dir) {
    Corpus c;
    if (!c.load(pak_dir)) {
        std::printf("no client PAKs in %s - corpus tests skipped\n", pak_dir.string().c_str());
        return;
    }
    std::printf("corpus: %zu PAKs, %zu mapdata effective paths, %zu gridinfo.ini\n", c.paks.size(), c.refs.size(),
                c.gridinfo_count);
    check(c.gridinfo_count == 1069);

    // World header.
    {
        std::vector<std::uint8_t> info = c.read("mapdata\\infomation");
        EtWorldInfo wi;
        std::string err;
        check(parse_etworld_info(info, wi, &err));
        check(wi.magic == "Eternity World Infomation File" && wi.version == 100);
    }
    // All GridInfo.ini files parse.
    std::size_t grid_ok = 0, grid_bad = 0;
    for (const auto& kv : c.refs) {
        if (kv.first.size() <= 13 || kv.first.rfind("\\gridinfo.ini") != kv.first.size() - 13) continue;
        const std::vector<std::uint8_t> b = c.read(kv.first);
        EtGridInfo gi;
        std::string err;
        if (parse_etgrid_info(b, gi, &err)) ++grid_ok;
        else {
            ++grid_bad;
            if (grid_bad <= 5) std::printf("GridInfo fail %s: %s\n", kv.first.c_str(), err.c_str());
        }
    }
    std::printf("GridInfo parsed: %zu ok, %zu bad\n", grid_ok, grid_bad);
    check(grid_ok == 1069 && grid_bad == 0);

    // Representative full grids.
    testGrid(c, {"1-1a", 100, 50, 201, 16, 3, 107, true, false});
    testGrid(c, {"100_1a", 200, 50, 401, 64, 0, 191, true, false});
    testGrid(c, {"32_3a", 0, 0, 0, 0, -1, 0, true, true});
    testGrid(c, {"2-2a\\27_gwang2", 200, 50, 401, 64, -1, 0, false, false});
    testGrid(c, {"gm_map", 150, 200, 76, 4, -1, 0, false, false});
    testGrid(c, {"sainthaven", 400, 50, 801, 256, -1, 1478, true, false});
    // Missing Height.ini is tolerated (monolith_gate_event and rhadames_worldzone_titlerenewal).
    {
        EtWorld w;
        std::string err;
        const EtWorldProvider provider = [&](const std::string& p) { return c.read(p); };
        check(load_etworld_grid("mapdata", "monolith_gate_event", provider, w, &err));
        check(w.missing_terrain_sectors == 1 && !w.sectors.empty() && !w.sectors[0].terrain.has_heights);
        EtWorld w2;
        check(load_etworld_grid("mapdata", "103_1a", provider, w2, &err));
        if (!w2.sectors.empty()) {
            check(w2.sectors[0].has_event_info && w2.sectors[0].event_info.new_format);
            check(w2.sectors[0].event_info.version == 1 && w2.sectors[0].event_info.areas.size() >= 73);
        }
    }

    // Full parse check on 1-1a details.
    {
        EtWorld w;
        std::string err;
        const EtWorldProvider provider = [&](const std::string& p) { return c.read(p); };
        check(load_etworld_grid("mapdata", "1-1a", provider, w, &err));
        if (!w.sectors.empty()) {
            const EtSector& sec = w.sectors[0];
            check(sec.terrain.has_alpha && sec.terrain.alpha.size() == 40401);
            check(sec.terrain.has_tex && sec.terrain.tex.block_count == 16);
            check(sec.terrain.has_attribute && sec.terrain.attribute.block_size == 50);
            check(sec.terrain.has_sector_size && sec.terrain.sector_size.radius == 10000.0f);
            check(sec.terrain.has_collisions == false);
            check(sec.has_event_info && !sec.event_info.new_format && !sec.event_info.areas.empty());
            check(sec.has_sound_info && sec.has_decal_info && sec.decals.empty());
            check(sec.has_trigger_define && !sec.trigger_defines.empty());
            check(sec.has_trigger_info && !sec.triggers.empty());
            check(!sec.triggers[0].name.empty() && !sec.triggers[0].category.empty());
            // Trigger.ini param_type=6 (EventArea) links to EventAreaInfo unique_id hitboxes.
            std::set<std::int32_t> area_uids;
            for (const auto& a : sec.event_info.areas) area_uids.insert(a.unique_id);
            std::size_t area_refs = 0, matched_refs = 0;
            for (const auto& tg : sec.triggers) {
                if (!tg.scripts.empty()) check(!tg.scripts.front().empty());
                for (std::int32_t uid : tg.event_area_refs) {
                    ++area_refs;
                    if (area_uids.count(uid)) ++matched_refs;
                }
            }
            check(area_refs > 0 && matched_refs > 0 && matched_refs == area_refs);
            check(sec.water.present && !sec.water.new_format && sec.water.alpha_width == 512);
            check(sec.prop_info.props.size() == 107);
            if (!sec.prop_info.props.empty()) {
                const EtProp& p0 = sec.prop_info.props[0];
                check(!p0.name.empty() && p0.name.size() > 4 && lowerAscii(p0.name.substr(p0.name.size() - 4)) == ".skn");
                check(std::isfinite(p0.scale[0]) && p0.scale[0] != 0.0f);
            }
            // Prop v0 header (100_1a) and WATE v1 (32_3a) were covered by testGrid; check names too.
        }
        std::string text = build_etworld_text(w, "1-1a");
        check(text.find("EtWorld: 1-1a") != std::string::npos);
        check(text.find("props: 107") != std::string::npos);
        check(text.find("SECTOR [0,0]") != std::string::npos);
    }
    // 100_1a water level / WATE v1 details.
    {
        EtWorld w;
        std::string err;
        const EtWorldProvider provider = [&](const std::string& p) { return c.read(p); };
        check(load_etworld_grid("mapdata", "100_1a", provider, w, &err));
        if (!w.sectors.empty()) {
            check(w.sectors[0].water.present && w.sectors[0].water.enabled);
            check(std::fabs(w.sectors[0].water.water_level - (-1680.0f)) < 0.01f);
        }
        EtWorld w2;
        check(load_etworld_grid("mapdata", "32_3a", provider, w2, &err));
        if (!w2.sectors.empty()) {
            check(w2.sectors[0].water.present && w2.sectors[0].water.new_format);
            check(w2.sectors[0].water.alpha_width > 0 && w2.sectors[0].water.alpha.size() > 0);
        }
    }
    // gm_map 8-byte PropInfo? At minimum loader must tolerate it without failing the grid.
    {
        EtWorld w;
        std::string err;
        const EtWorldProvider provider = [&](const std::string& p) { return c.read(p); };
        check(load_etworld_grid("mapdata", "gm_map", provider, w, &err));
        if (!w.sectors.empty()) {
            const std::size_t raw_prop_size = c.read("mapdata\\grid\\gm_map\\0_0\\propinfo.ini").size();
            std::printf("gm_map propinfo bytes=%zu parsed=%d props=%zu warnings=%zu\n", raw_prop_size,
                        w.sectors[0].has_prop_info ? 1 : 0, w.sectors[0].prop_info.props.size(), w.warnings.size());
        }
    }

    // Scene builder: terrain-only on 1-1a (full 16 blocks), then a small prop subset.
    {
        EtWorld w;
        std::string err;
        const EtWorldProvider provider = [&](const std::string& p) { return c.read(p); };
        check(load_etworld_grid("mapdata", "1-1a", provider, w, &err));
        const EtWorldReadFn read_fn = [&](const std::string& p) { return c.read(p); };
        const EtWorldResolveFn resolve_fn = [&](const std::string& n, const std::string& prefer) {
            return c.resolve(n, prefer);
        };
        EtWorldScene terrain_scene;
        EtWorldSceneOptions topts;
        topts.terrain = true;
        topts.props = false;
        topts.water = false;
        check(build_etworld_scene(w, topts, read_fn, resolve_fn, terrain_scene, &err));
        check(terrain_scene.terrain.size() == 16);
        check(terrain_scene.stats.terrain_blocks == 16);
        check(terrain_scene.stats.terrain_vertices == 16 * 51 * 51);
        check(terrain_scene.stats.terrain_triangles == 16 * 50 * 50 * 2);
        if (!terrain_scene.terrain.empty()) {
            const TerrainBatch& b = terrain_scene.terrain[0];
            check(b.vertices.size() == 51 * 51 && b.indices.size() == 50 * 50 * 6);
            bool weights_ok = true;
            for (const TerrainVertex& v : b.vertices) {
                const float s = v.weights[0] + v.weights[1] + v.weights[2] + v.weights[3];
                if (!(s > 0.99f && s < 1.01f)) weights_ok = false;
            }
            check(weights_ok);
            const float ux = std::fabs(b.vertices[0].nrm[1]);
            check(ux > 0.5f && ux <= 1.0001f);
        }
        // Bounds should cover the 100x100 map: x,z in [-5000, +5000].
        check(terrain_scene.stats.has_bounds);
        check(std::fabs(terrain_scene.stats.bounds_min[0] - (-5000.0f)) < 0.01f);
        check(std::fabs(terrain_scene.stats.bounds_max[0] - 5000.0f) < 0.01f);

        EtWorldSceneOptions popts;
        popts.terrain = false;
        popts.props = true;
        popts.water = false;
        popts.max_props = 8;
        EtWorldScene prop_scene;
        const bool prop_ok = build_etworld_scene(w, popts, read_fn, resolve_fn, prop_scene, &err);
        check(prop_ok);
        std::printf("  props preview (cap 8): total=%d loaded=%d missing=%d failed=%d meshes=%d verts=%d tris=%d\n",
                    prop_scene.stats.props_total, prop_scene.stats.props_loaded, prop_scene.stats.props_missing_asset,
                    prop_scene.stats.props_failed, prop_scene.stats.prop_meshes, prop_scene.stats.prop_vertices,
                    prop_scene.stats.prop_triangles);
        check(prop_scene.stats.props_total == 107);
        check(prop_scene.stats.props_loaded > 0);
        check(prop_scene.stats.prop_meshes > 0);
        check(prop_scene.stats.prop_vertices > 0 && prop_scene.stats.prop_triangles > 0);
        check(prop_scene.msh.meshes.size() == prop_scene.skn.entries.size());
        check(prop_scene.msh.meshes.size() == static_cast<std::size_t>(prop_scene.stats.prop_meshes));
        check(prop_scene.stats.has_bounds);

        // Water plane: 1-1a sample has an old disabled water; 100_1a is enabled -> one synthetic plane.
        EtWorld w100;
        check(load_etworld_grid("mapdata", "100_1a", provider, w100, &err));
        EtWorldSceneOptions wopts;
        wopts.terrain = false;
        wopts.props = false;
        wopts.water = true;
        EtWorldScene water_scene;
        check(build_etworld_scene(w100, wopts, read_fn, resolve_fn, water_scene, &err));
        check(water_scene.stats.water_planes == 1);
        check(water_scene.msh.meshes.size() == 1 && water_scene.skn.entries.size() == 1);
        check(water_scene.stats.has_bounds);
    }

    testWaterAndOverlays(c);
    testAnimatedProps(c);
}

} // namespace

int main(int argc, char** argv) {
    bool scan_paks = true;
    fs::path pak_dir = "L:\\DragonNest";
    if (const char* env = std::getenv("DN_PAK_DIR"); env && *env) pak_dir = env;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--no-pak") scan_paks = false;
        else if (std::string_view(argv[i]) == "--pak-dir" && i + 1 < argc) pak_dir = argv[++i];
    }
    testSynthetic();
    if (scan_paks) testCorpus(pak_dir);
    std::printf("%d checks, %d failures\n", gChecks, gFailures);
    if (gFailures == 0) std::printf("ALL ETWORLD TESTS PASSED\n");
    return gFailures == 0 ? 0 : 1;
}
