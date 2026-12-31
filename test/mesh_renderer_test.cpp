// Test for the Direct3D 11 offscreen mesh renderer (viewers/mesh_renderer.*).
//
// Creates a D3D11 device (hardware, WARP fallback), loads real client assets from the PAKs in
// L:\DragonNest (override with DN_PAK_DIR), renders them offscreen at 256x256 and reads the
// pixels back through a staging texture to verify:
//   - shader compilation / init / resize / destructor / re-init
//   - model visible (non-background pixels), textures sampled (colored pixels), alpha == 1
//   - animation frame 0 differs from a mid frame for animated scenes
//   - static scene (ani == null) and compound-ANI fallback render the rest pose
//   - camera yaw/pitch/distance/target changes the output; reset restores it
//   - floor grid toggle and background colour
//
// Build (from J:\dntool, clang++ MinGW):
//   clang++ -std=c++20 -O2 -I src -I lib/zlib-turbo -I build-release/lib/zlib-turbo -I lib/ImWindow test/mesh_renderer_test.cpp \
//     src/viewers/mesh_renderer.cpp src/viewers/dds.cpp src/viewers/msh.cpp src/viewers/skn.cpp \
//     src/viewers/ani.cpp src/viewers/skeleton.cpp src/viewers/material.cpp \
//     src/pak/pak_io.cpp src/pak/aes256.cpp src/pak/ewaf256.cpp src/pak/zlib_codec.cpp \
//     src/pak/shader_pack.cpp build-release/lib/zlib-turbo/libzs.a -ld3d11 -ldxgi \
//     -ld3dcompiler -luuid -o test/mesh_renderer_test.exe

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
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "pak/pak_core.hpp"
#include "viewers/ani.hpp"
#include "viewers/dds.hpp"
#include "viewers/material.hpp"
#include "viewers/mesh_renderer.hpp"
#include "viewers/msh.hpp"
#include "viewers/skeleton.hpp"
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

std::string dir_of(std::string_view path) {
    const std::size_t pos = path.rfind('\\');
    return pos == std::string_view::npos ? std::string() : lower_ascii(path.substr(0, pos));
}

// -------------------------------------------------------------------------------------------------
// PAK asset store: loaded PAKs + basename index over effective entries (all 32 Resource PAKs)
// -------------------------------------------------------------------------------------------------
struct AssetStore {
    struct Loaded {
        std::string name;
        pak::PakFile file;
    };
    std::vector<Loaded> paks;
    std::unordered_map<std::string, std::vector<std::pair<int, std::size_t>>> by_name;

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
            l.file = pak::PakFile::open(p);
            const int pak_idx = static_cast<int>(paks.size());
            for (std::size_t idx : l.file.effectiveEntryIndices()) {
                const pak::Entry& e = l.file.entry(idx);
                if (e.isTombstone()) continue;
                const std::string key = lower_ascii(e.fileName());
                by_name[key].push_back({pak_idx, idx});
            }
            paks.push_back(std::move(l));
        }
    }

    std::vector<std::uint8_t> read_by_name(const std::string& pak_name, std::string_view path) const {
        for (const Loaded& l : paks) {
            if (lower_ascii(l.name) != lower_ascii(pak_name)) continue;
            const pak::Entry* e = l.file.find(path);
            if (e == nullptr) e = l.file.findIgnoreCase(path);
            if (e == nullptr || e->isTombstone()) return {};
            return l.file.readSubfile(*e);
        }
        return {};
    }

    // Find a full path in any loaded PAK (case-insensitive).
    std::vector<std::uint8_t> read_any(std::string_view path) const {
        for (const Loaded& l : paks) {
            const pak::Entry* e = l.file.findIgnoreCase(path);
            if (e != nullptr && !e->isTombstone()) return l.file.readSubfile(*e);
        }
        return {};
    }

    // Resolve a DDS basename, preferring files in `prefer_dir` (lowercased), else any PAK.
    std::vector<std::uint8_t> find_texture(const std::string& name, const std::string& prefer_dir) const {
        std::string base = lower_ascii(name);
        const std::size_t slash = base.find_last_of("\\/");
        if (slash != std::string::npos) base = base.substr(slash + 1);
        auto it = by_name.find(base);
        if (it == by_name.end()) return {};
        const auto& list = it->second;
        if (!prefer_dir.empty()) {
            for (const auto& pr : list) {
                const pak::Entry& e = paks[static_cast<std::size_t>(pr.first)].file.entry(pr.second);
                if (dir_of(e.fullPath) == prefer_dir)
                    return paks[static_cast<std::size_t>(pr.first)].file.readSubfile(e);
            }
        }
        for (const auto& pr : list) {
            const pak::Entry& e = paks[static_cast<std::size_t>(pr.first)].file.entry(pr.second);
            if (dir_of(e.fullPath).find("\\char\\") != std::string::npos)
                return paks[static_cast<std::size_t>(pr.first)].file.readSubfile(e);
        }
        const auto& pr = list.front();
        return paks[static_cast<std::size_t>(pr.first)].file.readSubfile(pr.second);
    }
};

// -------------------------------------------------------------------------------------------------
// Pixel readback + metrics
// -------------------------------------------------------------------------------------------------
struct Shot {
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> rgba; // RGBA8, tightly packed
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
        char b[64];
        std::snprintf(b, sizeof b, "readback: CreateTexture2D staging hr=0x%08lx", static_cast<unsigned long>(hr));
        err = b;
        return false;
    }
    ctx->CopyResource(staging, tex);
    D3D11_MAPPED_SUBRESOURCE map{};
    hr = ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map);
    if (FAILED(hr)) {
        staging->Release();
        char b[64];
        std::snprintf(b, sizeof b, "readback: Map hr=0x%08lx", static_cast<unsigned long>(hr));
        err = b;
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

// Pixels with noticeable chroma (proves real texture / material colours, not a monochrome blob).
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

double mean_luma_nonbg(const Shot& s, const std::array<float, 3>& bg, int tol = 8) {
    const int br = static_cast<int>(bg[0] * 255.0f + 0.5f);
    const int bgc = static_cast<int>(bg[1] * 255.0f + 0.5f);
    const int bb = static_cast<int>(bg[2] * 255.0f + 0.5f);
    double sum = 0.0;
    int n = 0;
    for (std::size_t i = 0; i + 3 < s.rgba.size(); i += 4) {
        const int r = s.rgba[i + 0], g = s.rgba[i + 1], b = s.rgba[i + 2];
        if (std::max({std::abs(r - br), std::abs(g - bgc), std::abs(b - bb)}) <= tol) continue;
        sum += 0.2126 * r + 0.7152 * g + 0.0722 * b;
        ++n;
    }
    return n > 0 ? sum / n : 0.0;
}

void pixel_at(const Shot& s, int x, int y, int out[4]) {
    const std::size_t i = (static_cast<std::size_t>(y) * s.w + x) * 4;
    out[0] = s.rgba[i + 0];
    out[1] = s.rgba[i + 1];
    out[2] = s.rgba[i + 2];
    out[3] = s.rgba[i + 3];
}

// -------------------------------------------------------------------------------------------------
int find_anim(const Ani& ani, std::string_view name, int fallback) {
    for (std::size_t i = 0; i < ani.animations.size(); ++i) {
        if (ani.animations[i].name == name) return static_cast<int>(i);
    }
    return fallback;
}

struct AssetTrio {
    Msh msh;
    Skn skn;
    Ani ani;
    bool has_ani = false;
};

AssetTrio load_trio(const AssetStore& store, const std::string& pak, const std::string& base_path) {
    AssetTrio t;
    std::string err;
    auto msh_b = store.read_by_name(pak, base_path + ".msh");
    auto skn_b = store.read_by_name(pak, base_path + ".skn");
    auto ani_b = store.read_by_name(pak, base_path + ".ani");
    if (!parse_msh(msh_b, t.msh, &err)) std::printf("  parse_msh(%s): %s\n", base_path.c_str(), err.c_str());
    if (!parse_skn(skn_b, t.skn, &err)) std::printf("  parse_skn(%s): %s\n", base_path.c_str(), err.c_str());
    if (!ani_b.empty() && parse_ani(ani_b, t.ani, &err)) t.has_ani = true;
    return t;
}

std::array<float, 3> g_bg = {0.2f, 0.2f, 0.2f};

struct RenderCtx {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    const AssetStore* store = nullptr;
};

TextureProvider make_provider(const RenderCtx& rc, const std::string& prefer_dir, int* calls = nullptr,
                              int* misses = nullptr) {
    return [&rc, prefer_dir, calls, misses](const std::string& name) -> std::vector<std::uint8_t> {
        if (calls) ++*calls;
        std::vector<std::uint8_t> b = rc.store->find_texture(name, prefer_dir);
        if (b.empty()) {
            if (misses) ++*misses;
            std::printf("    [texture miss] %s\n", name.c_str());
        }
        return b;
    };
}

// Renders the current frame and verifies basic invariants; returns the shot.
Shot render_and_grab(RenderCtx& rc, MeshRenderer& mr, const Camera& cam, const char* label) {
    mr.render(cam);
    check(mr.last_error().empty(), std::string(label) + ": render last_error empty (" + mr.last_error() + ")");
    Shot s;
    std::string err;
    const bool ok = readback(rc.dev, rc.ctx, mr.color_texture(), s, err);
    check(ok, std::string(label) + ": readback " + err);
    if (ok) {
        check(s.w == mr.width() && s.h == mr.height(), std::string(label) + ": readback size matches viewport");
        check(all_alpha_255(s), std::string(label) + ": alpha channel is 255 everywhere");
    }
    return s;
}

struct SceneThresholds {
    int min_pixels = 400;  // non-background pixels required at 256x256 (30% model extent)
    int min_colored = 80;  // pixels with chroma spread >= 18 (textured/coloured surfaces)
    double min_luma = 25.0; // mean luma of non-background pixels (not all black)
    int min_diff = 100;    // pixels changed between frame 0 and mid frame
};

void test_animated(RenderCtx& rc, const std::string& title, const std::string& pak, const std::string& base_path,
                   int anim_index, const std::string& anim_name, int expected_frames_min,
                   const SceneThresholds& th) {
    std::printf("\n== %s ==\n", title.c_str());
    const AssetStore& store = *rc.store;
    AssetTrio trio = load_trio(store, pak, base_path);
    check(trio.msh.meshes.size() > 0, title + ": parsed MSH meshes");
    check(trio.skn.entries.size() > 0, title + ": parsed SKN entries");
    if (anim_name.empty()) {
        check(trio.has_ani, title + ": parsed ANI");
    } else {
        std::string err;
        auto ab = store.read_any(anim_name);
        check(!ab.empty(), title + ": ANI file bytes non-empty");
        trio.has_ani = parse_ani(ab, trio.ani, &err);
        check(trio.has_ani, title + ": parse ANI " + err);
    }
    check(trio.has_ani, title + ": has ANI");
    if (!trio.has_ani) return;

    int idx = anim_index;
    if (anim_name.empty()) idx = find_anim(trio.ani, "CH_Archer_10001_Normal_Stand", anim_index);
    std::printf("  anim[%d/%zu] = '%s' frames=%d\n", idx, trio.ani.animations.size(),
                idx < static_cast<int>(trio.ani.animations.size()) ? trio.ani.animations[static_cast<std::size_t>(idx)].name.c_str() : "?",
                idx < static_cast<int>(trio.ani.animations.size()) ? trio.ani.animations[static_cast<std::size_t>(idx)].numFrames : -1);

    MeshRenderer mr;
    check(mr.init(rc.dev, rc.ctx), title + ": init (" + mr.last_error() + ")");
    check(mr.resize(256, 256), title + ": resize 256x256 (" + mr.last_error() + ")");
    mr.set_show_grid(false);
    mr.set_background(g_bg[0], g_bg[1], g_bg[2]);

    int calls = 0, misses = 0;
    const std::string prefer_dir = dir_of(base_path);
    const bool ok = mr.set_scene(&trio.msh, &trio.skn, &trio.ani, idx,
                                 make_provider(rc, prefer_dir, &calls, &misses));
    check(ok, title + ": set_scene (" + mr.last_error() + ")");
    std::printf("  meshes=%d/%zu draw_meshes=%d skn_entries=%zu loaded_tex=%d missing_tex=%d provider_calls=%d frames=%d\n",
                mr.draw_mesh_count(), trio.msh.meshes.size(), mr.draw_mesh_count(), trio.skn.entries.size(),
                mr.loaded_texture_count(), misses, calls, mr.frame_count());
    check(mr.draw_mesh_count() > 0, title + ": draw_mesh_count > 0");
    check(mr.loaded_texture_count() > 0, title + ": at least one texture loaded");
    check(mr.frame_count() >= expected_frames_min, title + ": frame_count matches ANI");
    check(mr.frame_count() == trio.ani.animations[static_cast<std::size_t>(idx)].numFrames,
          title + ": frame_count == animations[idx].numFrames");

    const int fc = mr.frame_count();
    mr.set_frame(0.0f);
    Shot f0 = render_and_grab(rc, mr, Camera{}, (title + " frame 0").c_str());
    mr.set_frame(static_cast<float>(fc / 2));
    Shot fm = render_and_grab(rc, mr, Camera{}, (title + " mid frame").c_str());

    const int nb0 = count_not_bg(f0, g_bg);
    const int nbm = count_not_bg(fm, g_bg);
    const int col0 = count_colored(f0);
    const int diff = count_diff(f0, fm);
    const double luma0 = mean_luma_nonbg(f0, g_bg);
    std::printf("  frame 0: non-bg=%d/%d colored=%d mean_luma=%.1f | mid(%d): non-bg=%d colored=%d | diff(0,mid)=%d\n",
                nb0, f0.w * f0.h, col0, luma0, fc / 2, nbm, count_colored(fm), diff);
    // Thresholds are per-asset because the wing's DXT1 texture is genuinely dark and nearly
    // achromatic (mean RGB ~19/19/18), while archer/warrior are brightly coloured.
    check(nb0 > th.min_pixels, title + ": frame 0 model visible (non-bg > " + std::to_string(th.min_pixels) + ")");
    check(nbm > th.min_pixels, title + ": mid frame model visible (non-bg > " + std::to_string(th.min_pixels) + ")");
    check(col0 >= th.min_colored,
          title + ": textured/colored pixels present (colored >= " + std::to_string(th.min_colored) + ")");
    check(luma0 > th.min_luma, title + ": lit pixels not all black (mean luma > " + std::to_string(th.min_luma) + ")");
    check(diff > th.min_diff, title + ": frame 0 differs from mid frame (diff > " + std::to_string(th.min_diff) + ")");

    // --- Textures matter: render without a provider and compare -------------------------------
    {
        MeshRenderer plain;
        check(plain.init(rc.dev, rc.ctx), title + ": plain init");
        check(plain.resize(256, 256), title + ": plain resize");
        plain.set_show_grid(false);
        plain.set_background(g_bg[0], g_bg[1], g_bg[2]);
        check(plain.set_scene(&trio.msh, &trio.skn, &trio.ani, idx, nullptr), title + ": plain set_scene");
        plain.set_frame(0.0f);
        Shot np = render_and_grab(rc, plain, Camera{}, (title + " untextured").c_str());
        const int dtex = count_diff(f0, np);
        std::printf("  textured vs untextured diff=%d (plain textures=%d)\n", dtex, plain.loaded_texture_count());
        check(plain.loaded_texture_count() == 0, title + ": null provider loads no textures");
        check(dtex > 500, title + ": texture sampling changes output (diff > 500)");
    }

    // --- Static scene (ani == nullptr): rest pose, 0 frames, still renders --------------------
    {
        MeshRenderer st;
        check(st.init(rc.dev, rc.ctx), title + ": static init");
        check(st.resize(256, 256), title + ": static resize");
        st.set_show_grid(false);
        st.set_background(g_bg[0], g_bg[1], g_bg[2]);
        check(st.set_scene(&trio.msh, &trio.skn, nullptr, 0, make_provider(rc, prefer_dir)), title + ": static set_scene");
        check(st.frame_count() == 0, title + ": static frame_count == 0");
        st.set_frame(10.0f);
        Shot sr = render_and_grab(rc, st, Camera{}, (title + " static").c_str());
        const int nbs = count_not_bg(sr, g_bg);
        std::printf("  static: non-bg=%d colored=%d\n", nbs, count_colored(sr));
        check(nbs > th.min_pixels, title + ": static model visible");
        // Moving the frame index on a static scene must not change anything.
        st.set_frame(77.5f);
        Shot sr2 = render_and_grab(rc, st, Camera{}, (title + " static frame 77.5").c_str());
        check(count_diff(sr, sr2, 2) <= 8, title + ": static scene ignores frame changes");
    }

    // --- Camera changes output; reset restores it ---------------------------------------------
    {
        mr.set_frame(static_cast<float>(fc / 2));
        Camera cam;
        const Shot base = fm;
        cam = Camera{};
        MeshRenderer::orbit_camera(cam, 120.0f, 40.0f);
        Shot orb = render_and_grab(rc, mr, cam, (title + " orbit").c_str());
        const int d_orb = count_diff(base, orb);
        Camera cam2;
        cam2 = Camera{};
        MeshRenderer::zoom_camera(cam2, 10.0f);
        Shot zm = render_and_grab(rc, mr, cam2, (title + " zoom").c_str());
        const int d_zm = count_diff(base, zm);
        Camera cam3;
        cam3 = Camera{};
        MeshRenderer::pan_camera(cam3, 40.0f, 20.0f);
        Shot pn = render_and_grab(rc, mr, cam3, (title + " pan").c_str());
        const int d_pn = count_diff(base, pn);
        Camera reset;
        MeshRenderer::reset_camera(reset);
        Shot rs = render_and_grab(rc, mr, reset, (title + " reset").c_str());
        const int d_rs = count_diff(base, rs, 2);
        std::printf("  camera: orbit diff=%d zoom diff=%d pan diff=%d reset diff=%d (dist=%.0f yaw=%.0f pitch=%.0f)\n",
                    d_orb, d_zm, d_pn, d_rs, cam2.distance, reset.yaw, reset.pitch);
        check(d_orb > 100, title + ": orbit camera changes output");
        check(d_zm > 100, title + ": zoom changes output");
        check(d_pn > 100, title + ": pan changes output");
        check(d_rs <= 8, title + ": reset_camera reproduces the default view");
        check(std::abs(reset.distance - 400.0f) < 1e-3f && std::abs(reset.yaw - 45.0f) < 1e-3f &&
                  std::abs(reset.pitch + 30.0f) < 1e-3f,
              title + ": default camera yaw=45 pitch=-30 distance=400");

        // Unity Scene-view fly helpers: WASD moves along the camera basis; RMB look rotates in place.
        Camera fly;
        MeshRenderer::move_camera(fly, 1.0f, 0.0f, 0.0f, 60.0f);
        check(std::abs(fly.target[0] + 36.742f) < 0.05f && std::abs(fly.target[1] + 30.0f) < 0.05f &&
                  std::abs(fly.target[2] - 36.742f) < 0.05f,
              title + ": move_camera W moves 60 units along forward");
        Camera strafe;
        MeshRenderer::move_camera(strafe, 0.0f, 1.0f, 0.0f, 60.0f);
        check(std::abs(strafe.target[0] - 42.426f) < 0.05f && std::abs(strafe.target[1]) < 0.05f &&
                  std::abs(strafe.target[2] - 42.426f) < 0.05f,
              title + ": move_camera D strafes right");
        Camera look;
        const float oldFx = -std::sin(45.0f * 3.14159265f / 180.0f) * std::cos(-30.0f * 3.14159265f / 180.0f);
        const float oldFy = std::sin(-30.0f * 3.14159265f / 180.0f);
        const float oldFz = std::cos(45.0f * 3.14159265f / 180.0f) * std::cos(-30.0f * 3.14159265f / 180.0f);
        const float eye0[3] = {-oldFx * 400.0f, -oldFy * 400.0f, -oldFz * 400.0f};
        MeshRenderer::look_camera(look, 50.0f, 10.0f);
        const float nfx = -std::sin(look.yaw * 3.14159265f / 180.0f) * std::cos(look.pitch * 3.14159265f / 180.0f);
        const float nfy = std::sin(look.pitch * 3.14159265f / 180.0f);
        const float nfz = std::cos(look.yaw * 3.14159265f / 180.0f) * std::cos(look.pitch * 3.14159265f / 180.0f);
        const float eye1[3] = {look.target[0] - nfx * 400.0f, look.target[1] - nfy * 400.0f,
                               look.target[2] - nfz * 400.0f};
        const float eyeErr = std::sqrt((eye1[0] - eye0[0]) * (eye1[0] - eye0[0]) +
                                       (eye1[1] - eye0[1]) * (eye1[1] - eye0[1]) +
                                       (eye1[2] - eye0[2]) * (eye1[2] - eye0[2]));
        check(std::abs(look.yaw - 35.0f) < 0.01f && std::abs(look.pitch + 32.0f) < 0.01f && eyeErr < 0.05f,
              title + ": look_camera rotates in place (yaw/pitch 0.20 deg/px, eye fixed)");
    }

    (void)anim_name;
}

void test_wing_extra(RenderCtx& rc) {
    std::printf("\n== Extra: grid / background / resize / re-init / errors (wing) ==\n");
    const AssetStore& store = *rc.store;
    AssetTrio trio = load_trio(store, "Resource25.pak", "resource\\item\\cash_item\\cash_wing_solareclipse");
    check(trio.has_ani, "wing: parsed ANI");

    // Error handling before init.
    {
        MeshRenderer r;
        check(!r.init(nullptr, nullptr), "error: init(nullptr,nullptr) returns false");
        check(!r.last_error().empty(), "error: init failure fills last_error");
        check(!r.set_scene(&trio.msh, &trio.skn, nullptr, -1, nullptr), "error: set_scene before init fails");
        check(!r.resize(256, 256), "error: resize before init fails");
        r.render(Camera{});
        check(!r.last_error().empty(), "error: render before init fills last_error");
        check(r.color_srv() == nullptr && r.color_texture() == nullptr, "error: no SRV/texture before init");
    }

    {
        MeshRenderer mr;
        check(mr.init(rc.dev, rc.ctx), "extra: init");
        check(mr.init(rc.dev, rc.ctx), "extra: re-init after init succeeds");
        check(mr.last_error().empty(), "extra: re-init last_error empty");
        mr.render(Camera{});
        check(!mr.last_error().empty(), "extra: render before resize fills last_error");
        check(mr.resize(256, 256), "extra: resize 256x256");
        check(mr.last_error().empty(), "extra: resize clears last_error");
        check(mr.width() == 256 && mr.height() == 256, "extra: width/height 256");
        check(mr.color_srv() != nullptr && mr.color_texture() != nullptr, "extra: color SRV/texture created");
        check(!mr.set_scene(nullptr, &trio.skn, nullptr, 0, nullptr), "extra: set_scene(null msh) fails");
        check(mr.resize(0, -5) && mr.width() == 1 && mr.height() == 1, "extra: resize clamps to 1x1");
        check(mr.resize(256, 256), "extra: resize back to 256x256");

        int calls = 0, misses = 0;
        const bool ok = mr.set_scene(&trio.msh, &trio.skn, &trio.ani, 0,
                                     make_provider(rc, dir_of("resource\\item\\cash_item\\cash_wing_solareclipse"),
                                                   &calls, &misses));
        check(ok, "extra: set_scene (" + mr.last_error() + ")");
        check(mr.has_scene(), "extra: has_scene");
        mr.set_frame(0.0f);

        // Default grid is on; bg #333333.
        check(mr.show_grid(), "extra: grid on by default");
        mr.set_show_grid(true);
        Shot g_on = render_and_grab(rc, mr, Camera{}, "extra grid on");
        mr.set_show_grid(false);
        Shot g_off = render_and_grab(rc, mr, Camera{}, "extra grid off");
        const int d_grid = count_diff(g_on, g_off, 4);
        std::printf("  grid on vs off diff=%d\n", d_grid);
        check(d_grid > 300, "extra: floor grid/axes visible and change output");
        // Grid lines are drawn at the bottom half of the screen for the default camera; the top
        // row center should stay background.
        int px[4];
        pixel_at(g_on, 3, 3, px); // top-left corner is clear of grid lines and model
        check(std::abs(px[0] - 51) <= 3 && std::abs(px[1] - 51) <= 3 && std::abs(px[2] - 51) <= 3,
              "extra: default background is #333333");

        // Custom background.
        mr.set_background(0.0f, 1.0f, 0.0f);
        Shot bg_g = render_and_grab(rc, mr, Camera{}, "extra green bg");
        pixel_at(bg_g, 3, 3, px);
        check(px[0] <= 2 && px[1] >= 253 && px[2] <= 2 && px[3] == 255, "extra: custom background clear color");
        mr.set_background(g_bg[0], g_bg[1], g_bg[2]);

        // Resize to non-square and back.
        check(mr.resize(320, 180), "extra: resize 320x180");
        Shot rs = render_and_grab(rc, mr, Camera{}, "extra 320x180");
        check(rs.w == 320 && rs.h == 180, "extra: 320x180 readback size");
        // focal = max(250, 180*2) = 360 -> the wing is ~0.7x the size it has at 256x256.
        check(count_not_bg(rs, g_bg) > 80, "extra: model visible at 320x180");
        check(mr.resize(256, 256), "extra: resize back to 256x256");
        Shot back = render_and_grab(rc, mr, Camera{}, "extra back 256x256");
        check(count_diff(g_off, back, 2) <= 8, "extra: same frame after resize roundtrip matches");

        // Wireframe toggle changes output.
        mr.set_wireframe(true);
        Shot wf = render_and_grab(rc, mr, Camera{}, "extra wireframe");
        mr.set_wireframe(false);
        std::printf("  wireframe vs solid diff=%d\n", count_diff(g_off, wf, 4));
        check(count_diff(g_off, wf, 4) > 100, "extra: wireframe changes output");

        // Frame fractional + wrap beyond last frame (clamps to last key).
        mr.set_frame(static_cast<float>(mr.frame_count()) + 999.0f);
        Shot past_end = render_and_grab(rc, mr, Camera{}, "extra frame past end");
        check(!past_end.rgba.empty(), "extra: frame past end renders");

        // Re-init the same renderer and re-set the scene: scene is cleared, renders again.
        check(mr.init(rc.dev, rc.ctx), "extra: re-init while scene set");
        check(!mr.has_scene() && mr.draw_mesh_count() == 0 && mr.color_srv() == nullptr,
              "extra: re-init clears scene and target");
        check(mr.resize(256, 256), "extra: resize after re-init");
        mr.set_show_grid(false);
        mr.set_background(g_bg[0], g_bg[1], g_bg[2]);
        check(mr.set_scene(&trio.msh, &trio.skn, &trio.ani, 0,
                           make_provider(rc, dir_of("resource\\item\\cash_item\\cash_wing_solareclipse"))),
              "extra: set_scene after re-init");
        mr.set_frame(0.0f);
        Shot re = render_and_grab(rc, mr, Camera{}, "extra after re-init");
        check(count_diff(g_off, re, 2) <= 8, "extra: re-init + re-set_scene reproduces frame 0");

        // Compound ANI is treated as static.
        std::string err;
        auto comp_bytes = store.read_by_name("Resource08.pak", "resource\\char\\player\\archer\\archer.ani");
        Ani comp;
        if (!comp_bytes.empty() && parse_ani(comp_bytes, comp, &err) && comp.compound) {
            check(mr.set_scene(&trio.msh, &trio.skn, &comp, 0, nullptr), "extra: compound set_scene");
            check(mr.frame_count() == 0, "extra: compound ANI -> frame_count 0");
            mr.set_frame(0.0f);
            Shot cs = render_and_grab(rc, mr, Camera{}, "extra compound static");
            check(count_not_bg(cs, g_bg) > 500, "extra: compound ANI renders rest pose");
        }
    } // destructor here

    // Fresh renderer after a previous one was destroyed.
    {
        MeshRenderer mr;
        check(mr.init(rc.dev, rc.ctx), "extra: fresh renderer init");
        check(mr.resize(256, 256), "extra: fresh resize");
        mr.set_show_grid(false);
        mr.set_background(g_bg[0], g_bg[1], g_bg[2]);
        check(mr.set_scene(&trio.msh, &trio.skn, &trio.ani, 0,
                           make_provider(rc, dir_of("resource\\item\\cash_item\\cash_wing_solareclipse"))),
              "extra: fresh set_scene");
        mr.set_frame(0.0f);
        Shot s = render_and_grab(rc, mr, Camera{}, "extra fresh");
        check(count_not_bg(s, g_bg) > 500, "extra: fresh renderer draws model");
    }
}

} // namespace

int main() {
    std::printf("MeshRenderer DX11 test\n");
    std::string pak_dir = "L:\\DragonNest";
    if (const char* env = std::getenv("DN_PAK_DIR")) pak_dir = env;

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                   D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr)) {
        std::printf("Hardware D3D11CreateDevice failed (hr=0x%08lx), trying WARP\n", static_cast<unsigned long>(hr));
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev,
                               &fl, &ctx);
    }
    if (FAILED(hr) || dev == nullptr || ctx == nullptr) {
        std::printf("FATAL: D3D11CreateDevice failed (hr=0x%08lx)\n", static_cast<unsigned long>(hr));
        return 2;
    }
    std::printf("D3D11 device ready: feature level 0x%x\n", static_cast<unsigned>(fl));

    try {
        AssetStore store;
        store.load_dir(pak_dir);
        std::printf("Loaded %zu PAKs, %zu distinct basenames\n", store.paks.size(), store.by_name.size());
        check(store.paks.size() >= 30, "loaded client PAKs");

        RenderCtx rc{dev, ctx, &store};

        // 1) Wing (Resource25): MSH/SKN/ANI sibling trio. Dark, nearly achromatic DXT1 texture
        //    (mean RGB ~19/19/18) and thin feathers -> lower pixel/chroma/luma thresholds.
        SceneThresholds wing_th;
        wing_th.min_pixels = 200;
        wing_th.min_colored = 0;
        wing_th.min_luma = 10.0;
        wing_th.min_diff = 100;
        test_animated(rc, "cash_wing_solareclipse (Resource25)", "Resource25.pak",
                      "resource\\item\\cash_item\\cash_wing_solareclipse", 0, "", 1, wing_th);

        // 2) Archer: MSH/SKN Resource11, ANI Resource31 archer_normal.ani (Normal_Stand).
        SceneThresholds archer_th;
        archer_th.min_pixels = 400;
        archer_th.min_colored = 80;
        archer_th.min_luma = 25.0;
        archer_th.min_diff = 50; // idle stance sway is subtle
        test_animated(rc, "archer (Resource11 + Resource31 archer_normal.ani)", "Resource11.pak",
                      "resource\\char\\player\\archer\\parts\\archer", 24,
                      "resource\\char\\player\\archer\\archer_normal.ani", 1, archer_th);

        // 3) Warrior: MSH/SKN Resource08, ANI Resource28 wa_skill3.ani index 141 OverLine_Landing3.
        SceneThresholds warrior_th;
        test_animated(rc, "warrior (Resource08 + Resource28 wa_skill3.ani[141])", "Resource08.pak",
                      "resource\\char\\player\\warrior\\warrior", 141,
                      "resource\\char\\player\\warrior\\wa_skill3.ani", 50, warrior_th);

        // 4) Grid / background / resize / wireframe / re-init / error handling.
        test_wing_extra(rc);

        // 5) Camera helpers sanity (pure math).
        {
            Camera c;
            MeshRenderer::reset_camera(c);
            check(c.yaw == 45.0f && c.pitch == -30.0f && c.distance == 400.0f, "camera: defaults");
            MeshRenderer::orbit_camera(c, 0.0f, -1000.0f);
            check(c.pitch <= 89.0f + 1e-3f && c.pitch >= -89.0f - 1e-3f, "camera: pitch clamped +-89");
            Camera z;
            MeshRenderer::zoom_camera(z, 1000.0f);
            check(z.distance == 5.0f, "camera: zoom clamps at min distance 5");
            MeshRenderer::zoom_camera(z, -1.0f);
            check(z.distance == 17.0f, "camera: one notch = 12 units");
        }
    } catch (const std::exception& ex) {
        std::printf("FATAL exception: %s\n", ex.what());
        ++g_failures;
    }

    if (ctx) ctx->Release();
    if (dev) dev->Release();

    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
