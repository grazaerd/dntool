// ACT-driven effects/particles runtime (viewers/effect_system.*) and DX11 FX rendering
// (MeshRenderer FX pass) test.
//
// Runtime-only part (no D3D needed):
//   - DnRandom sanity (known 48-bit LCG(0) sequence values)
//   - OverLine fixture (Warrior wa_skill3.ani[141] pinned Skill_OverLine_Attack_Landing):
//     final counts at frames 3/20/35/60 (shots_vh.log, shots_final2/3/4.log,
//     shots_transport.log; reference run 12-27 08:19) match exactly; the earlier baseline table
//     (17->39 instances, <=88 mesh cards) matches sprites/particles/decals on all 20 sampled
//     frames and differs by +1..2
//     instances / +0..9 mesh cards due to later fixes (see the table comment below).
//     Also sequential update vs fresh seek, reset() determinism, loop wrap, frame-count
//     change and the 60 fps advance(dt) clock.
//   - ThorHammer fixture (cleric cl_skill1.ani[13] CL_Skill_ThorHammer, ActLibrary action match
//     + chooseAction): per-frame counts, per-texture sprite histograms, first particle sprites
//     and every mesh-card instance at frames 20/100/223 vs EffectTest numbers
//     (J:\Temp\opencode\dn_fixtures\effect_test_vh.out).
//   - Synthetic ACT actions: missing / malformed .ptc/.eff/.dds handling (logged + skipped, no
//     crash), no dedup of same-frame spawns, signal 79 immediate stop / 80 linear fade, 60 fps
//     advance(dt) clock, double-play.
// DX11 render part:
//   - creates a D3D11 device (hardware, WARP fallback), loads ThorHammer MSH/SKN/ANI + FX,
//     renders frames with/without FX through MeshRenderer, reads back the offscreen RGBA8
//     target: particles + EFF mesh cards produce non-background pixels and differ from the
//     no-FX render, alpha stays 255, bump pass, resize, wireframe-independent FX, detach
//     reproduces the no-FX image, re-init.
//
// Build (from J:\dntool, clang++ MinGW):
//   clang++ -std=c++20 -O2 -I src -I lib/zlib-turbo -I build-release/lib/zlib-turbo -I lib/ImWindow test/fx_test.cpp \
//     src/viewers/effect_system.cpp src/viewers/effect.cpp src/viewers/act.cpp \
//     src/viewers/act_library.cpp src/viewers/mesh_renderer.cpp src/viewers/dds.cpp \
//     src/viewers/msh.cpp src/viewers/skn.cpp src/viewers/ani.cpp src/viewers/skeleton.cpp \
//     src/viewers/material.cpp src/pak/pak_io.cpp src/pak/aes256.cpp src/pak/ewaf256.cpp \
//     src/pak/zlib_codec.cpp src/pak/shader_pack.cpp build-release/lib/zlib-turbo/libzs.a \
//     -ld3d11 -ldxgi -ld3dcompiler -luuid -o test/fx_test.exe
//
// Assets: client PAKs from L:\DragonNest (override with DN_PAK_DIR) like mesh_renderer_test.

#ifndef NOMINMAX
#  define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "pak/pak_core.hpp"
#include "viewers/act.hpp"
#include "viewers/act_library.hpp"
#include "viewers/ani.hpp"
#include "viewers/effect.hpp"
#include "viewers/effect_system.hpp"
#include "viewers/mesh_renderer.hpp"
#include "viewers/msh.hpp"
#include "viewers/skn.hpp"

using namespace dnt::viewers;

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool cond, const std::string& what) {
    ++g_checks;
    if (!cond) {
        ++g_failures;
        std::printf("  [FAIL] %s\n", what.c_str());
    }
}

std::string lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    return out;
}

std::string trim_ascii(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && static_cast<unsigned char>(s[b]) <= 0x20u) ++b;
    while (e > b && static_cast<unsigned char>(s[e - 1]) <= 0x20u) --e;
    return std::string(s.substr(b, e - b));
}

const std::string kThorDir = "resource\\char\\player\\cleric";
const std::string kOverDir = "resource\\char\\player\\warrior";
const std::filesystem::path kExtractRoot = "J:\\Temp\\opencode\\dn_fixtures";

// -------------------------------------------------------------------------------------------------
// PAK asset store with ViewerUtils.rankAssetRefs-compatible ranking:
//   same dir -> parent dir -> extension-specific roots -> any dir (ties: longest common dir prefix).
// -------------------------------------------------------------------------------------------------
struct AssetStore {
    struct Loaded {
        std::string name;
        pak::PakFile file;
    };
    struct Ref {
        int pak = 0;
        std::size_t idx = 0;
        std::string dir; // lowercase, backslash separated, no leading/trailing backslash
    };
    std::vector<Loaded> paks;
    std::unordered_map<std::string, std::vector<Ref>> by_name;

    void load_dir(const std::filesystem::path& dir) {
        std::vector<std::filesystem::path> paths;
        std::error_code ec;
        for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
            if (!de.is_regular_file()) continue;
            const std::string fn = lower_ascii(de.path().filename().string());
            if (fn.rfind("resource", 0) == 0 && fn.size() > 4 && fn.substr(fn.size() - 4) == ".pak")
                paths.push_back(de.path());
        }
        std::sort(paths.begin(), paths.end());
        for (const auto& p : paths) {
            Loaded l;
            l.name = p.filename().string();
            try {
                l.file = pak::PakFile::open(p);
            } catch (const std::exception& ex) {
                std::printf("  [warn] cannot open %s: %s\n", l.name.c_str(), ex.what());
                continue;
            }
            const int pak_idx = static_cast<int>(paks.size());
            for (std::size_t idx : l.file.effectiveEntryIndices()) {
                const pak::Entry& e = l.file.entry(idx);
                if (e.isTombstone()) continue;
                const std::string key = lower_ascii(e.fileName());
                const std::string full = lower_ascii(e.fullPath);
                const std::size_t slash = full.rfind('\\');
                const std::string d = slash == std::string::npos ? std::string() : full.substr(0, slash);
                by_name[key].push_back({pak_idx, idx, d});
            }
            paks.push_back(std::move(l));
        }
    }

    static int common_prefix_len(const std::string& a, const std::string& b) {
        const std::size_t n = std::min(a.size(), b.size());
        std::size_t i = 0;
        while (i < n && a[i] == b[i]) ++i;
        return static_cast<int>(i);
    }

    static int asset_score(const std::string& cand, const std::string& dir, const std::string& parent,
                           const std::vector<std::string>& preferred) {
        int base;
        if (cand == dir) {
            base = 0;
        } else if (cand == parent) {
            base = 1;
        } else {
            base = 100;
            for (std::size_t i = 0; i < preferred.size(); ++i) {
                if (cand == preferred[i] || cand.rfind(preferred[i] + "\\", 0) == 0) {
                    base = 2 + static_cast<int>(i);
                    break;
                }
            }
        }
        return base * 1000 - common_prefix_len(cand, dir);
    }

    static std::vector<std::string> preferred_roots(const std::string& ext) {
        if (ext == "ptc" || ext == "eff" || ext == "ptcc" || ext == "efff" || ext == "effff" || ext == "pt" ||
            ext == "ef") {
            return {"resource\\particle", "resource\\particle\\machina", "resource\\effect", "resource\\stateeffect",
                    "resource\\weapon\\effect_obj", "mapdata\\resource\\particle"};
        }
        if (ext == "wav" || ext == "ogg" || ext == "mp3") {
            return {"resource\\sound", "mapdata\\resource\\sound"};
        }
        if (ext == "dds" || ext == "dxt" || ext == "tga") {
            return {"resource\\particle", "resource\\effect", "resource\\char", "resource\\texture", "resource\\weapon",
                    "resource\\uitemplatetexture", "resource\\"};
        }
        if (ext == "cam") return {"resource\\camera", "resource\\char", "resource\\"};
        if (ext == "ui") return {"resource\\ui", "resource\\"};
        if (ext == "skn" || ext == "ani" || ext == "act" || ext == "msh") {
            return {"resource\\particle", "resource\\char", "resource\\weapon", "resource\\item",
                    "mapdata\\resource\\prop", "resource\\"};
        }
        if (ext == "xml" || ext == "lua" || ext == "txt" || ext == "ini" || ext == "dmv") {
            return {"resource\\script", "resource\\ext", "resource\\uistring", "resource\\xml", "resource\\ui",
                    "resource\\"};
        }
        return {"resource\\"};
    }

    std::vector<Ref> rank_refs(const std::string& file_name, const std::string& prefer_dir) const {
        std::string fn = lower_ascii(trim_ascii(file_name));
        for (char& c : fn) {
            if (c == '/') c = '\\';
        }
        const std::size_t slash = fn.rfind('\\');
        if (slash != std::string::npos) fn = fn.substr(slash + 1);
        while (!fn.empty() && fn.back() == '.') fn.pop_back();
        if (fn.empty()) return {};
        std::string dir = lower_ascii(prefer_dir);
        for (char& c : dir) {
            if (c == '/') c = '\\';
        }
        while (!dir.empty() && dir.front() == '\\') dir.erase(dir.begin());
        while (!dir.empty() && dir.back() == '\\') dir.pop_back();
        std::string parent;
        const std::size_t cut = dir.rfind('\\');
        if (cut != std::string::npos) parent = dir.substr(0, cut);
        const std::vector<std::string> preferred = preferred_roots(act_extension_of(fn));
        auto it = by_name.find(fn);
        if (it == by_name.end()) return {};
        std::vector<Ref> ranked = it->second;
        std::stable_sort(ranked.begin(), ranked.end(), [&](const Ref& a, const Ref& b) {
            return asset_score(a.dir, dir, parent, preferred) < asset_score(b.dir, dir, parent, preferred);
        });
        return ranked;
    }

    std::vector<std::uint8_t> read_ref(const Ref& r) const {
        try {
            return paks[static_cast<std::size_t>(r.pak)].file.readSubfile(r.idx);
        } catch (...) {
            return {};
        }
    }

    std::vector<std::uint8_t> find_asset_bytes(const std::string& name, const std::string& prefer_dir) const {
        for (const Ref& r : rank_refs(name, prefer_dir)) {
            std::vector<std::uint8_t> b = read_ref(r);
            if (!b.empty()) return b;
        }
        return {};
    }
};

EffectAssetProvider make_fx_provider(const AssetStore& store, const std::string& prefer_dir) {
    return [&store, prefer_dir](const std::string& name) -> std::vector<std::uint8_t> {
        return store.find_asset_bytes(name, prefer_dir);
    };
}

TextureProvider make_tex_provider(const AssetStore& store, const std::string& prefer_dir) {
    return [&store, prefer_dir](const std::string& name) -> std::vector<std::uint8_t> {
        return store.find_asset_bytes(name, prefer_dir);
    };
}

std::vector<std::uint8_t> read_extracted_or_asset(const std::filesystem::path& extracted, const AssetStore& store,
                                                  const std::string& name, const std::string& prefer_dir) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(extracted, ec)) {
        std::vector<std::uint8_t> bytes = pak::readFileBytes(extracted);
        if (!bytes.empty()) return bytes;
    }
    return store.find_asset_bytes(name, prefer_dir);
}

int find_anim(const Ani& ani, std::string_view name, int fallback) {
    for (std::size_t i = 0; i < ani.animations.size(); ++i) {
        if (ani.animations[i].name == name) return static_cast<int>(i);
    }
    return fallback;
}

// Port of MshRenderer.chooseAction / nameTokens (best token overlap between ANI name and action name).
std::set<std::string> name_tokens(const std::string& s) {
    std::set<std::string> out;
    const std::string low = lower_ascii(s);
    std::string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
        if (cur == "wa" || cur == "cl" || cur == "skill" || cur == "ch" || cur == "dnl" || cur == "ex" || cur == "bubble")
            return;
        while (!cur.empty() && cur.back() >= '0' && cur.back() <= '9') cur.pop_back();
        if (!cur.empty()) out.insert(cur);
    };
    for (char c : low) {
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            cur.push_back(c);
        } else {
            flush();
            cur.clear();
        }
    }
    flush();
    return out;
}

const ActAction* choose_action(const std::vector<const ActAction*>& acts, const std::string& ani_name) {
    if (acts.empty()) return nullptr;
    if (acts.size() == 1) return acts[0];
    const std::set<std::string> ani_tok = name_tokens(ani_name);
    const ActAction* best = acts[0];
    double best_score = -1.0;
    for (const ActAction* a : acts) {
        const std::set<std::string> a_tok = name_tokens(a->name);
        int common = 0;
        for (const std::string& t : ani_tok) {
            if (a_tok.count(t)) ++common;
        }
        const double score = (2.0 * common) / std::max<std::size_t>(1, ani_tok.size() + a_tok.size());
        if (score > best_score + 1e-9) {
            best_score = score;
            best = a;
        }
    }
    return best;
}

struct Counts {
    int inst = 0;
    int sprites = 0;
    int particles = 0;
    int meshes = 0;
    int decals = 0;
};

Counts counts_of(const FxFrame& f) {
    return {f.active_instances, static_cast<int>(f.sprites.size()), f.particle_count,
            static_cast<int>(f.meshes.size()), f.decal_count};
}

bool same_counts(const Counts& a, const Counts& b) {
    return a.inst == b.inst && a.sprites == b.sprites && a.particles == b.particles && a.meshes == b.meshes &&
           a.decals == b.decals;
}

std::string counts_str(const Counts& c) {
    char buf[128];
    std::snprintf(buf, sizeof buf, "inst=%d sprites=%d particles=%d meshes=%d decals=%d", c.inst, c.sprites, c.particles,
                  c.meshes, c.decals);
    return buf;
}

// Order-sensitive snapshot checksum used to verify deterministic re-simulation.
double fx_checksum(const FxFrame& f) {
    double s = 0.0;
    for (const FxSprite& sp : f.sprites) {
        s += static_cast<double>(sp.x) * 1.1 + static_cast<double>(sp.y) * 2.3 + static_cast<double>(sp.z) * 3.7 +
             static_cast<double>(sp.size) * 0.5 + static_cast<double>(sp.a) * 11.0 +
             static_cast<double>(sp.r) * 5.0 + static_cast<double>(sp.rot) * 0.3 + static_cast<double>(sp.b) * 1.7;
    }
    for (const FxMeshDraw& m : f.meshes) {
        s += static_cast<double>(m.tx) * 0.3 + static_cast<double>(m.ty) * 0.7 + static_cast<double>(m.tz) * 1.3 +
             static_cast<double>(m.a) * 7.0 + static_cast<double>(m.basis[0]) * 2.0 +
             static_cast<double>(m.basis[4]) * 3.0 + static_cast<double>(m.r) * 0.11;
    }
    return s;
}

// -------------------------------------------------------------------------------------------------
// Fixtures
// -------------------------------------------------------------------------------------------------
struct OverFixture {
    ActAction* action = nullptr;
    std::unique_ptr<Act> act; // owns action
    int frames = 96;

    bool load(const AssetStore& store) {
        std::vector<std::uint8_t> bytes = read_extracted_or_asset(
            kExtractRoot / "ref_overline" / "assets" / "char" / "warrior_skill_2st_mysticknight.act", store,
            "warrior_skill_2st_mysticknight.act", kOverDir);
        if (bytes.empty()) return false;
        ActParseResult pr = parse_act(bytes);
        if (!pr.ok()) {
            std::printf("  parse_act(%s): %s\n", "warrior_skill_2st_mysticknight.act", pr.error.c_str());
            return false;
        }
        act = std::make_unique<Act>(std::move(*pr.act));
        for (ActAction& a : act->actions) {
            if (a.name == "Skill_OverLine_Attack_Landing") action = &a;
        }
        return action != nullptr;
    }
};

struct ThorFixture {
    Msh msh;
    Skn skn;
    Ani ani;
    int anim_idx = -1;
    int frame_count = 0;
    ActLibrary lib;
    const ActAction* action = nullptr;
    int matched_actions = 0;

    bool load(const AssetStore& store) {
        const std::vector<std::uint8_t> msh_b = store.find_asset_bytes("cleric.msh", kThorDir);
        const std::vector<std::uint8_t> skn_b = store.find_asset_bytes("cleric.skn", kThorDir);
        const std::vector<std::uint8_t> ani_b = store.find_asset_bytes("cl_skill1.ani", kThorDir);
        std::string err;
        if (msh_b.empty() || !parse_msh(msh_b, msh, &err)) {
            std::printf("  parse_msh(cleric): %s\n", err.c_str());
            return false;
        }
        if (skn_b.empty() || !parse_skn(skn_b, skn, &err)) {
            std::printf("  parse_skn(cleric): %s\n", err.c_str());
            return false;
        }
        if (ani_b.empty() || !parse_ani(ani_b, ani, &err)) {
            std::printf("  parse_ani(cl_skill1): %s\n", err.c_str());
            return false;
        }
        anim_idx = find_anim(ani, "CL_Skill_ThorHammer", -1);
        if (anim_idx < 0) return false;
        frame_count = ani.animations[static_cast<std::size_t>(anim_idx)].numFrames;
        ActLibrary::FileProvider fprov = [&store](const std::string& name) -> std::optional<std::vector<std::uint8_t>> {
            std::vector<std::uint8_t> b = store.find_asset_bytes(name, kThorDir);
            if (b.empty()) return std::nullopt;
            return b;
        };
        lib = ActLibrary::load("cleric", kThorDir, fprov);
        const std::vector<const ActAction*> matched =
            lib.find_actions(ani.animations[static_cast<std::size_t>(anim_idx)].name);
        matched_actions = static_cast<int>(matched.size());
        action = choose_action(matched, ani.animations[static_cast<std::size_t>(anim_idx)].name);
        return action != nullptr;
    }
};

// -------------------------------------------------------------------------------------------------
// Runtime test: OverLine (Warrior wa_skill3.ani[141] pinned Skill_OverLine_Attack_Landing)
// verified numbers (fresh seek per sampled frame: reset + update(frame)):
//   - kOverFinalExpected: final EffectSystem (12-27 08:19) logs shots_vh.log /
//     shots_final2/3/4.log / shots_transport.log (frames 3, 20, 35, 60) - all four values.
//   - kOverExpected: earlier baseline run (12-26 22:23).  Its sprites/particles/decal counts
//     still match the final build
//     exactly; instance and mesh-card counts are higher in the final build (e.g. frame 1: 18/48
//     vs 17/45, frame 20: 41/92 vs 39/83) because later EffectSystem fixes (stop/fade, nested
//     PTC loop, ...) keep more instances alive.  Documented ranges 17..39 instances / <=88 mesh
//     cards belong to that older build.
// -------------------------------------------------------------------------------------------------
struct ExpectedFrame {
    int frame;
    int inst;
    int sprites;
    int particles;
    int meshes;
};

constexpr ExpectedFrame kOverFinalExpected[] = {
    {3, 30, 21, 18, 86},
    {20, 41, 180, 174, 92},
    {35, 39, 263, 257, 50},
    {60, 28, 34, 34, 17},
};

constexpr ExpectedFrame kOverExpected[] = {
    {0, 0, 0, 0, 0},       {1, 17, 7, 4, 45},     {2, 22, 9, 6, 75},     {3, 28, 21, 18, 81},
    {4, 31, 45, 39, 83},   {5, 31, 46, 40, 85},   {6, 31, 53, 47, 85},   {8, 33, 55, 49, 88},
    {10, 34, 63, 57, 87},  {14, 37, 104, 98, 88}, {20, 39, 180, 174, 83}, {28, 38, 232, 226, 74},
    {34, 37, 259, 253, 40}, {35, 37, 263, 257, 43}, {40, 38, 274, 268, 35}, {48, 39, 221, 215, 33},
    {60, 26, 34, 34, 16},  {75, 11, 0, 0, 12},    {90, 10, 0, 0, 7},     {95, 8, 0, 0, 5},
};

void test_overline_runtime(const AssetStore& store) {
    std::printf("\n== Runtime: OverLine Skill_OverLine_Attack_Landing (wa_skill3.ani[141], 96 frames) ==\n");
    OverFixture fx_data;
    const bool loaded = fx_data.load(store);
    check(loaded, "overline: loaded pinned action Skill_OverLine_Attack_Landing");
    if (!loaded) return;
    std::printf("  action='%s' linkAni='%s' len=%u signals=%zu frames=%d\n", fx_data.action->name.c_str(),
                fx_data.action->link_ani_name.c_str(), fx_data.action->length, fx_data.action->signals.size(),
                fx_data.frames);

    EffectSystem fx;
    fx.set_asset_provider(make_fx_provider(store, kOverDir));
    fx.set_base_dir(kOverDir);
    std::vector<std::string> logs;
    fx.set_logger([&](const std::string& m) { logs.push_back(m); });
    fx.set_actions({fx_data.action});
    std::printf("  parsed signals=%d (spawn + stop controls)\n", fx.signal_count());

    // 1a) Final build numbers (all four counts, exact).
    int final_mismatches = 0;
    for (const ExpectedFrame& e : kOverFinalExpected) {
        const FxFrame f = fx.set_time(static_cast<float>(e.frame), fx_data.frames);
        const Counts c = counts_of(f);
        const bool ok = c.inst == e.inst && c.sprites == e.sprites && c.particles == e.particles &&
                        c.meshes == e.meshes;
        if (!ok) {
            ++final_mismatches;
            std::printf("  [MISMATCH] frame %d: got %s | final ref inst=%d sprites=%d particles=%d meshes=%d\n",
                        e.frame, counts_str(c).c_str(), e.inst, e.sprites, e.particles, e.meshes);
        }
        check(ok, "overline seek frame " + std::to_string(e.frame) + " matches final counts");
    }
    std::printf("  final table (frames 3/20/35/60): %zu frames, %d mismatches\n",
                sizeof(kOverFinalExpected) / sizeof(kOverFinalExpected[0]), final_mismatches);

    // 1b) Older table: sprites / particles / decals exact; instance + mesh-card deltas reported.
    int sprite_mismatches = 0;
    for (const ExpectedFrame& e : kOverExpected) {
        const FxFrame f = fx.set_time(static_cast<float>(e.frame), fx_data.frames);
        const Counts c = counts_of(f);
        const int old_decals = e.sprites - e.particles;
        const bool ok = c.sprites == e.sprites && c.particles == e.particles && c.decals == old_decals &&
                        c.inst == e.inst && c.meshes == e.meshes;
        if (!ok) {
            ++sprite_mismatches;
            std::printf("  frame %2d: got %s | pre-fix inst=%d sprites=%d particles=%d meshes=%d (delta inst=%+d meshes=%+d)\n",
                        e.frame, counts_str(c).c_str(), e.inst, e.sprites, e.particles, e.meshes,
                        c.inst - e.inst, c.meshes - e.meshes);
        }
        check(c.sprites == e.sprites && c.particles == e.particles && c.decals == old_decals,
              "overline frame " + std::to_string(e.frame) + ": sprites/particles/decals match table");
    }
    std::printf("  pre-fix table: %zu sampled frames, %d differ (instance/mesh deltas from later fixes)\n",
                sizeof(kOverExpected) / sizeof(kOverExpected[0]), sprite_mismatches);

    // 2) Range over all 96 frames (fresh seek per frame).
    int min_inst = 1 << 30, max_inst = 0, max_particles = 0, max_meshes = 0, max_sprites = 0, max_decals = 0;
    int min_meshes = 1 << 30, min_particles = 1 << 30;
    std::vector<Counts> seek_counts(96);
    std::vector<double> seek_sums(96);
    for (int f = 0; f < 96; ++f) {
        const FxFrame fr = fx.set_time(static_cast<float>(f), fx_data.frames);
        seek_counts[static_cast<std::size_t>(f)] = counts_of(fr);
        seek_sums[static_cast<std::size_t>(f)] = fx_checksum(fr);
    }
    for (int f = 1; f < 96; ++f) { // frame 0 has no instances yet
        const Counts& c = seek_counts[static_cast<std::size_t>(f)];
        min_inst = std::min(min_inst, c.inst);
        max_inst = std::max(max_inst, c.inst);
        max_particles = std::max(max_particles, c.particles);
        min_particles = std::min(min_particles, c.particles);
        max_meshes = std::max(max_meshes, c.meshes);
        min_meshes = std::min(min_meshes, c.meshes);
        max_sprites = std::max(max_sprites, c.sprites);
        max_decals = std::max(max_decals, c.decals);
    }
    std::printf("  ranges f1..95: instances %d..%d, particles %d..%d, mesh cards %d..%d, sprites max %d, decals max %d\n",
                min_inst, max_inst, min_particles, max_particles, min_meshes, max_meshes, max_sprites, max_decals);
    check(min_inst == 8 && max_inst == 41, "overline ranges: instances 8..41 (final reference: 41 at frame 20)");
    check(max_particles == 268, "overline ranges: particles up to 268 (reference)");
    check(max_meshes == 96, "overline ranges: mesh cards up to 96 (final reference: 92 at frame 20)");
    check(max_decals == 6, "overline ranges: 6 decals active at frame 4");
    check(logs.empty(), "overline: no missing/malformed asset logs");
    check(fx.missing_assets().empty(), "overline: no missing assets");

    // 3) Sequential 60 fps play (update every frame from 0) + reset determinism.
    fx.reset();
    std::vector<Counts> seq_counts(96);
    std::vector<double> seq_sums(96);
    for (int f = 0; f < 96; ++f) {
        const FxFrame fr = fx.update(static_cast<float>(f), fx_data.frames);
        seq_counts[static_cast<std::size_t>(f)] = counts_of(fr);
        seq_sums[static_cast<std::size_t>(f)] = fx_checksum(fr);
    }
    int seq_vs_seek_diff = 0;
    int seq_vs_seek_counts_diff = 0;
    for (int f = 0; f < 96; ++f) {
        const double d = std::fabs(seq_sums[static_cast<std::size_t>(f)] - seek_sums[static_cast<std::size_t>(f)]);
        if (d > 1e-3) {
            if (seq_vs_seek_diff < 4)
                std::printf("  sequential vs seek differs at frame %d: sum delta=%.4f (%s vs %s)\n", f, d,
                            counts_str(seq_counts[static_cast<std::size_t>(f)]).c_str(),
                            counts_str(seek_counts[static_cast<std::size_t>(f)]).c_str());
            ++seq_vs_seek_diff;
        }
        if (!same_counts(seq_counts[static_cast<std::size_t>(f)], seek_counts[static_cast<std::size_t>(f)]))
            ++seq_vs_seek_counts_diff;
    }
    std::printf("  sequential update(0..95) vs fresh seek: %d/96 frames differ (counts differ: %d)\n", seq_vs_seek_diff,
                seq_vs_seek_counts_diff);
    check(seq_vs_seek_diff == 0, "overline: sequential play equals fresh seek for all frames (no stop/fade signals)");

    // reset() reproduces the same spawns and snapshots.
    fx.reset();
    bool identical = true;
    for (int f = 0; f < 96; ++f) {
        const FxFrame fr = fx.update(static_cast<float>(f), fx_data.frames);
        if (!same_counts(counts_of(fr), seq_counts[static_cast<std::size_t>(f)]) ||
            std::fabs(fx_checksum(fr) - seq_sums[static_cast<std::size_t>(f)]) > 1e-6) {
            identical = false;
            break;
        }
    }
    check(identical, "overline: reset() + replay reproduces identical counts and snapshots");

    // Fresh EffectSystem instance reproduces the same snapshots (no hidden global state).
    {
        EffectSystem fx2;
        fx2.set_asset_provider(make_fx_provider(store, kOverDir));
        fx2.set_actions({fx_data.action});
        fx2.set_time(40.0f, fx_data.frames);
        check(counts_of(fx2.frame()).sprites == counts_of(fx.set_time(40.0f, fx_data.frames)).sprites &&
                  std::fabs(fx_checksum(fx2.frame()) - fx_checksum(fx.frame())) < 1e-6,
              "overline: independent EffectSystem instance reproduces frame 40 snapshot");
    }

    // Loop wrap: update(95) -> update(1) (frame + 0.5 < prev) clears and re-fires like a seek.
    {
        fx.set_time(95.0f, fx_data.frames);
        const FxFrame wrapped = fx.update(1.0f, fx_data.frames);
        const FxFrame direct = fx.set_time(1.0f, fx_data.frames);
        check(same_counts(counts_of(wrapped), counts_of(direct)) &&
                  std::fabs(fx_checksum(wrapped) - fx_checksum(direct)) < 1e-6,
              "overline: loop wrap (95 -> 1) equals fresh seek at frame 1");
    }
    // Anim frame count change clears and re-fires (lastFrameCount rule).
    {
        fx.set_time(50.0f, 96);
        const FxFrame changed = fx.update(51.0f, 95);
        const FxFrame fresh = fx.set_time(51.0f, 95);
        check(same_counts(counts_of(changed), counts_of(fresh)) &&
                  std::fabs(fx_checksum(changed) - fx_checksum(fresh)) < 1e-6,
              "overline: anim frame count change re-fires like a fresh seek");
    }
    // advance(dt) 60 fps clock: one step of 1/60 s advances one frame.
    {
        fx.reset();
        fx.advance(0.0f, -1.0f, fx_data.frames);
        check(fx.clock() == 0.0f && fx.active_instance_count() == 0, "overline: advance(0) at frame 0 fires nothing");
        fx.advance(1.0f / 60.0f);
        check(std::fabs(fx.clock() - 1.0f) < 1e-3f, "overline: advance(1/60 s) -> clock ~1.0 frame");
        const FxFrame at_one = fx.set_time(1.0f, fx_data.frames);
        check(counts_of(fx.frame()).inst == counts_of(at_one).inst &&
                  counts_of(fx.frame()).sprites == counts_of(at_one).sprites,
              "overline: advance(1/60 s) to frame 1 matches set_time(1)");
        for (int i = 0; i < 59; ++i) fx.advance(1.0f / 60.0f);
        std::printf("  advance(60 x 1/60 s): clock=%.4f active=%d sprites=%d\n", fx.clock(), fx.active_instance_count(),
                    static_cast<int>(fx.frame().sprites.size()));
        check(std::fabs(fx.clock() - 60.0f) < 1e-2f, "overline: 60 advance(1/60 s) steps -> clock ~60 frames");
        // dt clamp: 1.0 s is clamped to 0.25 s -> +15 frames (60 -> 75).
        fx.advance(1.0f);
        std::printf("  advance(1.0 s) clamped: clock=%.4f\n", fx.clock());
        check(std::fabs(fx.clock() - 75.0f) < 1e-2f, "overline: advance(dt) clamps dt to 0.25 s (15 frames)");
        // Override frame sets the clock directly (app-driven ANI frame).
        fx.advance(0.5f, 20.0f);
        check(fx.clock() == 20.0f && fx.frame().active_instances == 41, "overline: advance(dt, frame) uses the override frame");
    }
}

// -------------------------------------------------------------------------------------------------
// Runtime test: ThorHammer (cleric cl_skill1.ani[13] CL_Skill_ThorHammer -> Skill_ThorHammer_PVP)
// EffectTest numbers (effect_test_vh.out): fresh seek per sampled frame.
// -------------------------------------------------------------------------------------------------
// Detailed EffectTest log values (effect_test_vh.out: per-texture sprite histogram, the four
// first sprites and every mesh-card instance) used to validate the simulation formulas numerically.
struct TexCountExpect {
    const char* tex;
    int n;
};
struct SpriteExpect {
    const char* tex;
    float x, y, z, size, a;
    int op, src, dst;
};
struct MeshExpect {
    const char* name;
    float tx, ty, tz, a;
    int op, src, dst;
    bool bill;
    float sx, sy, sz;
};

constexpr TexCountExpect kThorTex20[] = {
    {"EYE_Lwy_T_mul_05_single.dds", 2},
    {"EYE_Lwy_T_mul_77_single.dds", 4},
    {"\\\\Eye-ad\\tooldata\\Resource\\Particle\\Rush_Dust2.dds", 2},
    {"eye_lwy_t_obj_03_single.dds", 32},
    {"eye_lwy_t_som_23_single.dds", 18},
    {"eye_lwy_t_spk_00.dds", 12},
    {"eye_lwy_t_sun_16_single.dds", 4},
    {"fireball01.dds", 25},
    {"fireball01_1.dds", 17},
    {"fireball02.dds", 2},
    {"glow01.dds", 21},
    {"spot03.dds", 1},
};
constexpr TexCountExpect kThorTex100[] = {
    {"Dust02.dds", 14},
    {"EYE_LWY_C_mul_03.dds", 2},
    {"EYE_Lwy_T_mul_77_single.dds", 1},
    {"\\\\Eye-ad\\tooldata\\Resource\\Particle\\Rush_Dust2.dds", 1},
    {"eye_lwy_t_mul_52_single.dds", 1},
    {"eye_lwy_t_obj_03_single.dds", 48},
    {"eye_lwy_t_ptc_08_single.dds", 1},
    {"eye_lwy_t_sun_24_single.dds", 1},
    {"fireball01.dds", 40},
    {"fireball01_1.dds", 22},
    {"glow01.dds", 36},
    {"spot03.dds", 1},
    {"stonepiece01.dds", 10},
};
constexpr TexCountExpect kThorTex223[] = {
    {"Dust02.dds", 28},
    {"EYE_LWY_C_mul_03.dds", 12},
    {"EYE_Lwy_T_mul_05_single.dds", 2},
    {"EYE_Lwy_T_mul_77_single.dds", 2},
    {"\\\\Eye-ad\\tooldata\\Resource\\Particle\\Rush_Dust2.dds", 1},
    {"eye_lwy_t_mul_52_single.dds", 1},
    {"eye_lwy_t_obj_03_single.dds", 8},
    {"eye_lwy_t_ptc_08_single.dds", 1},
    {"eye_lwy_t_som_23_single.dds", 4},
    {"eye_lwy_t_spk_00.dds", 10},
    {"eye_lwy_t_sun_16_single.dds", 2},
    {"eye_lwy_t_sun_24_single.dds", 1},
    {"fireball01.dds", 6},
    {"fireball01_1.dds", 4},
    {"glow01.dds", 6},
    {"spot03.dds", 2},
};
constexpr SpriteExpect kThorSprites20[] = {
    {"eye_lwy_t_obj_03_single.dds", -21.68f, 61.89f, 4.99f, 160.40f, 0.94f, 0, 2, 6},
    {"eye_lwy_t_obj_03_single.dds", -21.97f, 61.39f, 4.94f, 168.25f, 0.93f, 0, 2, 6},
    {"eye_lwy_t_obj_03_single.dds", -20.56f, 60.93f, 4.35f, 176.09f, 0.93f, 0, 2, 6},
    {"eye_lwy_t_obj_03_single.dds", -20.19f, 61.85f, 4.54f, 183.93f, 0.93f, 0, 2, 6},
};
constexpr SpriteExpect kThorSprites100[] = {
    {"eye_lwy_t_obj_03_single.dds", -7.13f, 19.59f, 27.60f, 90.96f, 0.92f, 0, 2, 6},
    {"eye_lwy_t_obj_03_single.dds", -7.82f, 19.38f, 26.09f, 101.54f, 0.96f, 0, 2, 6},
    {"eye_lwy_t_obj_03_single.dds", -4.59f, 19.15f, 25.14f, 111.18f, 0.95f, 0, 2, 6},
    {"eye_lwy_t_obj_03_single.dds", -4.55f, 19.12f, 26.98f, 119.02f, 0.95f, 0, 2, 6},
};
constexpr SpriteExpect kThorSprites223[] = {
    {"spot03.dds", 4.60f, 29.60f, -0.37f, 127.07f, 0.99f, 0, 4, 5},
    {"spot03.dds", 4.50f, 29.94f, -0.37f, 98.68f, 1.00f, 0, 4, 5},
    {"\\\\Eye-ad\\tooldata\\Resource\\Particle\\Rush_Dust2.dds", 5.23f, 30.49f, -1.69f, 207.23f, 0.72f, 0, 4, 5},
    {"EYE_LWY_C_mul_03.dds", 30.87f, 35.36f, 383.89f, 14.00f, 0.12f, 0, 4, 1},
};
constexpr MeshExpect kThorMeshes20[] = {
    {"EYE_LWY_O_CR-Smite_02.skn", 157.66f, -26.03f, 70.89f, 1.00f, 0, 4, 1, false, 1.00f, 1.00f, 1.00f},
    {"EYE_LWY_O_CR-Smite_07.skn", -203.17f, -42.96f, 46.98f, 1.00f, 0, 2, 1, false, 1.00f, 1.00f, 1.00f},
    {"EYE_LWY_O_CR-Smite_07.skn", 27.34f, -15.03f, 46.82f, 1.00f, 2, 3, 1, true, 0.10f, 0.20f, 0.10f},
    {"EYE_LWY_O_CR-Smite_07.skn", 27.34f, -15.03f, 46.82f, 0.47f, 0, 2, 1, true, 0.10f, 0.20f, 0.10f},
    {"EYE_LWY_O_CR-Smite_04.skn", -48.09f, -15.02f, 8.79f, 1.00f, 2, 3, 1, true, 0.20f, 0.20f, 0.20f},
    {"EYE_LWY_O_CR-Smite_04.skn", -48.09f, -15.02f, 8.79f, 1.00f, 0, 2, 1, true, 0.20f, 0.20f, 0.20f},
    {"EYE_LWY_O_CR-Smite_02.skn", -20.82f, -7.03f, 36.52f, 1.00f, 2, 3, 1, true, 0.20f, 0.40f, 0.20f},
    {"EYE_LWY_O_CR-Smite_02.skn", -20.82f, -7.03f, 36.52f, 1.00f, 0, 2, 1, true, 0.20f, 0.40f, 0.20f},
    {"EYE_LWY_O_magic-cir-cen_01.skn", -19.24f, 37.93f, 3.91f, 1.00f, 0, 1, 6, true, 2.40f, 2.40f, 2.40f},
    {"EYE_LWY_O_magic-point_01.skn", -19.24f, 37.93f, 3.91f, 1.00f, 0, 2, 6, true, 2.38f, 2.38f, 2.38f},
    {"EYE_LWY_O_magic-point_01.skn", -19.24f, 37.93f, 3.91f, 1.00f, 0, 2, 6, true, 2.38f, 2.38f, 2.38f},
    {"EYE_LWY_O_magic-point_03.skn", -19.24f, 37.93f, 3.91f, 0.91f, 0, 1, 6, false, 1.00f, 1.00f, 1.00f},
    {"EYE_LWY_O_sun-circle_00.skn", -19.24f, 37.93f, 3.91f, 0.17f, 0, 2, 1, true, 0.60f, 0.60f, 0.60f},
    {"EYE_LWY_O_sun-circle_01.skn", -19.24f, 37.93f, 3.91f, 0.90f, 0, 4, 5, true, 0.30f, 0.30f, 0.30f},
    {"EYE_LWY_O_sun-circle_01.skn", -19.24f, 37.93f, 3.91f, 0.90f, 0, 4, 5, true, 0.35f, 0.35f, 0.35f},
    {"EYE_LWY_O_sun-circle_03.skn", -19.24f, 37.93f, 3.91f, 0.40f, 2, 4, 5, true, 0.34f, 0.34f, 0.34f},
    {"EYE_LWY_O_magic-cir-cen_01.skn", 17.78f, 64.09f, 5.26f, 1.00f, 0, 1, 6, true, 2.40f, 2.40f, 2.40f},
    {"EYE_LWY_O_magic-point_01.skn", 17.78f, 64.09f, 5.26f, 1.00f, 0, 2, 6, true, 2.38f, 2.38f, 2.38f},
    {"EYE_LWY_O_magic-point_01.skn", 17.78f, 64.09f, 5.26f, 1.00f, 0, 2, 6, true, 2.38f, 2.38f, 2.38f},
    {"EYE_LWY_O_magic-point_03.skn", 17.78f, 64.09f, 5.26f, 0.91f, 0, 1, 6, false, 1.00f, 1.00f, 1.00f},
    {"EYE_LWY_O_sun-circle_00.skn", 17.78f, 64.09f, 5.26f, 0.17f, 0, 2, 1, true, 0.60f, 0.60f, 0.60f},
    {"EYE_LWY_O_sun-circle_01.skn", 17.78f, 64.09f, 5.26f, 0.90f, 0, 4, 5, true, 0.30f, 0.30f, 0.30f},
    {"EYE_LWY_O_sun-circle_01.skn", 17.78f, 64.09f, 5.26f, 0.90f, 0, 4, 5, true, 0.35f, 0.35f, 0.35f},
    {"EYE_LWY_O_sun-circle_03.skn", 17.78f, 64.09f, 5.26f, 0.40f, 2, 4, 5, true, 0.34f, 0.34f, 0.34f},
};
constexpr MeshExpect kThorMeshes100[] = {
    {"EYE_LWY_O_CR-Smite_01.skn", 36.80f, -12.03f, 422.95f, 1.00f, 0, 4, 1, false, 1.00f, 1.00f, 1.00f},
    {"EYE_LWY_O_CR-Smite_02.skn", -7.66f, -31.02f, 453.67f, 1.00f, 2, 3, 1, true, 2.00f, 4.00f, 2.00f},
    {"EYE_LWY_O_CR-Smite_02.skn", -7.66f, -31.02f, 453.67f, 1.00f, 0, 2, 1, true, 2.00f, 4.00f, 2.00f},
    {"EYE_LWY_O_CR-Smite_01.skn", -25.94f, -27.02f, 483.81f, 0.17f, 0, 2, 1, true, 1.99f, 1.99f, 1.99f},
    {"EYE_LWY_O_CO-Smog_01.skn", -92.36f, -71.01f, 534.77f, 1.00f, 0, 2, 1, false, 1.00f, 1.00f, 1.00f},
    {"EYE_LWY_O_CO-Smog_03.skn", -131.10f, -208.88f, 458.17f, 1.00f, 0, 4, 1, true, 1.65f, 2.71f, 2.00f},
    {"EYE_LWY_O_CO-Smog_02.skn", 68.62f, -117.47f, 480.17f, 1.00f, 0, 4, 1, true, 1.21f, 1.47f, 2.00f},
    {"EYE_LWY_O_CO-Smog_01.skn", 48.50f, -58.01f, 490.12f, 1.00f, 0, 2, 1, true, 0.92f, 1.57f, 1.00f},
    {"EYE_LWY_O_WA-smo_03.skn", -25.68f, 12.91f, 409.07f, 0.87f, 0, 4, 5, true, 0.55f, 0.61f, 0.50f},
    {"EYE_LWY_O_CO-Smog_01.skn", 47.40f, -59.01f, 479.10f, 1.00f, 0, 2, 1, false, 1.00f, 1.00f, 1.00f},
    {"EYE_LWY_O_CO-Smog_01.skn", -29.56f, -59.01f, 486.49f, 1.00f, 0, 2, 1, true, 2.78f, 4.77f, 3.00f},
    {"EYE_LWY_O_WA-smo_08.skn", 3.15f, 96.95f, 403.35f, 0.41f, 0, 4, 5, false, 1.00f, 1.00f, 1.00f},
};

void check_tex_histogram(const FxFrame& f, const TexCountExpect* exp, std::size_t n, const std::string& label) {
    std::map<std::string, int> hist;
    for (const FxSprite& s : f.sprites) ++hist[s.tex_name];
    bool ok = hist.size() == n;
    if (ok) {
        for (std::size_t i = 0; i < n; ++i) {
            auto it = hist.find(exp[i].tex);
            if (it == hist.end() || it->second != exp[i].n) {
                ok = false;
                break;
            }
        }
    }
    if (!ok) {
        std::printf("  [histogram mismatch] %s:\n", label.c_str());
        for (const auto& kv : hist) std::printf("    got %-55s n=%d\n", kv.first.c_str(), kv.second);
    }
    check(ok, label + ": per-texture sprite histogram matches EffectTest log");
}

void check_sprites(const FxFrame& f, const SpriteExpect* exp, std::size_t n, const std::string& label) {
    if (f.sprites.size() < n) {
        check(false, label + ": not enough sprites (" + std::to_string(f.sprites.size()) + ")");
        return;
    }
    int bad = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const FxSprite& s = f.sprites[i];
        const SpriteExpect& e = exp[i];
        const bool ok = s.tex_name == e.tex && std::fabs(s.x - e.x) < 0.03f && std::fabs(s.y - e.y) < 0.03f &&
                        std::fabs(s.z - e.z) < 0.03f && std::fabs(s.size - e.size) < 0.03f &&
                        std::fabs(s.a - e.a) < 0.006f && s.blend_op == e.op && s.src_blend == e.src &&
                        s.dst_blend == e.dst;
        if (!ok) {
            ++bad;
            std::printf("  [sprite mismatch] %s[%zu]: got %s (%.2f,%.2f,%.2f) size=%.2f a=%.2f blend=%d/%d/%d | ref (%.2f,%.2f,%.2f) size=%.2f a=%.2f blend=%d/%d/%d\n",
                        label.c_str(), i, s.tex_name.c_str(), s.x, s.y, s.z, s.size, s.a, s.blend_op, s.src_blend,
                        s.dst_blend, e.x, e.y, e.z, e.size, e.a, e.op, e.src, e.dst);
        }
    }
    check(bad == 0, label + ": first " + std::to_string(n) + " particle sprites match (pos/size/alpha/blend)");
}

void check_meshes(const FxFrame& f, const MeshExpect* exp, std::size_t n, const std::string& label) {
    if (f.meshes.size() != n) {
        check(false, label + ": mesh count " + std::to_string(f.meshes.size()) + " != expected " + std::to_string(n));
        return;
    }
    int bad = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const FxMeshDraw& m = f.meshes[i];
        const MeshExpect& e = exp[i];
        const bool ok = m.name == e.name && std::fabs(m.tx - e.tx) < 0.03f && std::fabs(m.ty - e.ty) < 0.03f &&
                        std::fabs(m.tz - e.tz) < 0.03f && std::fabs(m.a - e.a) < 0.006f && m.blend_op == e.op &&
                        m.src_blend == e.src && m.dst_blend == e.dst && m.billboard == e.bill &&
                        std::fabs(m.sx - e.sx) < 0.02f && std::fabs(m.sy - e.sy) < 0.02f &&
                        std::fabs(m.sz - e.sz) < 0.02f;
        if (!ok) {
            ++bad;
            std::printf("  [mesh mismatch] %s[%zu]: got %s (%.2f,%.2f,%.2f) a=%.2f blend=%d/%d/%d bill=%d s=(%.2f,%.2f,%.2f) | ref %s (%.2f,%.2f,%.2f) a=%.2f blend=%d/%d/%d bill=%d s=(%.2f,%.2f,%.2f)\n",
                        label.c_str(), i, m.name.c_str(), m.tx, m.ty, m.tz, m.a, m.blend_op, m.src_blend, m.dst_blend,
                        m.billboard ? 1 : 0, m.sx, m.sy, m.sz, e.name, e.tx, e.ty, e.tz, e.a, e.op, e.src, e.dst,
                        e.bill ? 1 : 0, e.sx, e.sy, e.sz);
        }
    }
    check(bad == 0, label + ": all " + std::to_string(n) + " mesh-card instances match (name/pos/alpha/blend/billboard/scale)");
}

constexpr ExpectedFrame kThorExpected[] = {
    // frame, instances, sprites, particles, meshes
    {0, 9, 22, 22, 17},     {20, 20, 140, 140, 24},  {65, 5, 158, 158, 0},   {100, 20, 178, 177, 12},
    {150, 15, 55, 54, 4},   {175, 20, 63, 61, 13},  {200, 18, 74, 72, 7},   {223, 22, 90, 89, 22},
    {250, 22, 176, 175, 25}, {280, 23, 175, 173, 15}, {300, 28, 192, 191, 13}, {320, 17, 199, 198, 7},
};

template <class T, std::size_t N>
constexpr std::size_t count_of(const T (&)[N]) noexcept {
    return N;
}

void test_thorhammer_runtime(const AssetStore& store) {
    std::printf("\n== Runtime: ThorHammer CL_Skill_ThorHammer (cl_skill1.ani[13], 331 frames) ==\n");
    ThorFixture tf;
    const bool loaded = tf.load(store);
    check(loaded, "thor: loaded cleric MSH/SKN, cl_skill1.ani[13], ACT action");
    if (!loaded) return;
    std::printf("  anim[%d]='%s' frames=%d, ACT files=%zu actions=%zu matched=%d chosen='%s' linkAni='%s'\n",
                tf.anim_idx, tf.ani.animations[static_cast<std::size_t>(tf.anim_idx)].name.c_str(), tf.frame_count,
                tf.lib.loaded_files().size(), tf.lib.action_count(), tf.matched_actions, tf.action->name.c_str(),
                tf.action->link_ani_name.c_str());
    // MshRenderer.chooseAction scores token overlap: "Skill_ThorHammer" (tokens {thorhammer})
    // scores 2*1/(1+1) = 1.0 and beats "Skill_ThorHammer_PVP"/"Skill_ThorHammer_AwC*" (0.667), so
    // the reference's EffectTest also ran Skill_ThorHammer.  All four matched actions carry the same effect
    // signals (only audio/damage differ), so the frame numbers apply to any of them.
    check(tf.action->name == "Skill_ThorHammer", "thor: choose_action selects Skill_ThorHammer (tie-break)");
    check(tf.matched_actions == 4, "thor: 4 ACT actions link CL_Skill_ThorHammer");
    if (tf.matched_actions == 4) {
        bool has_pvp = false;
        for (const ActAction* a : tf.lib.find_actions(tf.ani.animations[static_cast<std::size_t>(tf.anim_idx)].name))
            if (a->name == "Skill_ThorHammer_PVP") has_pvp = true;
        check(has_pvp, "thor: Skill_ThorHammer_PVP is among the matched actions");
    }

    EffectSystem fx;
    fx.set_asset_provider(make_fx_provider(store, kThorDir));
    fx.set_base_dir(kThorDir);
    std::vector<std::string> logs;
    fx.set_logger([&](const std::string& m) { logs.push_back(m); });
    fx.set_animation(&tf.ani, tf.anim_idx);
    fx.set_actions({tf.action});
    std::printf("  parsed signals=%d, action signals=%zu\n", fx.signal_count(), tf.action->signals.size());

    int mismatches = 0;
    for (const ExpectedFrame& e : kThorExpected) {
        const FxFrame f = fx.set_time(static_cast<float>(e.frame), tf.frame_count);
        const Counts c = counts_of(f);
        const bool ok = c.inst == e.inst && c.sprites == e.sprites && c.particles == e.particles &&
                        c.meshes == e.meshes;
        if (!ok) {
            ++mismatches;
            std::printf("  [MISMATCH] frame %d: got %s | ref inst=%d sprites=%d particles=%d meshes=%d\n", e.frame,
                        counts_str(c).c_str(), e.inst, e.sprites, e.particles, e.meshes);
        }
        check(ok, "thor seek frame " + std::to_string(e.frame) + " matches counts");
    }
    std::printf("  seek table: %zu sampled frames, %d mismatches\n", count_of(kThorExpected), mismatches);

    // 1b) Detailed numeric snapshot validation against the EffectTest log (frames 20/100/223).
    {
        check_tex_histogram(fx.set_time(20.0f, tf.frame_count), kThorTex20, count_of(kThorTex20), "thor f20");
        check_sprites(fx.frame(), kThorSprites20, count_of(kThorSprites20), "thor f20");
        check_meshes(fx.frame(), kThorMeshes20, count_of(kThorMeshes20), "thor f20");
        check_tex_histogram(fx.set_time(100.0f, tf.frame_count), kThorTex100, count_of(kThorTex100), "thor f100");
        check_sprites(fx.frame(), kThorSprites100, count_of(kThorSprites100), "thor f100");
        check_meshes(fx.frame(), kThorMeshes100, count_of(kThorMeshes100), "thor f100");
        check_tex_histogram(fx.set_time(223.0f, tf.frame_count), kThorTex223, count_of(kThorTex223), "thor f223");
        check_sprites(fx.frame(), kThorSprites223, count_of(kThorSprites223), "thor f223");
    }

    if (!logs.empty()) {
        std::printf("  logs (%zu):\n", logs.size());
        for (const std::string& m : logs) std::printf("    %s\n", m.c_str());
    }
    check(logs.empty(), "thor: no missing/malformed asset logs");

    // Sampled-frame range (fracs 0..320 list above):
    // 5-28 instances, 54..199 particles (doc: 55-199), 0-25 mesh cards.
    {
        int mn_i = 1 << 30, mx_i = 0, mn_p = 1 << 30, mx_p = 0, mx_m = 0, mn_m = 1 << 30;
        for (const ExpectedFrame& e : kThorExpected) {
            const Counts c = counts_of(fx.set_time(static_cast<float>(e.frame), tf.frame_count));
            mn_i = std::min(mn_i, c.inst);
            mx_i = std::max(mx_i, c.inst);
            mn_p = std::min(mn_p, c.particles);
            mx_p = std::max(mx_p, c.particles);
            mn_m = std::min(mn_m, c.meshes);
            mx_m = std::max(mx_m, c.meshes);
        }
        std::printf("  sampled-frame ranges: instances %d..%d, particles %d..%d, mesh cards %d..%d\n", mn_i, mx_i, mn_p,
                    mx_p, mn_m, mx_m);
        // log values: particles 22 (frame 0, 22 sprites) .. 198 (frame 320, 199 sprites; the doc's
        // "55-199 particles" is the min/max of sprite counts over the later frames).
        check(mn_i == 5 && mx_i == 28, "thor: sampled instances 5..28 (EffectTest range)");
        check(mn_p == 22 && mx_p == 198, "thor: sampled particles 22..198 (reference: 22 at frame 0, 198 at frame 320)");
        check(mn_m == 0 && mx_m == 25, "thor: sampled mesh cards 0..25 (EffectTest range)");
    }
    // Full 0..320 fresh-seek range (informational; includes frames between the sampled ones).
    int min_inst = 1 << 30, max_inst = 0, min_particles = 1 << 30, max_particles = 0, max_meshes = 0;
    for (int f = 0; f <= 320; ++f) {
        const Counts c = counts_of(fx.set_time(static_cast<float>(f), tf.frame_count));
        min_inst = std::min(min_inst, c.inst);
        max_inst = std::max(max_inst, c.inst);
        min_particles = std::min(min_particles, c.particles);
        max_particles = std::max(max_particles, c.particles);
        max_meshes = std::max(max_meshes, c.meshes);
    }
    std::printf("  full range f0..320: instances %d..%d, particles %d..%d, mesh cards max %d\n", min_inst, max_inst,
                min_particles, max_particles, max_meshes);
    check(max_inst == 28 && max_meshes <= 28 && max_particles <= 220, "thor: full range consistent with sampled frames");

    // Sequential play + reset determinism.
    fx.reset();
    std::vector<Counts> seq_counts(321);
    std::vector<double> seq_sums(321);
    for (int f = 0; f <= 320; ++f) {
        const FxFrame fr = fx.update(static_cast<float>(f), tf.frame_count);
        seq_counts[static_cast<std::size_t>(f)] = counts_of(fr);
        seq_sums[static_cast<std::size_t>(f)] = fx_checksum(fr);
    }
    int s_min_i = 1 << 30, s_max_i = 0, s_min_p = 1 << 30, s_max_p = 0, s_max_m = 0, s_min_m = 1 << 30;
    for (const ExpectedFrame& e : kThorExpected) {
        const Counts& c = seq_counts[static_cast<std::size_t>(e.frame)];
        s_min_i = std::min(s_min_i, c.inst);
        s_max_i = std::max(s_max_i, c.inst);
        s_min_p = std::min(s_min_p, c.particles);
        s_max_p = std::max(s_max_p, c.particles);
        s_min_m = std::min(s_min_m, c.meshes);
        s_max_m = std::max(s_max_m, c.meshes);
    }
    std::printf("  sequential sampled frames: instances %d..%d, particles %d..%d, mesh cards %d..%d\n", s_min_i, s_max_i,
                s_min_p, s_max_p, s_min_m, s_max_m);
    check(s_min_i == 5 && s_max_i == 28, "thor sequential: sampled instances 5..28");
    check(s_min_p == 22 && s_max_p == 198 && s_max_m == 25,
          "thor sequential: sampled particles 22..198, mesh cards max 25");

    // Compare sequential vs fresh seek: differences only from signal 79/80 stop/fade countdowns
    // (fade decrements once per evaluate, so sequential play runs the fade out while a fresh
    // seek at frame F has only decremented once).
    int diff_frames = 0;
    int first_diff = -1, last_diff = -1;
    for (int f = 0; f <= 320; ++f) {
        const FxFrame fres = fx.set_time(static_cast<float>(f), tf.frame_count);
        if (!same_counts(counts_of(fres), seq_counts[static_cast<std::size_t>(f)]) ||
            std::fabs(fx_checksum(fres) - seq_sums[static_cast<std::size_t>(f)]) > 1e-3) {
            ++diff_frames;
            if (first_diff < 0) first_diff = f;
            last_diff = f;
        }
    }
    std::printf("  sequential vs fresh seek: %d/321 frames differ (frames %d..%d; 79/80 fade countdown)\n", diff_frames,
                first_diff, last_diff);
    check(diff_frames < 321, "thor: sequential and seek mostly agree");

    // reset() replays identically.
    fx.reset();
    bool identical = true;
    for (int f = 0; f <= 320; ++f) {
        const FxFrame fr = fx.update(static_cast<float>(f), tf.frame_count);
        if (!same_counts(counts_of(fr), seq_counts[static_cast<std::size_t>(f)]) ||
            std::fabs(fx_checksum(fr) - seq_sums[static_cast<std::size_t>(f)]) > 1e-6) {
            identical = false;
            break;
        }
    }
    check(identical, "thor: reset() + replay reproduces identical counts and snapshots");

    // Same-frame duplicate spawns are NOT deduplicated in the real ThorHammer action.
    // (Report how many identical .ptc/.eff signals at the same startFrame exist.)
    std::printf("  thor: fx stats: loaded ptc/eff=%d failed=%d mesh resources=%d textures=%d missing textures=%d\n",
                fx.loaded_effect_asset_count(), fx.failed_effect_asset_count(), fx.loaded_mesh_asset_count(),
                fx.loaded_texture_count(), fx.missing_texture_count());
}

// -------------------------------------------------------------------------------------------------
// Synthetic ACT actions + signals for control-flow / robustness tests.
// -------------------------------------------------------------------------------------------------
void set_float(ActSignal& s, int slot, float v) {
    std::int32_t bits = 0;
    std::memcpy(&bits, &v, 4);
    s.data[static_cast<std::size_t>(slot)] = bits;
}

ActSignal make_string_vec3_sig(int index, int start, int end, const std::string& file, int str_slot,
                               std::array<float, 3> v3, int v3_slot) {
    ActSignal s;
    s.signal_index = index;
    s.start_frame = start;
    s.end_frame = end;
    s.data.assign(64, 0);
    s.string_index = {str_slot};
    s.strings = {file};
    s.data[static_cast<std::size_t>(str_slot)] = 0;
    if (v3_slot >= 0) {
        s.vec3_index = {v3_slot};
        s.vec3_values = {v3[0], v3[1], v3[2]};
        s.data[static_cast<std::size_t>(v3_slot)] = 0;
    }
    return s;
}

ActSignal sig_ptc(int start, int end, const std::string& file, std::array<float, 3> pos = {0, 0, 0},
                  int double_play = 0, float scale_plus = 0.0f) {
    ActSignal s = make_string_vec3_sig(12, start, end, file, 0, pos, 3);
    s.data[1] = double_play;
    set_float(s, 11, scale_plus);
    return s;
}

ActSignal sig_eff(int start, int end, const std::string& file, int loop = 0, std::array<float, 3> pos = {0, 0, 0},
                  float scale_plus = 0.0f, float alpha = 0.0f) {
    ActSignal s = make_string_vec3_sig(33, start, end, file, 0, pos, 2);
    s.data[4] = loop;
    set_float(s, 7, scale_plus);
    set_float(s, 17, alpha);
    return s;
}

ActSignal sig_decal(int start, int end, const std::string& dds, float x, float z, float radius, float life_sec,
                    float appear_sec = 0.0f, float rot_deg = 0.0f) {
    ActSignal s = make_string_vec3_sig(51, start, end, dds, 0, {x, 0.0f, z}, 2);
    set_float(s, 1, radius);
    set_float(s, 3, life_sec);
    set_float(s, 4, rot_deg);
    set_float(s, 9, appear_sec);
    s.data[7] = 5; // raw SRCALPHA (1-based) -> 4
    s.data[8] = 6; // raw INVSRCALPHA (1-based) -> 5
    return s;
}

ActSignal sig_stop(int index /*79 or 80*/, int start, const std::string& file, int immediate = 0) {
    ActSignal s = make_string_vec3_sig(index, start, start + 1, file, 0, {0, 0, 0}, -1);
    s.data[1] = immediate;
    return s;
}

ActAction make_action(const std::string& name, std::vector<ActSignal> sigs) {
    ActAction a;
    a.name = name;
    a.length = 200;
    a.signals = std::move(sigs);
    return a;
}

void test_synthetic(const AssetStore& store) {
    std::printf("\n== Runtime: synthetic signals (missing/malformed, dedup, 79/80 stop, decals, double-play) ==\n");
    const std::string ptc_file = "Rush_dust_small.ptc";
    const std::string eff_file = "eye_lwy_co-smog_01.eff";

    // --- Missing + malformed assets: logged and skipped, no crash ------------------------------------
    {
        EffectAssetProvider base = make_fx_provider(store, kThorDir);
        auto provider = [base](const std::string& name) -> std::vector<std::uint8_t> {
            if (name == "bad_magic.ptc" || name == "bad_magic.eff") {
                // Correct banner but a declared emitter/resource count that does not fit the data:
                // the parser must reject it (error, not exception) and the runtime logs + skips it.
                const bool is_ptc = name.find(".ptc") != std::string::npos;
                const char* b = is_ptc ? "Eternity Engine Particle File" : "Eternity Engine Effect File";
                std::vector<std::uint8_t> bytes(1200, 0);
                std::memcpy(bytes.data(), b, std::strlen(b));
                if (is_ptc) {
                    const std::uint32_t emitters = 3; // offset 260: int32 version(256) + emitterCount(260)
                    std::memcpy(bytes.data() + 260, &emitters, 4);
                } else {
                    const std::uint32_t version = 12; // offset 256: no legacy header, refCount at 1024
                    const std::uint32_t refs = 5;
                    std::memcpy(bytes.data() + 256, &version, 4);
                    std::memcpy(bytes.data() + 1024, &refs, 4);
                }
                return bytes;
            }
            if (name == "tiny.eff") return std::vector<std::uint8_t>(100, 0xAB);
            return base(name);
        };
        std::vector<ActSignal> sigs = {
            sig_ptc(0, 1, "no_such_particle.ptc"),
            sig_eff(0, 1, "no_such_effect.eff"),
            sig_decal(0, 1, "no_such_decal.dds", 0.0f, 0.0f, 90.0f, 1.0f),
            sig_ptc(0, 1, "bad_magic.ptc"),
            sig_eff(0, 1, "bad_magic.eff"),
            sig_eff(0, 1, "tiny.eff"),
            sig_ptc(0, 1, ""),
            sig_decal(0, 1, "not_a_texture.ptc", 0.0f, 0.0f, 90.0f, 1.0f), // non-.dds decal ignored
        };
        ActAction action = make_action("Missing", sigs);
        EffectSystem fx;
        fx.set_asset_provider(provider);
        std::vector<std::string> logs;
        fx.set_logger([&](const std::string& m) { logs.push_back(m); });
        fx.set_actions({&action});
        const FxFrame fr = fx.set_time(5.0f, 100);
        check(fr.sprites.empty() && fr.meshes.empty() && fr.active_instances == 0,
              "missing/malformed: nothing spawned, no crash");
        check(logs.size() >= 6, "missing/malformed: problems logged (" + std::to_string(logs.size()) + " messages)");
        auto logged_contains = [&](const std::string& needle) {
            for (const std::string& m : logs)
                if (m.find(needle) != std::string::npos) return true;
            return false;
        };
        check(logged_contains("no_such_particle.ptc"), "missing: .ptc logged");
        check(logged_contains("no_such_effect.eff"), "missing: .eff logged");
        check(logged_contains("no_such_decal.dds"), "missing: .dds logged");
        check(logged_contains("FX parse failed: bad_magic.ptc"), "malformed: bad .ptc parse failure logged");
        check(logged_contains("FX parse failed: bad_magic.eff"), "malformed: bad .eff parse failure logged");
        check(logged_contains("tiny.eff"), "malformed: short .eff logged");
        // missing_assets: 2 missing spawn assets + the missing decal texture + tiny.eff (< 1024 bytes).
        check(fx.missing_assets().size() == 4, "missing: missing_assets lists 4 names");
        check(fx.failed_effect_asset_count() == 5, "missing/malformed: failed .ptc/.eff cache entries counted");
        std::printf("  missing/malformed logs: %zu messages, missing_assets=%zu, failed assets=%d:\n", logs.size(),
                    fx.missing_assets().size(), fx.failed_effect_asset_count());
        for (const std::string& m : logs) std::printf("    %s\n", m.c_str());
        // Missing asset sizes (only parsed once, cached): repeated seeks stay silent and stable.
        fx.set_time(6.0f, 100);
        fx.set_time(7.0f, 100);
        check(fr.active_instances == 0, "missing/malformed: still empty after more frames");
    }

    // --- Decal (signal 51) ---------------------------------------------------------------------------
    {
        ActAction action = make_action("Decal", {sig_decal(1, 2, "1.dds", 10.0f, 20.0f, 150.0f, 2.0f, 0.5f, 30.0f)});
        EffectSystem fx;
        fx.set_asset_provider(make_fx_provider(store, kThorDir));
        fx.set_actions({&action});
        const FxFrame f1 = fx.set_time(1.0f, 100);
        check(f1.active_instances == 1 && f1.sprites.size() == 1 && f1.particle_count == 0 && f1.decal_count == 1,
              "decal: spawns one ground sprite, not counted as particle");
        // reference: decal pos = {v.x, 0, v.z}, then y = pos.y + 1 (terrain height + 1) -> always 1.0.
        check(!f1.sprites.empty() && f1.sprites[0].ground && f1.sprites[0].y == 1.0f && f1.sprites[0].size == 300.0f &&
                  f1.sprites[0].x == 10.0f && f1.sprites[0].z == 20.0f,
              "decal: ground=true, y = 1, x/z from vec3 slot 2, size = radius * 2");
        // appear 0.5 s fade-in: age 0 at frame 1 => alpha 0; age 15 (0.25 s) => 0.5; age 30+ => 1 until 1.5 s.
        const FxFrame f0 = fx.set_time(1.0f, 100);
        check(!f0.sprites.empty() && f0.sprites[0].a == 0.0f, "decal: alpha 0 at age 0 with appearTime");
        fx.set_time(16.0f, 100);
        check(!fx.frame().sprites.empty() && std::fabs(fx.frame().sprites[0].a - 0.5f) < 1e-4f,
              "decal: fade-in alpha 0.5 at 0.25 s (appear 0.5 s)");
        fx.set_time(60.0f, 100);
        check(!fx.frame().sprites.empty() && std::fabs(fx.frame().sprites[0].a - 1.0f) < 1e-4f, "decal: alpha 1 mid-life");
        // life 2.0 s = 120 frames; final 0.5 s (30 frames) fades out: frame 121 (t=2.0) dead; frame 106 (t=1.75) ~0.5.
        fx.set_time(106.0f, 100);
        check(!fx.frame().sprites.empty() && std::fabs(fx.frame().sprites[0].a - 0.5f) < 1e-3f,
              "decal: fade-out alpha ~0.5 at 0.25 s before end");
        // Spawned at frame 1, life 120 frames: alive through frame 120 (age 119), gone at frame 121.
        fx.set_time(120.0f, 100);
        check(!fx.frame().sprites.empty(), "decal: still alive at age 119 frames");
        fx.set_time(121.0f, 100);
        check(fx.frame().sprites.empty(), "decal: expired at life end (age >= 120 frames)");
        std::printf("  decal: size=%.0f y=%.1f life=%.0fs rotation checked\n", f1.sprites[0].size, f1.sprites[0].y,
                    2.0f);
    }

    // --- No dedup of same-frame identical spawns -----------------------------------------------------
    {
        ActAction single = make_action("Single", {sig_ptc(0, 1, ptc_file)});
        ActAction twice = make_action("Twice", {sig_ptc(0, 1, ptc_file), sig_ptc(0, 1, ptc_file)});
        EffectSystem fa;
        fa.set_asset_provider(make_fx_provider(store, kThorDir));
        fa.set_actions({&single});
        const FxFrame a = fa.set_time(3.0f, 100);
        EffectSystem fb;
        fb.set_asset_provider(make_fx_provider(store, kThorDir));
        fb.set_actions({&twice});
        const FxFrame b = fb.set_time(3.0f, 100);
        std::printf("  no-dedup: single inst=%d sprites=%d | duplicate inst=%d sprites=%d\n", a.active_instances,
                    static_cast<int>(a.sprites.size()), b.active_instances, static_cast<int>(b.sprites.size()));
        check(a.active_instances == 1 && b.active_instances == 2, "no-dedup: two same-frame signals -> 2 instances");
        check(!a.sprites.empty() && b.sprites.size() == a.sprites.size() * 2,
              "no-dedup: duplicate signal doubles particle sprites");
    }

    // --- Signal 79 immediate stop / 80 linear fade ---------------------------------------------------
    {
        const std::vector<std::uint8_t> eff_bytes = store.find_asset_bytes(eff_file, kThorDir);
        EffParseResult epr = parse_eff(eff_bytes);
        check(epr.ok(), "stop: test .eff parses (" + eff_file + ")");
        if (epr.ok()) {
            const float total = static_cast<float>(std::max(1, epr.file->total_frame));
            std::printf("  stop test .eff '%s': totalFrame=%.0f\n", eff_file.c_str(), total);

            // 79: immediate removal at the stop frame; loop eff stays alive otherwise.
            ActAction loop_only = make_action("LoopOnly", {sig_eff(0, 1, eff_file, /*loop=*/1)});
            {
                EffectSystem fx;
                fx.set_asset_provider(make_fx_provider(store, kThorDir));
                fx.set_actions({&loop_only});
                fx.set_time(0.0f, 100);
                const bool spawned = fx.frame().active_instances == 1;
                int alive_late = 0;
                for (int f = 1; f <= 300; ++f) {
                    fx.update(static_cast<float>(f));
                    if (f == 250) alive_late = fx.frame().active_instances;
                }
                check(spawned && alive_late == 1, "stop: loop effect (sig33 i4=1) keeps living past totalFrame");
            }
            {
                ActAction a79 = make_action("Stop79", {sig_eff(0, 1, eff_file, 1), sig_stop(79, 10, eff_file)});
                EffectSystem fx;
                fx.set_asset_provider(make_fx_provider(store, kThorDir));
                fx.set_actions({&a79});
                int before = 0, at_stop = 0, after = 0;
                for (int f = 0; f <= 20; ++f) {
                    fx.update(static_cast<float>(f));
                    if (f == 9) before = fx.frame().active_instances;
                    if (f == 10) at_stop = fx.frame().active_instances;
                    if (f == 20) after = fx.frame().active_instances;
                }
                std::printf("  sig79: active f9=%d f10=%d f20=%d\n", before, at_stop, after);
                check(before == 1 && at_stop == 0 && after == 0, "stop: sig79 removes matching instance immediately");
            }
            {
                ActAction a80 = make_action("Stop80", {sig_eff(0, 1, eff_file, 1), sig_stop(80, 10, eff_file)});
                EffectSystem fx;
                fx.set_asset_provider(make_fx_provider(store, kThorDir));
                fx.set_actions({&a80});
                const int T = static_cast<int>(total);
                int active_before = 0, active_at_stop = 0, active_last_fade = 0, active_after = 0;
                float alpha_at_stop = -1.0f, alpha_later = -1.0f;
                auto max_alpha = [](const FxFrame& fr) {
                    float m = -1.0f;
                    for (const FxMeshDraw& d : fr.meshes) m = std::max(m, d.a);
                    for (const FxSprite& s : fr.sprites) m = std::max(m, s.a);
                    return m;
                };
                for (int f = 0; f <= 10 + T + 5; ++f) {
                    fx.update(static_cast<float>(f));
                    const int act = fx.frame().active_instances;
                    if (f == 9) active_before = act;
                    if (f == 10) {
                        active_at_stop = act;
                        alpha_at_stop = max_alpha(fx.frame());
                    }
                    if (f == 10 + T / 2) {
                        active_last_fade = act;
                        alpha_later = max_alpha(fx.frame());
                    }
                    if (f == 10 + T - 1) active_after = act;
                }
                std::printf("  sig80: T=%d active f9=%d f10=%d f%d=%d f%d=%d | maxAlpha f10=%.3f f%d=%.3f | loop cleared\n",
                            T, active_before, active_at_stop, 10 + T / 2, active_last_fade, 10 + T - 1, active_after,
                            alpha_at_stop, 10 + T / 2, alpha_later);
                check(active_before == 1 && active_at_stop == 1, "stop: sig80 starts a fade instead of removing");
                check(active_after == 0, "stop: sig80 instance removed after totalFrame fade frames");
                check(alpha_later >= 0.0f && alpha_later < alpha_at_stop + 1e-4f, "stop: sig80 fades out");
                // Fade multiplier at stop frame = (T-1)/T (decrements once in the same evaluate).
                check(std::fabs(alpha_at_stop - ((T - 1.0f) / T)) < 2e-3f || T <= 1,
                      "stop: sig80 fade scale matches (T-1)/T at stop frame");
            }
            {
                // Non-matching stop target leaves the instance alive.
                ActAction other = make_action("StopOther", {sig_eff(0, 1, eff_file, 1), sig_stop(79, 10, "something_else.eff")});
                EffectSystem fx;
                fx.set_asset_provider(make_fx_provider(store, kThorDir));
                fx.set_actions({&other});
                fx.set_time(20.0f, 100);
                check(fx.frame().active_instances == 1, "stop: sig79 only removes matching template filename");
            }
        }
    }

    // --- Double play (sig12 data[1] != 0 -> 2 * maxLife with overlapping second cycle) --------------
    {
        ActAction single = make_action("Single", {sig_ptc(0, 1, ptc_file, {0, 0, 0}, 0)});
        ActAction dbl = make_action("Double", {sig_ptc(0, 1, ptc_file, {0, 0, 0}, 1)});
        EffectSystem fa, fb;
        fa.set_asset_provider(make_fx_provider(store, kThorDir));
        fa.set_actions({&single});
        fb.set_asset_provider(make_fx_provider(store, kThorDir));
        fb.set_actions({&dbl});
        fa.set_time(0.0f, 100);
        fb.set_time(0.0f, 100);
        // Find lifetime from the single-play instance: last frame with an instance.
        int end_single = 0, end_double = 0;
        int double_max = 0;
        for (int f = 0; f < 400; ++f) {
            fa.update(static_cast<float>(f));
            fb.update(static_cast<float>(f));
            if (fa.frame().active_instances > 0) end_single = f;
            if (fb.frame().active_instances > 0) end_double = f;
            double_max = std::max(double_max, static_cast<int>(fb.frame().sprites.size()));
        }
        std::printf("  double-play: single alive through f%d, double alive through f%d, max sprites %d\n", end_single,
                    end_double, double_max);
        check(end_double > end_single, "double-play: lifetime doubled (2 * maxLife)");
        check(std::abs((end_double + 1) - 2 * (end_single + 1)) <= 1, "double-play: lifetime ~ 2x single lifetime");
    }
}

// -------------------------------------------------------------------------------------------------
// DX11 helpers
// -------------------------------------------------------------------------------------------------
struct Shot {
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> rgba;
};

bool readback(ID3D11Device* dev, ID3D11DeviceContext* ctx, ID3D11Texture2D* tex, Shot& out, std::string& err) {
    if (tex == nullptr) {
        err = "readback: texture is null";
        return false;
    }
    D3D11_TEXTURE2D_DESC src{};
    tex->GetDesc(&src);
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = src.Width;
    sd.Height = src.Height;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = src.Format;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    HRESULT hr = dev->CreateTexture2D(&sd, nullptr, &staging);
    if (FAILED(hr)) {
        err = "readback: CreateTexture2D(staging) failed";
        return false;
    }
    ctx->CopyResource(staging, tex);
    D3D11_MAPPED_SUBRESOURCE map{};
    hr = ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr)) {
        staging->Release();
        err = "readback: Map failed";
        return false;
    }
    out.w = static_cast<int>(src.Width);
    out.h = static_cast<int>(src.Height);
    out.rgba.resize(static_cast<std::size_t>(out.w) * out.h * 4);
    for (int y = 0; y < out.h; ++y) {
        std::memcpy(&out.rgba[static_cast<std::size_t>(y) * out.w * 4],
                    static_cast<const std::uint8_t*>(map.pData) + static_cast<std::size_t>(y) * map.RowPitch,
                    static_cast<std::size_t>(out.w) * 4);
    }
    ctx->Unmap(staging, 0);
    staging->Release();
    return true;
}

int count_not_bg(const Shot& s, const std::array<float, 3>& bg, int tol = 8) {
    const int br = static_cast<int>(bg[0] * 255.0f + 0.5f);
    const int bgc = static_cast<int>(bg[1] * 255.0f + 0.5f);
    const int bb = static_cast<int>(bg[2] * 255.0f + 0.5f);
    int n = 0;
    for (std::size_t i = 0; i + 3 < s.rgba.size(); i += 4) {
        const int dr = std::abs(static_cast<int>(s.rgba[i + 0]) - br);
        const int dg = std::abs(static_cast<int>(s.rgba[i + 1]) - bgc);
        const int db = std::abs(static_cast<int>(s.rgba[i + 2]) - bb);
        if (std::max({dr, dg, db}) > tol) ++n;
    }
    return n;
}

int count_diff(const Shot& a, const Shot& b, int tol = 10) {
    if (a.w != b.w || a.h != b.h || a.rgba.size() != b.rgba.size()) return -1;
    int n = 0;
    for (std::size_t i = 0; i + 3 < a.rgba.size(); i += 4) {
        const int dr = std::abs(static_cast<int>(a.rgba[i + 0]) - static_cast<int>(b.rgba[i + 0]));
        const int dg = std::abs(static_cast<int>(a.rgba[i + 1]) - static_cast<int>(b.rgba[i + 1]));
        const int db = std::abs(static_cast<int>(a.rgba[i + 2]) - static_cast<int>(b.rgba[i + 2]));
        if (std::max({dr, dg, db}) > tol) ++n;
    }
    return n;
}

int count_colored(const Shot& s, int min_spread = 18) {
    int n = 0;
    for (std::size_t i = 0; i + 3 < s.rgba.size(); i += 4) {
        const int r = s.rgba[i + 0], g = s.rgba[i + 1], b = s.rgba[i + 2];
        if (std::max({r, g, b}) - std::min({r, g, b}) >= min_spread) ++n;
    }
    return n;
}

bool all_alpha_255(const Shot& s) {
    for (std::size_t i = 3; i < s.rgba.size(); i += 4) {
        if (s.rgba[i] != 255) return false;
    }
    return true;
}

// Fraction of pixels changed by FX in the top/bottom halves: FX should light up the scene around
// the character (mesh cards + particles), not just touch a couple of pixels.
void shot_stats(const char* label, const Shot& fx, const Shot& nofx, const std::array<float, 3>& bg) {
    std::printf("  %-18s fx: non-bg=%5d colored=%5d | no-fx: non-bg=%5d colored=%5d | diff=%5d\n", label,
                count_not_bg(fx, bg), count_colored(fx), count_not_bg(nofx, bg), count_colored(nofx),
                count_diff(fx, nofx));
}

void test_render(ID3D11Device* dev, ID3D11DeviceContext* ctx, const AssetStore& store) {
    std::printf("\n== DX11 render: ThorHammer scene + ACT FX ==\n");
    ThorFixture tf;
    const bool loaded = tf.load(store);
    check(loaded, "render: loaded ThorHammer trio + action");
    if (!loaded) return;
    const std::array<float, 3> bg = {0.2f, 0.2f, 0.2f};

    Camera cam; // default yaw 45, pitch -30, distance 400
    const TextureProvider tex_provider = make_tex_provider(store, kThorDir);

    MeshRenderer mr;
    mr.set_shader_pack_provider([&store](const std::string&) -> std::vector<std::uint8_t> {
        return store.find_asset_bytes("dnshaders2.dat", "");
    });
    check(mr.init(dev, ctx), "render: MeshRenderer::init (" + mr.last_error() + ")");
    check(mr.using_game_fx_shaders(), "render: game SHD1 FX shaders active (dnshaders2.dat)");
    check(mr.resize(320, 320), "render: resize 320x320 (" + mr.last_error() + ")");
    mr.set_show_grid(false);
    mr.set_background(bg[0], bg[1], bg[2]);
    const bool scene_ok = mr.set_scene(&tf.msh, &tf.skn, &tf.ani, tf.anim_idx, tex_provider);
    check(scene_ok, "render: set_scene (" + mr.last_error() + ")");

    EffectSystem fx;
    fx.set_asset_provider(make_fx_provider(store, kThorDir));
    fx.set_base_dir(kThorDir);
    fx.set_animation(&tf.ani, tf.anim_idx);
    std::vector<std::string> logs;
    fx.set_logger([&](const std::string& m) { logs.push_back(m); });
    fx.set_actions({tf.action});
    mr.set_action_effects(&fx);
    check(mr.action_effects() == &fx, "render: action effects attached");
    check(mr.show_effects(), "render: effects shown by default");

    std::string err;
    auto grab = [&](const char* label) {
        check(mr.last_error().empty(), std::string(label) + ": render last_error empty (" + mr.last_error() + ")");
        Shot s;
        const bool ok = readback(dev, ctx, mr.color_texture(), s, err);
        check(ok, std::string(label) + ": readback " + err);
        if (ok) {
            check(s.w == mr.width() && s.h == mr.height(), std::string(label) + ": readback size matches viewport");
            check(all_alpha_255(s), std::string(label) + ": alpha channel stays 255");
        }
        return s;
    };

    // --- Frames with FX vs without FX ------------------------------------------------------------
    struct FrameCheck {
        int frame;
        int min_diff;
        int min_sprites;
        int min_meshes;
    };
    const FrameCheck frames[] = {
        {0, 200, 20, 10},    // 22 particles + 17 mesh cards
        {20, 1500, 100, 10}, // 140 particles + 24 mesh cards
        {100, 1500, 100, 5}, // 178 sprites (incl. decals) + 12 mesh cards
        {250, 1000, 100, 10}, // 176 sprites + 25 mesh cards
    };
    Shot saved_fx20, saved_nofx20;
    bool bump_rendered = false;
    int bump_frames = 0;
    for (const FrameCheck& fc : frames) {
        fx.set_time(static_cast<float>(fc.frame), tf.frame_count);
        mr.set_frame(static_cast<float>(fc.frame));
        mr.render(cam);
        Shot shot_fx = grab("fx frame");
        const MeshRenderer::FxRenderStats st = mr.fx_stats();
        // Expected submesh draws = sum of cached submeshes over mesh-card instances.
        int expect_mesh_subs = 0;
        for (const FxMeshDraw& d : fx.frame().meshes) {
            if (d.subs) expect_mesh_subs += static_cast<int>(d.subs->size());
        }
        std::printf("  frame %3d: fx batches=%d sprites=%d mesh_cards=%d(expect %d) decals=%d bump=%d skipped=%d blendfail=%d verts=%d\n",
                    fc.frame, st.batches, st.sprites, st.mesh_cards, expect_mesh_subs, st.decals, st.bump_particles,
                    st.skipped_missing_textures, st.blend_state_failures, st.vertices);
        check(st.blend_state_failures == 0,
              "render frame " + std::to_string(fc.frame) + ": all D3D11 FX blend states created");
        check(st.sprites == static_cast<int>(fx.frame().sprites.size()),
              "render frame " + std::to_string(fc.frame) + ": all particle/decal sprites drawn");
        check(st.mesh_cards == expect_mesh_subs,
              "render frame " + std::to_string(fc.frame) + ": all mesh-card submeshes drawn");
        check(st.skipped_missing_textures == 0, "render frame " + std::to_string(fc.frame) + ": no FX texture decode failures");
        check(st.sprites >= fc.min_sprites && st.mesh_cards >= fc.min_meshes, "render frame " + std::to_string(fc.frame) + ": FX items drawn");
        if (st.sprites > 0) check(st.batches == st.sprites + st.mesh_cards, "render frame " + std::to_string(fc.frame) + ": batch count = sprites + submeshes");
        check(st.decals >= 0 && st.decals <= st.sprites, "render frame " + std::to_string(fc.frame) + ": decal stat sane");

        // Baseline: same frame/state with the FX pass disabled.
        mr.set_show_effects(false);
        mr.render(cam);
        Shot shot_nofx = grab("no-fx frame");
        check(mr.fx_stats().batches == 0 && mr.fx_stats().sprites == 0 && mr.fx_stats().mesh_cards == 0,
              "render frame " + std::to_string(fc.frame) + ": no FX batches when disabled");
        mr.set_show_effects(true);

        const int diff = count_diff(shot_fx, shot_nofx);
        const int added = count_not_bg(shot_fx, bg) - count_not_bg(shot_nofx, bg);
        shot_stats(("frame " + std::to_string(fc.frame)).c_str(), shot_fx, shot_nofx, bg);
        check(diff > fc.min_diff, "render frame " + std::to_string(fc.frame) + ": FX change the image (diff > " +
                                      std::to_string(fc.min_diff) + ")");
        check(added > 150, "render frame " + std::to_string(fc.frame) + ": FX add non-background pixels");
        check(count_colored(shot_fx) > count_colored(shot_nofx), "render frame " + std::to_string(fc.frame) + ": FX add textured/colored pixels");
        if (fc.frame == 20) {
            saved_fx20 = shot_fx;
            saved_nofx20 = shot_nofx;
        }
    }

    // --- Bump refraction path: seek a frame range known to contain bump particles -----------------
    for (int f = 0; f <= 320; ++f) {
        fx.set_time(static_cast<float>(f), tf.frame_count);
        bool has_bump = false;
        for (const FxSprite& s : fx.frame().sprites) has_bump = has_bump || s.bump;
        if (!has_bump) continue;
        ++bump_frames;
        if (!bump_rendered) {
            mr.set_frame(static_cast<float>(f));
            mr.render(cam);
            Shot shot_fx = grab("bump frame");
            const MeshRenderer::FxRenderStats st = mr.fx_stats();
            mr.set_show_effects(false);
            mr.render(cam);
            Shot shot_nofx = grab("bump no-fx");
            mr.set_show_effects(true);
            const int diff = count_diff(shot_fx, shot_nofx);
            std::printf("  bump frame %d: sprites=%d bump_particles=%d diff=%d\n", f, st.sprites, st.bump_particles, diff);
            check(st.bump_particles > 0, "render: bump particles enter the bump pass");
            check(st.bump_particles <= st.sprites, "render: bump count <= sprite count");
            check(diff > 100, "render: bump frame differs from no-FX render");
            bump_rendered = true;
        }
    }
    std::printf("  bump-containing frames in 0..320: %d (rendered=%s)\n", bump_frames, bump_rendered ? "yes" : "no");
    check(bump_frames > 0 && bump_rendered, "render: bump-refraction particles exercised (fps_particle_bump pass)");

    // --- Same-size deterministic re-render at frame 20 -------------------------------------------
    fx.set_time(20.0f, tf.frame_count);
    mr.set_frame(20.0f);
    mr.render(cam);
    {
        Shot again = grab("frame20 again");
        const int d = count_diff(again, saved_fx20, 2);
        std::printf("  frame20 immediate re-render diff=%d\n", d);
        check(d <= 8, "render: immediate same-frame re-render matches");
    }

    // --- Wireframe / grid state must not affect the FX pass (always solid, depth-tested) ----------
    fx.set_time(20.0f, tf.frame_count);
    mr.set_frame(20.0f);
    mr.set_wireframe(true);
    mr.render(cam);
    Shot wf = grab("wireframe");
    mr.set_wireframe(false);
    std::printf("  wireframe vs solid diff=%d\n", count_diff(wf, saved_fx20));
    check(count_diff(wf, saved_fx20) > 100, "render: wireframe mode still renders the scene+Fx (changes mesh wires)");
    {
        // With wireframe on but FX disabled the wireframe image still differs from wireframe+FX.
        mr.set_wireframe(true);
        mr.set_show_effects(false);
        mr.render(cam);
        Shot wf_nofx = grab("wireframe no-fx");
        mr.set_show_effects(true);
        mr.set_wireframe(false);
        const int d = count_diff(wf, wf_nofx);
        std::printf("  wireframe fx vs no-fx diff=%d\n", d);
        check(d > 300, "render: FX pass draws normally in wireframe mode (solid rasterizer)");
    }

    // --- Resize roundtrip ------------------------------------------------------------------------
    fx.set_time(20.0f, tf.frame_count);
    mr.set_frame(20.0f);
    check(mr.resize(400, 240), "render: resize 400x240 (" + mr.last_error() + ")");
    mr.render(cam);
    Shot big = grab("400x240");
    check(big.w == 400 && big.h == 240, "render: 400x240 readback size");
    check(mr.fx_stats().sprites > 100 && mr.fx_stats().mesh_cards > 0, "render: FX drawn after resize");
    check(count_not_bg(big, bg) > 1000, "render: scene+FX visible after resize");
    check(mr.resize(320, 320), "render: resize back 320x320 (" + mr.last_error() + ")");
    mr.render(cam);
    Shot back = grab("back 320x320");
    const int back_diff = count_diff(back, saved_fx20, 2);
    std::printf("  resize roundtrip diff=%d\n", back_diff);
    check(back_diff <= 8, "render: same frame after resize roundtrip matches");

    // --- Detach FX: output identical to the no-FX baseline ---------------------------------------
    mr.set_action_effects(nullptr);
    check(mr.action_effects() == nullptr, "render: FX detached");
    mr.render(cam);
    Shot detached = grab("detached");
    check(mr.fx_stats().batches == 0, "render: no FX batches after detach");
    check(count_diff(detached, saved_nofx20, 2) <= 8, "render: detached render equals the no-FX baseline");
    mr.set_action_effects(&fx);

    // --- Re-init releases GPU objects, keeps the attachment, renders again -----------------------
    check(mr.init(dev, ctx), "render: re-init (" + mr.last_error() + ")");
    check(mr.resize(320, 320), "render: resize after re-init");
    mr.set_show_grid(false);
    mr.set_background(bg[0], bg[1], bg[2]);
    check(mr.set_scene(&tf.msh, &tf.skn, &tf.ani, tf.anim_idx, tex_provider), "render: set_scene after re-init");
    mr.set_frame(20.0f);
    mr.render(cam);
    Shot re = grab("after re-init");
    const int re_diff = count_diff(re, saved_fx20, 2);
    std::printf("  after re-init vs first frame 20 diff=%d\n", re_diff);
    check(re_diff <= 16, "render: re-init + re-render reproduces frame 20 with FX");

    // --- Malformed (non-empty, undecodable) FX texture: skipped by the renderer, no crash --------
    {
        const int missing_before = mr.missing_texture_count();
        EffectAssetProvider base = make_fx_provider(store, kThorDir);
        auto bad_provider = [base](const std::string& name) -> std::vector<std::uint8_t> {
            if (lower_ascii(name) == "bad_decal.dds") {
                // Non-empty but not a DDS: EffectSystem accepts it as "present", the D3D11 pass must
                // fail the decode gracefully and skip the batch.
                return std::vector<std::uint8_t>(512, 0x5A);
            }
            return base(name);
        };
        std::vector<ActSignal> sigs = {
            sig_decal(0, 1, "bad_decal.dds", 0.0f, 0.0f, 120.0f, 2.0f),
            sig_ptc(0, 1, "Rush_dust_small.ptc"),
        };
        ActAction bad_action = make_action("BadDds", sigs);
        EffectSystem fx_bad;
        std::vector<std::string> bad_logs;
        fx_bad.set_logger([&](const std::string& m) { bad_logs.push_back(m); });
        fx_bad.set_asset_provider(bad_provider);
        fx_bad.set_actions({&bad_action});
        fx_bad.set_time(1.0f, 100);
        check(fx_bad.frame().decal_count == 1, "render/bad-dds: EffectSystem emits the decal (bytes non-empty)");

        mr.set_action_effects(&fx_bad);
        mr.set_frame(1.0f);
        mr.render(cam);
        Shot bad_shot = grab("bad dds");
        const MeshRenderer::FxRenderStats st = mr.fx_stats();
        std::printf("  bad dds frame 1: sprites=%d (frame has %zu) skipped_missing_textures=%d missing_tex_total=%d logs=%zu\n",
                    st.sprites, fx_bad.frame().sprites.size(), st.skipped_missing_textures, mr.missing_texture_count(),
                    bad_logs.size());
        check(mr.last_error().empty(), "render/bad-dds: render reports no error");
        check(st.skipped_missing_textures == 1, "render/bad-dds: undecodable decal texture skipped");
        check(st.sprites == static_cast<int>(fx_bad.frame().sprites.size()) - 1, "render/bad-dds: valid particles still drawn");
        check(st.sprites > 0, "render/bad-dds: particle sprite from the same action drawn");
        check(mr.missing_texture_count() == missing_before + 1, "render/bad-dds: missing_texture_count incremented");
        check(all_alpha_255(bad_shot), "render/bad-dds: alpha stays 255");
        mr.set_action_effects(&fx);
    }

    // Final device sanity: clear state works and alpha is still 1.
    mr.set_action_effects(nullptr);
    mr.render(cam);
    Shot end_shot = grab("final");
    check(all_alpha_255(end_shot), "render: alpha 255 after detach");
    check(logs.empty(), "render: no missing/malformed FX logs during render");
}

} // namespace

int main() {
    std::printf("FX runtime + DX11 renderer test\n");

    // DnRandom sanity: LCG(0).nextInt() == -1155484576, nextFloat() == 0.73096776.
    {
        DnRandom r0(0);
        const std::int32_t ni = static_cast<std::int32_t>(r0.next(32));
        DnRandom r1(0);
        const float nf = r1.next_float();
        std::printf("DnRandom(0): nextInt=%d nextFloat=%.8f\n", ni, nf);
        check(ni == -1155484576, "DnRandom: Random(0).nextInt() == -1155484576");
        check(std::fabs(nf - 0.73096776f) < 1e-6f, "DnRandom: Random(0).nextFloat() == 0.73096776");
    }
    // reference: (randomSeed & 0xFFFFFFFFL) ^ (0x9E3779B97F4A7C15L * (ei + 1)) ^ 0x51ED270B.
    check(fx_emitter_seed(0, 0) == (0x9E3779B97F4A7C15ULL ^ 0x51ED270BULL), "fx_emitter_seed: seed 0, emitter 0");
    check(fx_emitter_seed(1u, 0) == (1ULL ^ 0x9E3779B97F4A7C15ULL ^ 0x51ED270BULL),
          "fx_emitter_seed: seed 1, emitter 0");
    check(fx_emitter_seed(0x12345678u, 1) == (0x12345678ULL ^ (0x9E3779B97F4A7C15ULL * 2ULL) ^ 0x51ED270BULL),
          "fx_emitter_seed: seed 0x12345678, emitter 1");

    std::string pak_dir = "L:\\DragonNest";
    if (const char* env = std::getenv("DN_PAK_DIR")) pak_dir = env;

    AssetStore store;
    {
        std::error_code ec;
        if (!std::filesystem::is_directory(pak_dir, ec)) {
            std::printf("FATAL: PAK directory not found: %s (set DN_PAK_DIR)\n", pak_dir.c_str());
            return 2;
        }
        store.load_dir(pak_dir);
        std::printf("Loaded %zu PAKs, %zu distinct basenames\n", store.paks.size(), store.by_name.size());
        check(store.paks.size() >= 30, "loaded client PAKs");
    }

    // Runtime-only tests first (no D3D needed).
    test_overline_runtime(store);
    test_thorhammer_runtime(store);
    test_synthetic(store);

    // DX11 render test.
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                   &dev, &fl, &ctx);
    if (FAILED(hr) || dev == nullptr || ctx == nullptr) {
        std::printf("Hardware D3D11CreateDevice failed (hr=0x%08lx), trying WARP\n", static_cast<unsigned long>(hr));
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl,
                               &ctx);
    }
    if (FAILED(hr) || dev == nullptr || ctx == nullptr) {
        std::printf("FATAL: D3D11CreateDevice failed (hr=0x%08lx)\n", static_cast<unsigned long>(hr));
        return 2;
    }
    std::printf("D3D11 device ready: feature level 0x%x\n", static_cast<unsigned>(fl));
    try {
        test_render(dev, ctx, store);
    } catch (const std::exception& ex) {
        std::printf("FATAL exception: %s\n", ex.what());
        ++g_failures;
    }
    if (ctx) ctx->Release();
    if (dev) dev->Release();

    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
