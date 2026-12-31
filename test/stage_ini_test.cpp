// Standalone tests for src/viewers/stage_ini.{hpp,cpp}.
//
// Build (from PowerShell):
//   & "J:\clang\bin\clang++.exe" -std=c++20 -O2 -I "J:\dntool\lib\zlib-turbo" -I "J:\dntool\build-release\lib\zlib-turbo" -I "J:\dntool\src" ^
//       "J:\dntool\test\stage_ini_test.cpp" "J:\dntool\src\viewers\stage_ini.cpp" ^
//       "J:\dntool\src\viewers\etworld.cpp" ^
//       "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
//       "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\src\pak\pak_io.cpp" ^
//       "J:\dntool\build-release\lib\zlib-turbo\libzs.a" -o "J:\dntool\test\stage_ini_test.exe"
//
// Real-asset corpus requires L:\DragonNest\Resource00.pak .. Resource31.pak (skipped if absent).

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "pak/pak_core.hpp"
#include "viewers/etworld.hpp"
#include "viewers/stage_ini.hpp"

namespace {

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const std::string& what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::cout << "FAIL: " << what << "\n";
    }
}

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::vector<std::uint8_t> bytes_of(std::string_view s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

void put_i32(std::vector<std::uint8_t>& b, std::int32_t v) {
    std::uint32_t u = static_cast<std::uint32_t>(v);
    for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>((u >> (8 * i)) & 0xff));
}

void put_f32(std::vector<std::uint8_t>& b, float v) {
    std::uint32_t u;
    std::memcpy(&u, &v, 4);
    put_i32(b, static_cast<std::int32_t>(u));
}

void put_str(std::vector<std::uint8_t>& b, std::string_view s) {
    put_i32(b, static_cast<std::int32_t>(s.size() + 1));
    b.insert(b.end(), s.begin(), s.end());
    b.push_back(0);
}

// Synthetic valid samples matching the observed client layouts.
std::vector<std::uint8_t> sample_default() {
    std::vector<std::uint8_t> b;
    put_str(b, "Sector 0.0");
    return b;
}

std::vector<std::uint8_t> sample_grass() {
    std::vector<std::uint8_t> b;
    for (int i = 0; i < 12; ++i) put_f32(b, 100.0f + i);
    put_f32(b, 8.0f);
    put_f32(b, 15.0f);
    put_str(b, "GrassTexture.dds");
    put_i32(b, 16);
    for (int i = 0; i < 16; ++i) b.push_back(i % 3 == 0 ? 1 : 0);
    return b;
}

std::vector<std::uint8_t> sample_colbuild() {
    std::vector<std::uint8_t> b(1024, 0);
    const char* magic = "Eternity Engine Kd-Tree File";
    std::memcpy(b.data(), magic, std::strlen(magic));
    std::int32_t ver = 10;
    std::memcpy(b.data() + 256, &ver, 4);
    put_i32(b, 2); // primitives
    put_i32(b, 0); // CT_BOX
    for (int i = 0; i < 15; ++i) put_f32(b, static_cast<float>(i));
    put_i32(b, 3); // CT_TRIANGLE
    for (int i = 0; i < 9; ++i) put_f32(b, static_cast<float>(i) * 2);
    put_i32(b, 1); // split
    put_f32(b, 12.5f);
    put_i32(b, static_cast<std::int32_t>((1u << 30) | 2u));
    put_i32(b, 1); // leaf
    put_i32(b, 7);
    for (int i = 0; i < 6; ++i) put_f32(b, static_cast<float>(i) - 3.0f);
    return b;
}

std::vector<std::uint8_t> sample_navigation() {
    std::vector<std::uint8_t> b;
    put_i32(b, static_cast<std::int32_t>(0xEFEFEFEFu));
    put_i32(b, 12); // version
    put_i32(b, 1);  // cell count
    for (int i = 0; i < 9; ++i) put_f32(b, static_cast<float>(i));
    put_i32(b, 0);  // attribute
    put_i32(b, 1);  // v10 cell type
    put_i32(b, 0); put_i32(b, 0); put_i32(b, 0); // v11 wall attrs
    put_i32(b, 2);  // v12 navmesh type
    put_i32(b, -1); put_i32(b, -1); put_i32(b, -1); // neighbors
    put_i32(b, 1);  // linkable node count
    put_i32(b, 0); put_i32(b, 1);
    return b;
}

std::vector<std::uint8_t> sample_copyinfo() {
    std::vector<std::uint8_t> b(64, 0);
    const char* name = "SS_GoldDragon_Nest_C";
    std::memcpy(b.data(), name, std::strlen(name));
    return b;
}

void test_synthetic() {
    using namespace dnt::viewers;
    struct Sample { const char* name; std::vector<std::uint8_t> data; bool exact; };
    const std::vector<Sample> samples = {
        {"default.ini", sample_default(), true},
        {"grasstable.ini", sample_grass(), true},
        {"colbuild.ini", sample_colbuild(), true},
        {"navigation.ini", sample_navigation(), true},
        {"copyinfo.ini", sample_copyinfo(), true},
    };
    for (const auto& s : samples) {
        const std::string label = std::string("synthetic ") + s.name;
        check(is_stage_ini_file(s.name), label + " is_stage_ini_file");
        check(is_stage_ini_file(std::string("C:\\mapdata\\GRID\\x\\") + s.name),
              label + " path + uppercase");
        const auto r = parse_stage_ini(s.name, s.data);
        check(r.ok, label + " valid parse: " + r.error);
        check(r.kind == s.name, label + " kind");
        check(r.error.empty(), label + " empty error");
        check(!r.text.empty(), label + " non-empty text");
        if (s.exact) check(r.text.find("Exact EOF: yes") != std::string::npos, label + " exact EOF");
        const auto r2 = parse_stage_ini(std::string("DIR\\") + s.name, s.data);
        check(r2.text == r.text, label + " deterministic/path-insensitive");

        // Truncations must never crash and must fail for strictly structured formats.
        for (std::size_t cut : {std::size_t(0), std::size_t(1), std::size_t(3), std::size_t(4),
                                s.data.size() / 2, s.data.size() - 1}) {
            const auto t = parse_stage_ini(s.name, std::span<const std::uint8_t>(s.data.data(), cut));
            check(!t.ok || !t.error.empty(), label + " truncated " + std::to_string(cut) + " handled");
            if (cut < s.data.size()) {
                check(!t.ok, label + " truncated " + std::to_string(cut) + " rejected");
            }
        }
        // Trailing byte must be rejected.
        auto extra = s.data;
        extra.push_back(0x5a);
        const auto tr = parse_stage_ini(s.name, extra);
        check(!tr.ok, label + " trailing byte rejected");
        check(!tr.error.empty(), label + " trailing byte error");
    }

    // default.ini: missing NUL and bogus string length.
    {
        auto bad = bytes_of("\xff\xff\xff\xff");
        check(!parse_stage_ini("default.ini", bad).ok, "default bad length rejected");
        auto no_nul = sample_default();
        no_nul.back() = 'X';
        check(!parse_stage_ini("default.ini", no_nul).ok, "default missing NUL rejected");
        check(!parse_stage_ini("DEFAULT.INI", std::vector<std::uint8_t>{}).ok,
              "default empty tombstone reported");
    }
    // grass: negative / oversized length.
    {
        auto bad = sample_grass();
        bad[56] = 0xff; bad[57] = 0xff; bad[58] = 0xff; bad[59] = 0xff;
        check(!parse_stage_ini("grasstable.ini", bad).ok, "grass invalid string length rejected");
        auto bad2 = sample_grass();
        const std::size_t npos = bad2.size() - 16 - 4; // int32 grass byte count
        bad2[npos] = 0xff; bad2[npos + 1] = 0xff; bad2[npos + 2] = 0xff; bad2[npos + 3] = 0xff;
        check(!parse_stage_ini("grasstable.ini", bad2).ok, "grass invalid byte count rejected");
    }
    // colbuild: bad magic / version / collision type.
    {
        auto bad = sample_colbuild();
        bad[0] = 'X';
        check(!parse_stage_ini("colbuild.ini", bad).ok, "colbuild bad magic rejected");
        auto bad2 = sample_colbuild();
        bad2[256] = 9;
        check(!parse_stage_ini("colbuild.ini", bad2).ok, "colbuild bad version rejected");
        auto bad3 = sample_colbuild();
        bad3[1024] = 17;
        check(!parse_stage_ini("colbuild.ini", bad3).ok, "colbuild bad CollisionType rejected");
        auto bad4 = sample_colbuild();
        bad4[1024] = 0x7f; bad4[1025] = 0xff; bad4[1026] = 0xff; bad4[1027] = 0x7f;
        check(!parse_stage_ini("colbuild.ini", bad4).ok, "colbuild huge prim count rejected");
    }
    // navigation: bad signature/count, legacy variant.
    {
        auto bad = sample_navigation();
        bad[0] = 0;
        check(!parse_stage_ini("navigation.ini", bad).ok, "navigation bad legacy count rejected");
        auto bad2 = sample_navigation();
        bad2[8] = 0x7f; bad2[9] = 0xff; bad2[10] = 0xff; bad2[11] = 0x7f;
        check(!parse_stage_ini("navigation.ini", bad2).ok, "navigation huge cell count rejected");
        // Legacy v0 (no signature): 1 cell = 36+4+12 = 52 bytes.
        std::vector<std::uint8_t> legacy;
        put_i32(legacy, 1);
        for (int i = 0; i < 9; ++i) put_f32(legacy, static_cast<float>(i));
        put_i32(legacy, 0);
        put_i32(legacy, -1); put_i32(legacy, -1); put_i32(legacy, -1);
        const auto r = parse_stage_ini("navigation.ini", legacy);
        check(r.ok, "navigation legacy v0: " + r.error);
        check(r.text.find("Version         : 0") != std::string::npos, "navigation legacy version 0");
    }
    // copyinfo: size and missing NUL.
    {
        check(!parse_stage_ini("copyinfo.ini", std::vector<std::uint8_t>(63, 0)).ok,
              "copyinfo 63 bytes rejected");
        check(!parse_stage_ini("copyinfo.ini", std::vector<std::uint8_t>(65, 0)).ok,
              "copyinfo 65 bytes rejected");
        check(!parse_stage_ini("copyinfo.ini", std::vector<std::uint8_t>(64, 'A')).ok,
              "copyinfo non-NUL rejected");
    }
    // bakeventareainfo: opaque fallback must be safe on arbitrary bytes.
    {
        const auto r = parse_stage_ini("bakeventareainfo.ini", std::vector<std::uint8_t>{1, 2, 3});
        check(r.ok && !r.text.empty(), "bakeventareainfo short fallback safe");
        std::vector<std::uint8_t> big(16055, 0);
        std::memcpy(big.data(), "\x42\0\0\0\x04\0\0\0\0\0\0\0\x08\0\0\0", 16);
        const auto r2 = parse_stage_ini("bakeventareainfo.ini", big);
        check(r2.ok && r2.text.find("16055") != std::string::npos, "bakeventareainfo detected header");
    }
    // Unknown .ini.
    {
        check(!is_stage_ini_file("random.ini"), "unknown ini not stage ini");
        const auto r = parse_stage_ini("random.ini", bytes_of("hello"));
        check(!r.ok && !r.error.empty() && !r.text.empty(), "unknown ini clean fallback");
    }
}

struct Item { std::string path; std::size_t size; int pak; };

void test_corpus() {
    using namespace dnt::viewers;
    const std::array<std::string, 6> kinds = {
        "default.ini", "grasstable.ini", "colbuild.ini",
        "navigation.ini", "copyinfo.ini", "bakeventareainfo.ini"
    };
    // Raw index records across the 32 client PAKs: default 1072, grasstable 1070,
    // colbuild 1061, navigation 1062, copyinfo 10, bakeventareainfo 13.
    // Every duplicate path has a zero-length tombstone; last-wins effective counts are below.
    const std::array<std::size_t, 6> expected_raw = {1072, 1070, 1061, 1062, 10, 13};
    const std::array<std::size_t, 6> expected_effective = {1069, 1069, 1058, 1060, 10, 13};
    std::array<std::size_t, 6> raw_counts{};
    std::map<std::string, std::map<std::string, Item>> effective;
    std::size_t paks_opened = 0;
    for (int p = 0; p < 32; ++p) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "L:\\DragonNest\\Resource%02d.pak", p);
        std::error_code ec;
        if (!std::filesystem::exists(buf, ec)) continue;
        try {
            const pak::PakFile pak = pak::PakFile::open(std::filesystem::path(buf));
            ++paks_opened;
            for (std::size_t i = 0; i < pak.fileCount(); ++i) {
                const pak::Entry& e = pak.entry(i);
                const std::string fn = lower(std::string(e.fileName()));
                for (std::size_t ki = 0; ki < kinds.size(); ++ki) {
                    if (fn == kinds[ki]) {
                        ++raw_counts[ki];
                        effective[kinds[ki]][e.fullPath] = {e.fullPath, e.decompressedSize, p};
                    }
                }
            }
        } catch (const std::exception& ex) {
            check(false, std::string("open ") + buf + ": " + ex.what());
        }
    }
    if (paks_opened == 0) {
        std::cout << "SKIP corpus tests (L:\\DragonNest\\Resource*.pak not found)\n";
        return;
    }
    check(paks_opened == 32, "32 client PAKs opened");
    std::vector<pak::PakFile> opened;
    opened.reserve(paks_opened);
    for (int p = 0; p < 32; ++p) {
        char buf[256];
        std::snprintf(buf, sizeof(buf), "L:\\DragonNest\\Resource%02d.pak", p);
        std::error_code ec;
        if (!std::filesystem::exists(buf, ec)) continue;
        opened.push_back(pak::PakFile::open(std::filesystem::path(buf)));
    }

    for (std::size_t ki = 0; ki < kinds.size(); ++ki) {
        const std::string& k = kinds[ki];
        std::vector<Item> items;
        for (const auto& [key, item] : effective[k]) items.push_back(item);
        check(raw_counts[ki] == expected_raw[ki],
              k + " raw index count " + std::to_string(raw_counts[ki]) +
              " (expected " + std::to_string(expected_raw[ki]) + ")");
        check(items.size() == expected_effective[ki],
              k + " effective count " + std::to_string(items.size()) +
              " (expected " + std::to_string(expected_effective[ki]) + ")");
        std::size_t tombstones = 0, ok = 0, exact_eof = 0, failed = 0;
        std::string first_error;
        for (const Item& it : items) {
            check(is_stage_ini_file(it.path), k + " is_stage_ini_file " + it.path);
            if (it.size == 0) {
                ++tombstones;
                const auto r = parse_stage_ini(it.path, {});
                check(!r.ok, k + " tombstone rejected " + it.path);
                continue;
            }
            const pak::Entry* e = opened[static_cast<std::size_t>(it.pak)].find(it.path);
            if (!e) { check(false, k + " entry lookup " + it.path); continue; }
            std::vector<std::uint8_t> data;
            try {
                data = opened[static_cast<std::size_t>(it.pak)].readSubfile(*e);
            } catch (const std::exception& ex) {
                check(false, k + " readSubfile " + it.path + ": " + ex.what());
                continue;
            }
            check(data.size() == it.size, k + " decompressed size " + it.path);
            const auto r = parse_stage_ini(it.path, data);
            if (r.ok) {
                ++ok;
                check(r.kind == k, k + " kind " + it.path);
                check(r.error.empty(), k + " empty error " + it.path);
                check(!r.text.empty(), k + " non-empty dump " + it.path);
                if (r.text.find("Exact EOF: yes") != std::string::npos) ++exact_eof;
            } else {
                ++failed;
                if (first_error.empty()) first_error = it.path + ": " + r.error;
            }
        }
        check(failed == 0, k + " parse failures=" + std::to_string(failed) +
              " first=" + first_error);
        std::cout << "  " << k << ": total=" << items.size() << " tombstones=" << tombstones
                  << " ok=" << ok << " exact_eof=" << exact_eof << " failed=" << failed << "\n";
        if (k != "bakeventareainfo.ini") {
            check(exact_eof == ok, k + " all non-tombstone parses reach exact EOF");
        }
    }
}

} // namespace

int main() {
    std::cout << "stage_ini_test: synthetic\n";
    test_synthetic();
    std::cout << "stage_ini_test: real-asset corpus\n";
    test_corpus();
    std::cout << "ALL STAGE INI TESTS: " << (g_checks - g_failed) << "/" << g_checks
              << " passed, " << g_failed << " failed\n";
    return g_failed ? 1 : 0;
}
