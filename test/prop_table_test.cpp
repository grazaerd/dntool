// prop_table_test.cpp - standalone checks for src/viewers/prop_table.cpp.
// Build (from J:\dntool):
//   clang++ -std=c++20 -O2 -I src -I lib/zlib-turbo -I build-release/lib/zlib-turbo test/prop_table_test.cpp
//     src/viewers/prop_table.cpp src/dnt/dnt_table.cpp src/pak/pak_io.cpp
//     src/pak/aes256.cpp src/pak/ewaf256.cpp src/pak/zlib_codec.cpp
//     build-release/lib/zlib-turbo/libzs.a -o test/prop_table_test.exe
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

#include "pak/pak_core.hpp"
#include "viewers/prop_table.hpp"

using namespace dnt::viewers;

static int g_checks = 0, g_fails = 0;
#define CHECK(cond) do { ++g_checks; if (!(cond)) { ++g_fails; std::cerr << "FAIL line " << __LINE__ << ": " #cond "\n"; } } while (0)

int main(int argc, char** argv) {
    const std::string pakDir = argc > 1 ? argv[1] : "L:\\DragonNest";
    std::vector<std::uint8_t> bytes;
    for (const auto& f : std::filesystem::directory_iterator(pak::utf8ToPath(pakDir))) {
        if (!f.is_regular_file()) continue;
        const std::string name = f.path().filename().string();
        if (name.size() < 5 || name.substr(name.size() - 4) != ".pak") continue;
        auto pak = pak::PakFile::open(f.path());
        for (const auto& e : pak.entries()) {
            std::string low = e.fullPath;
            for (char& c : low) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            const bool isPropTable = low.size() >= 26 && low.substr(low.size() - 26) == "resource\\ext\\proptable.dnt";
            if (e.diskSize != 0 && e.decompressedSize != 0 && isPropTable) {
                pak.readSubfile(e, bytes);
                std::cout << "read " << f.path().filename().string() << ":" << e.fullPath
                          << " (" << e.decompressedSize << " bytes)\n";
                break;
            }
        }
        if (!bytes.empty()) break;
    }
    if (bytes.empty()) {
        std::cout << "proptable.dnt not found under " << pakDir << " (skipping corpus checks)\n";
        return 0;
    }
    auto res = PropTable::parse(bytes);
    if (!res.ok) std::cerr << "parse error: " << res.error << "\n";
    CHECK(res.ok);
    CHECK(res.error.empty());
    std::cout << "unique rows=" << res.table.size() << "\n";
    CHECK(res.table.size() == 7483);
    CHECK(res.table.find("AirShip.skn") != nullptr);
    CHECK(res.table.find("airship.SKN") != nullptr);
    CHECK(res.table.find("nonexistent_prop.skn") == nullptr);
    CHECK(res.table.classIdFor("Light.skn") == 4);
    CHECK(res.table.classIdFor("LIGHT.SKN") == 4);
    CHECK(res.table.classIdFor("Camera.skn") == 14);
    CHECK(res.table.classIdFor("camera.SKN") == 14);
    CHECK(res.table.classIdFor("nonexistent_prop.skn") == 0);

    int actCount = 0;
    for (const auto& row : res.table.rows()) {
        if (is_act_prop_class(row.classId)) ++actCount;
        CHECK(!row.name.empty());
    }
    std::cout << "act-prop rows=" << actCount << "\n";
    CHECK(actCount > 2500);

    if (const auto* air = res.table.find("AirShip.skn")) {
        CHECK(air->classId == 1);
        CHECK(air->aniName == "AirShip_Ani.ani");
    }
    if (const auto* plant = res.table.find("Elfland_PlantSmall01.skn")) {
        CHECK(plant->classId != 0);
    }
    CHECK(is_act_prop_class(1));
    CHECK(is_act_prop_class(2));
    CHECK(is_act_prop_class(20));
    CHECK(!is_act_prop_class(0));
    CHECK(!is_act_prop_class(4));
    CHECK(!is_act_prop_class(8));
    CHECK(!is_act_prop_class(14));
    CHECK(PropTable::pickDefaultAction("A;B;C", 1) == PropTable::pickDefaultAction("A;B;C", 1));
    const std::string picked = PropTable::pickDefaultAction("A;B;C", 1);
    CHECK(picked == "A" || picked == "B" || picked == "C");
    CHECK(PropTable::pickDefaultAction("", 1).empty());

    auto bad = PropTable::parse({});
    CHECK(!bad.ok);
    CHECK(!bad.error.empty());
    const std::uint8_t junk[] = {'n','o','t','a','d','n','t'};
    CHECK(!PropTable::parse(junk).ok);

    std::printf("PROP TABLE TESTS: %d checks, %d failures\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
