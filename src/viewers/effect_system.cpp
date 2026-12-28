// ACT-driven particle (.ptc) and effect (.eff) runtime.
// See viewers/effect_system.hpp.
//
// Effect formulas mirror the Dragon Nest client runtime (EtBillboardEffectEmitter::CreateEmitterBuffer,
// Particle.fx, EtEffectData, EtDecal). Float operations follow the reference evaluation order
// so particle positions/counts match.

#include "viewers/effect_system.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "viewers/act.hpp"
#include "viewers/ani.hpp"
#include "viewers/effect.hpp"
#include "viewers/material.hpp"
#include "viewers/msh.hpp"
#include "ui/tracy_profiler.hpp"
#include "viewers/skeleton.hpp"
#include "viewers/skn.hpp"

namespace dnt::viewers {

namespace {

constexpr double kPiD = 3.14159265358979323846;

inline double to_rad(double deg) noexcept { return deg / 180.0 * kPiD; }

inline float clamp01(float v) noexcept { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
inline float clamp_range(float v, float lo, float hi) noexcept { return v < lo ? lo : (v > hi ? hi : v); }
inline int clamp_int(int v, int lo, int hi) noexcept { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerp(float a, float b, float t) noexcept { return a + (b - a) * t; }

inline float len3(float x, float y, float z) noexcept {
    return static_cast<float>(std::sqrt(x * x + y * y + z * z));
}

std::string trim_ascii(std::string_view s) {
    std::size_t b = 0, e = s.size();
    while (b < e && static_cast<unsigned char>(s[b]) <= 0x20u) ++b;
    while (e > b && static_cast<unsigned char>(s[e - 1]) <= 0x20u) --e;
    return std::string(s.substr(b, e - b));
}

std::string lower_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    return out;
}

bool ends_with(std::string_view s, std::string_view suffix) noexcept {
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

// EffectSystem.baseName: trim, '/' -> '\', text after the last '\', lowercase.
std::string base_name(std::string_view s) {
    std::string t = trim_ascii(s);
    for (char& c : t) {
        if (c == '/') c = '\\';
    }
    const std::size_t sl = t.rfind('\\');
    return lower_ascii(sl == std::string::npos ? std::string_view(t) : std::string_view(t).substr(sl + 1));
}

// EffectSystem.cleanStr: drop NUL bytes, trim, strip trailing dots (trim after each).
std::string clean_str(const std::string* s) {
    if (s == nullptr) return {};
    std::string t;
    t.reserve(s->size());
    for (char c : *s) {
        if (c != '\0') t.push_back(c);
    }
    t = trim_ascii(t);
    while (!t.empty() && t.back() == '.') {
        t.pop_back();
        t = trim_ascii(t);
    }
    return t;
}

std::string clean_str(std::string_view s) {
    std::string tmp(s);
    return clean_str(&tmp);
}

// EffectSystem.mul3: row-major 3x3 multiply.
std::array<float, 9> mul3(const std::array<float, 9>& a, const std::array<float, 9>& b) noexcept {
    std::array<float, 9> r{};
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            r[static_cast<std::size_t>(row * 3 + col)] =
                a[static_cast<std::size_t>(row * 3)] * b[static_cast<std::size_t>(col)] +
                a[static_cast<std::size_t>(row * 3 + 1)] * b[static_cast<std::size_t>(3 + col)] +
                a[static_cast<std::size_t>(row * 3 + 2)] * b[static_cast<std::size_t>(6 + col)];
        }
    }
    return r;
}

// EffectSystem.rotBasis: EFF rotation track yaw/pitch/roll degrees, R = Ry(yaw)Rx(pitch)Rz(roll).
std::array<float, 9> rot_basis(const std::array<float, 3>& ypr) noexcept {
    const double yaw = to_rad(ypr[0]);
    const double pitch = to_rad(ypr[1]);
    const double roll = to_rad(ypr[2]);
    const double cy = std::cos(yaw), sy = std::sin(yaw);
    const double cx = std::cos(pitch), sx = std::sin(pitch);
    const double cz = std::cos(roll), sz = std::sin(roll);
    const double r00 = cy * cz + sy * sx * sz;
    const double r01 = -cy * sz + sy * sx * cz;
    const double r02 = sy * cx;
    const double r10 = cx * sz;
    const double r11 = cx * cz;
    const double r12 = -sx;
    const double r20 = -sy * cz + cy * sx * sz;
    const double r21 = sy * sz + cy * sx * cz;
    const double r22 = cy * cx;
    return {static_cast<float>(r00), static_cast<float>(r01), static_cast<float>(r02),
            static_cast<float>(r10), static_cast<float>(r11), static_cast<float>(r12),
            static_cast<float>(r20), static_cast<float>(r21), static_cast<float>(r22)};
}

// EffectSystem.rotateBasisAroundLocal: left-multiply by a Rodrigues rotation about the
// local axis image (column `axis` of the current basis).
std::array<float, 9> rotate_basis_around_local(std::array<float, 9> b, int axis, float angle) noexcept {
    if (std::fabs(angle) < 1e-9f) return b;
    float ax = b[static_cast<std::size_t>(axis)];
    float ay = b[static_cast<std::size_t>(3 + axis)];
    float az = b[static_cast<std::size_t>(6 + axis)];
    const float l = len3(ax, ay, az);
    if (l < 1e-9f) return b;
    ax /= l;
    ay /= l;
    az /= l;
    const float c = static_cast<float>(std::cos(angle));
    const float s = static_cast<float>(std::sin(angle));
    const float t = 1.0f - c;
    const std::array<float, 9> r = {t * ax * ax + c, t * ax * ay - s * az, t * ax * az + s * ay,
                                    t * ax * ay + s * az, t * ay * ay + c, t * ay * az - s * ax,
                                    t * ax * az - s * ay, t * ay * az + s * ax, t * az * az + c};
    return mul3(r, b);
}

// EffectSystem.applyActRot: Y(-rot.y), then Z(-rot.z), then X(+rot.x) degrees.
std::array<float, 9> apply_act_rot(std::array<float, 9> b, const std::array<float, 3>& rot) noexcept {
    b = rotate_basis_around_local(b, 1, static_cast<float>(to_rad(-static_cast<double>(rot[1]))));
    b = rotate_basis_around_local(b, 2, static_cast<float>(to_rad(-static_cast<double>(rot[2]))));
    b = rotate_basis_around_local(b, 0, static_cast<float>(to_rad(rot[0])));
    return b;
}

// EffectSystem.spreadDir: random direction inside a cone of half-angle `spread` around
// `launch` (CreateEmitterBuffer 215-236). RNG call order is reproduced exactly.
std::array<float, 3> spread_dir(const std::array<float, 3>& launch, float spread, DnRandom& rnd) {
    if (spread <= 1e-4f) return launch;
    const double max_a = std::min(kPiD, static_cast<double>(spread));
    float lx, ly, lz;
    if (max_a > kPiD / 2.0) {
        // w > PI/2: random angle in [0,w] around a random horizontal axis applied to (0,1,0).
        const float ang = rnd.next_float() * static_cast<float>(max_a);
        float ax = rnd.next_float() * 2.0f - 1.0f;
        float az = rnd.next_float() * 2.0f - 1.0f;
        float al = static_cast<float>(std::sqrt(ax * ax + az * az));
        if (al < 1e-6f) {
            ax = 1.0f;
            az = 0.0f;
            al = 1.0f;
        }
        ax /= al;
        az /= al;
        const float c = static_cast<float>(std::cos(static_cast<double>(ang)));
        const float s = static_cast<float>(std::sin(static_cast<double>(ang)));
        lx = -az * s;
        ly = c;
        lz = ax * s;
    } else {
        const double s = std::sin(max_a);
        lx = static_cast<float>((rnd.next_float() * 2.0f - 1.0f) * s);
        lz = static_cast<float>((rnd.next_float() * 2.0f - 1.0f) * s);
        ly = static_cast<float>(1.0 + (rnd.next_float() * 2.0f - 1.0f) * s);
        float l = len3(lx, ly, lz);
        if (l < 1e-6f) {
            lx = 0.0f;
            ly = 1.0f;
            lz = 0.0f;
            l = 1.0f;
        }
        lx /= l;
        ly /= l;
        lz /= l;
    }
    // Rotate the local +Y direction onto `launch` with axis-angle.
    const float dot = launch[1];
    if (dot > 0.9999f) return {lx, ly, lz};
    if (dot < -0.9999f) return {-lx, -ly, lz};
    float ax = launch[2];
    float az = -launch[0]; // cross(Y, launch)
    const float a_len = static_cast<float>(std::sqrt(ax * ax + az * az));
    if (a_len < 1e-6f) return {lx, ly, lz};
    ax /= a_len;
    az /= a_len;
    const float angle = static_cast<float>(std::acos(std::max(-1.0, std::min(1.0, static_cast<double>(dot)))));
    const float c = static_cast<float>(std::cos(static_cast<double>(angle)));
    const float s = static_cast<float>(std::sin(static_cast<double>(angle)));
    const float d = ax * lx + az * lz;
    const float cx = -az * ly;
    const float cy = az * lx - ax * lz;
    const float cz = ax * ly;
    const float rx = lx * c + cx * s + ax * d * (1.0f - c);
    const float ry = ly * c + cy * s;
    const float rz = lz * c + cz * s + az * d * (1.0f - c);
    const float rl = len3(rx, ry, rz);
    if (rl < 1e-6f) return launch;
    return {rx / rl, ry / rl, rz / rl};
}

struct SpawnXf {
    std::array<float, 9> basis{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    float ox = 0.0f, oy = 0.0f, oz = 0.0f;

    void point(float x, float y, float z, float out[3]) const noexcept {
        out[0] = basis[0] * x + basis[1] * y + basis[2] * z + ox;
        out[1] = basis[3] * x + basis[4] * y + basis[5] * z + oy;
        out[2] = basis[6] * x + basis[7] * y + basis[8] * z + oz;
    }
};

// Parsed ACT signal (spawn or sig 79/80 stop control). Mirrors SignalSpawn.
struct SignalSpawn {
    int start_frame = 0;
    int end_frame = 0;
    std::string file_name;
    bool has_bone = false;
    std::string bone_name; // normalized
    std::array<float, 3> pos{0.0f, 0.0f, 0.0f};
    std::array<float, 3> rot{0.0f, 0.0f, 0.0f};
    int signal_index = 0;
    float scale = 1.0f;
    float alpha_mul = 1.0f;
    bool loop = false;
    bool double_play = false;
    bool tracked = false;
    float decal_size = 180.0f;
    float decal_rot = 0.0f;
    float decal_life = 60.0f;
    float decal_appear = 0.0f;
    int blend_op = 0;
    int src_blend = 4;
    int dst_blend = 5;
    bool stop_signal = false;
    bool stop_immediate = false;
};

// Per-particle constants computed once at spawn (ParticleDef).
struct ParticleDef {
    const PtcEmitter* em = nullptr; // owned by the PtcFile shared_ptr held by the Instance/SubPtc
    float birth = 0.0f;
    float life = 1.0f;
    float ox = 0.0f, oy = 0.0f, oz = 0.0f;
    float dx = 0.0f, dy = 0.0f, dz = 0.0f;
    float speed = 0.0f;
    float size_mul = 1.0f;
    float spin_sign = 1.0f;
};

struct SubPtc {
    int start_frame = 0;
    int end_frame = 0;
    std::string file_name;
    std::shared_ptr<const PtcFile> ptc;
    std::vector<ParticleDef> particles;
    float max_life = 0.0f;
};

struct Instance {
    int signal_index = 0;
    std::string file_name;
    float trigger_frame = 0.0f;
    bool has_bone = false;
    std::string bone_name;
    bool tracked = false;
    std::array<float, 3> pos{0.0f, 0.0f, 0.0f};
    std::array<float, 3> rot{0.0f, 0.0f, 0.0f};
    float scale = 1.0f;
    float alpha_mul = 1.0f;
    bool loop = false;
    bool double_play = false;
    float decal_size = 180.0f;
    float decal_rot = 0.0f;
    float decal_life = 60.0f;
    float decal_appear = 0.0f;
    int blend_op = 0;
    int src_blend = 4;
    int dst_blend = 5;
    std::shared_ptr<const PtcFile> ptc;
    std::shared_ptr<const EffFile> eff;
    std::vector<ParticleDef> particles;
    float ptc_max_life = 0.0f;
    std::vector<SubPtc> sub_ptcs;
    float duration_frames = 0.0f;
    // Signal-80 linear fade-out over totalFrame ticks (timeline-frame based, independent of
    // how often evaluate/update is called: fade_stop_frame is the stop signal's frame).
    float fade_frames_left = 0.0f;
    float fade_frames_total = 0.0f;
    float fade_mul = 1.0f;
    float fade_stop_frame = 0.0f;
};

// Cached load result for a .ptc/.eff key.
struct LoadedAsset {
    std::shared_ptr<const PtcFile> ptc;
    std::shared_ptr<const EffFile> eff;
};

// EFF element track helpers (elemPos / elemBasis / elemScaleUniform / samplePosition).
std::array<float, 3> sample_position(const EffElement& e, float tt) noexcept {
    if (e.pos_interp == 1) return e.position_track.sample_vec3_catmull(tt, {0.0f, 0.0f, 0.0f});
    return e.position_track.sample_vec3(tt, {0.0f, 0.0f, 0.0f});
}

std::array<float, 3> elem_pos(const EffElement& e, float age) noexcept {
    return sample_position(e, std::max(0.0f, age - static_cast<float>(e.start_frame)));
}

std::array<float, 9> elem_basis(const EffElement& e, float age) noexcept {
    const float tt = std::max(0.0f, age - static_cast<float>(e.start_frame));
    return rot_basis(e.rotation_track.sample_vec3(tt, {0.0f, 0.0f, 0.0f}));
}

float elem_scale_uniform(const EffElement& e, float age) noexcept {
    const float span = std::max(1.0f, static_cast<float>(e.end_frame - e.start_frame - 1));
    const float tn = clamp01((age - static_cast<float>(e.start_frame)) / span);
    return e.scale_track.sample_scalar(tn, 1.0f);
}

} // namespace

// =================================================================================================
// DnRandom + seed mixing
// =================================================================================================
DnRandom::DnRandom(std::uint64_t seed) noexcept {
    seed_ = (seed ^ 0x5DEECE66DULL) & ((1ULL << 48) - 1ULL);
}

std::uint32_t DnRandom::next(int bits) noexcept {
    seed_ = (seed_ * 0x5DEECE66DULL + 0xBULL) & ((1ULL << 48) - 1ULL);
    return static_cast<std::uint32_t>(seed_ >> (48 - bits));
}

float DnRandom::next_float() noexcept {
    return static_cast<float>(next(24)) / static_cast<float>(1u << 24);
}

bool DnRandom::next_bool() noexcept { return next(1) != 0; }

double DnRandom::next_double() noexcept {
    return ((static_cast<std::uint64_t>(next(26)) << 27) + next(27)) * 0x1.0p-53;
}

std::uint64_t fx_emitter_seed(std::uint32_t random_seed, int emitter_index) noexcept {
    return (static_cast<std::uint64_t>(random_seed) ^
            (0x9E3779B97F4A7C15ULL * static_cast<std::uint64_t>(emitter_index + 1)) ^ 0x51ED270BULL);
}

// =================================================================================================
// Impl
// =================================================================================================
struct EffectSystem::Impl {
    // Configuration
    EffectAssetProvider provider;
    EffectLogger logger;
    std::string base_dir;
    const Ani* ani = nullptr;
    int anim_index = -1;

    // Caches (persist across reset()/set_actions(); cleared when the provider changes)
    std::unordered_map<std::string, LoadedAsset> asset_cache;
    std::unordered_map<std::string, std::shared_ptr<const FxMeshRes>> mesh_cache;
    mutable std::unordered_map<std::string, std::vector<std::uint8_t>> tex_cache;
    std::unordered_set<std::string> logged;
    std::unordered_set<std::string> logged_parse;
    std::vector<std::string> missing_assets;
    int loaded_assets = 0;
    int failed_assets = 0;
    int loaded_meshes = 0;
    int missing_textures = 0;

    // Actions + signals
    std::vector<const ActAction*> last_actions;
    std::vector<SignalSpawn> signals;

    // Runtime state
    std::vector<Instance> active;
    float prev_frame = -1.0f;
    bool has_prev = false;
    int last_frame_count = 0;
    double clock = 0.0;
    std::unordered_map<std::string, Mat4> bone_world;
    FxFrame last_frame;

    // --- Diagnostics -------------------------------------------------------------------------
    void log(const std::string& msg) {
        if (logger) logger(msg);
    }

    void log_missing(const std::string& key, const std::string& display_name) {
        if (logged.insert(key).second) {
            log("FX asset not found: " + display_name);
            missing_assets.push_back(display_name);
        }
    }

    // --- Asset loading -----------------------------------------------------------------------
    bool call_provider(const std::string& name, std::vector<std::uint8_t>& out) {
        out.clear();
        if (!provider) return false;
        try {
            out = provider(name);
        } catch (...) {
            out.clear();
        }
        return !out.empty();
    }

    // .ptc/.eff loader with cache (loadAsset). `low_name` must already be lowercase.
    LoadedAsset load_asset(const std::string& low_name, const std::string& display_name) {
        const std::string key = base_name(low_name);
        auto it = asset_cache.find(key);
        if (it != asset_cache.end()) return it->second;

        LoadedAsset out;
        std::vector<std::uint8_t> bytes;
        bool present = false;
        try {
            present = call_provider(display_name, bytes);
        } catch (...) {
            present = false;
        }
        if (!present || bytes.size() < 1024u) {
            log_missing(key, display_name);
            ++failed_assets;
            asset_cache.emplace(key, out);
            return out;
        }
        const bool is_effect_magic = banner_contains(bytes, EFF_BANNER);
        const bool is_particle_magic = banner_contains(bytes, PTC_BANNER);
        if (ends_with(key, ".ptc") || is_particle_magic) {
            if (is_particle_magic) {
                PtcParseResult r = parse_ptc(bytes);
                if (r.ok()) {
                    out.ptc = std::make_shared<PtcFile>(std::move(*r.file));
                } else if (logged_parse.insert(key).second) {
                    log("FX parse failed: " + display_name + ": " + r.error);
                }
            } else if (is_effect_magic) {
                EffParseResult r = parse_eff(bytes);
                if (r.ok()) {
                    out.eff = std::make_shared<EffFile>(std::move(*r.file));
                } else if (logged_parse.insert(key).second) {
                    log("FX parse failed: " + display_name + ": " + r.error);
                }
            }
        }
        if (!out.ptc && !out.eff && (ends_with(key, ".eff") || is_effect_magic)) {
            if (is_effect_magic) {
                EffParseResult r = parse_eff(bytes);
                if (r.ok()) {
                    out.eff = std::make_shared<EffFile>(std::move(*r.file));
                } else if (logged_parse.insert(key).second) {
                    log("FX parse failed: " + display_name + ": " + r.error);
                }
            }
        }
        if (out.ptc || out.eff) {
            ++loaded_assets;
        } else {
            ++failed_assets;
        }
        asset_cache.emplace(key, out);
        return out;
    }

    // Texture existence check + raw-byte cache (loadTexture, without CPU decode).
    bool load_texture(const std::string& file_name) {
        const std::string key = base_name(file_name);
        auto it = tex_cache.find(key);
        if (it != tex_cache.end()) return !it->second.empty();
        std::vector<std::uint8_t> bytes;
        try {
            call_provider(file_name, bytes);
        } catch (...) {
            bytes.clear();
        }
        if (bytes.empty()) {
            ++missing_textures;
            if (logged.insert("tex:" + key).second) {
                log("FX texture not found: " + file_name);
                missing_assets.push_back(file_name);
            }
        }
        const bool present = !bytes.empty();
        tex_cache.emplace(key, std::move(bytes));
        return present;
    }

    // EFF mesh resource loader (loadMeshRes): .skn -> mshFileName/.msh, static bind pose,
    // SKN material textures; submeshes without a resolved texture are skipped.
    std::shared_ptr<const FxMeshRes> load_mesh_res(const std::string& skn_name) {
        if (skn_name.empty()) return nullptr;
        const std::string key = base_name(skn_name);
        auto it = mesh_cache.find(key);
        if (it != mesh_cache.end()) return it->second;

        std::shared_ptr<const FxMeshRes> res;
        bool failed = false;
        try {
            std::vector<std::uint8_t> skn_bytes;
            if (!call_provider(skn_name, skn_bytes)) {
                failed = true;
            } else {
                Skn skn;
                std::string err;
                if (!parse_skn(skn_bytes, skn, &err)) {
                    failed = true;
                } else {
                    std::string msh_name = clean_str(skn.mshFileName);
                    const std::size_t dot = skn_name.rfind('.');
                    const std::string derived =
                        (dot != std::string::npos && dot > 0 ? skn_name.substr(0, dot) : skn_name) + ".msh";
                    if (msh_name.empty()) msh_name = derived;
                    std::vector<std::uint8_t> msh_bytes;
                    if (!call_provider(msh_name, msh_bytes) && derived != msh_name) {
                        call_provider(derived, msh_bytes);
                    }
                    if (msh_bytes.empty()) {
                        failed = true;
                    } else {
                        Msh msh;
                        if (!parse_msh(msh_bytes, msh, &err)) {
                            failed = true;
                        } else {
                            auto subs = std::make_shared<FxMeshRes>();
                            const std::vector<SknEntry>& entries = skn.entries;
                            for (std::size_t mi = 0; mi < msh.meshes.size(); ++mi) {
                                const Mesh& mesh = msh.meshes[mi];
                                const MeshData& data = mesh.data;
                                if (data.vertexData.empty() || data.faceIndex.empty()) continue;
                                const std::vector<std::uint32_t> faces = build_faces(mesh);
                                if (faces.empty()) continue;
                                const std::vector<float>& v = data.vertexData;
                                const std::vector<float>& uv = data.uvData;
                                const std::size_t num_verts = v.size() / 3u;
                                const bool uv_ok = uv.size() >= num_verts * 2u;
                                const SknEntry* match = nullptr;
                                const std::string mesh_name = lower_ascii(trim_ascii(mesh.meshName));
                                for (const SknEntry& se : entries) {
                                    if (lower_ascii(trim_ascii(se.entryName)) == mesh_name) {
                                        match = &se;
                                        break;
                                    }
                                }
                                if (match == nullptr && mi < entries.size()) match = &entries[mi];
                                if (match == nullptr && !entries.empty()) match = &entries[0];
                                MeshMaterial mat;
                                if (match != nullptr) mat = mesh_material_from_entry(*match);
                                if (mat.skipSubmesh) continue; // CEtSkinInstance fAlpha <= FLT_EPSILON
                                FxSubMesh sm;
                                sm.pos.assign(faces.size() * 3u, 0.0f);
                                sm.uv.assign(faces.size() * 2u, 0.0f);
                                for (std::size_t i = 0; i < faces.size(); ++i) {
                                    const std::size_t vi = faces[i];
                                    if (vi >= num_verts) continue;
                                    sm.pos[i * 3u + 0] = v[vi * 3u + 0];
                                    sm.pos[i * 3u + 1] = v[vi * 3u + 1];
                                    sm.pos[i * 3u + 2] = v[vi * 3u + 2];
                                    if (uv_ok) {
                                        sm.uv[i * 2u + 0] = uv[vi * 2u + 0];
                                        sm.uv[i * 2u + 1] = uv[vi * 2u + 1];
                                    }
                                }
                                // CEtEffectMeshElement overrides ambient/diffuse with the element
                                // Color track, so SKN diffuse colour is not multiplied.
                                sm.dr = 1.0f;
                                sm.dg = 1.0f;
                                sm.db = 1.0f;
                                sm.da = mat.alpha;
                                const std::string fx_low = lower_ascii(mat.fxName);
                                sm.fx_name = mat.fxName;
                                sm.lit = fx_low.find("diffuse") != std::string::npos &&
                                         fx_low.find("flat") == std::string::npos &&
                                         fx_low.find("skybox") == std::string::npos;
                                // DiffuseUVScroll* FX meshes: scroll speeds + mask texture from the
                                // SKN parameters (game PS 102994 lines 161-173: mask.r scales the
                                // frac(scroll*time) UV offset, mask.a scales the diffuse alpha).
                                sm.scroll_mask = fx_low.find("diffuseuvscroll") != std::string::npos ||
                                                 fx_low.find("flatuvscroll") != std::string::npos;
                                if (sm.scroll_mask && match != nullptr) {
                                    if (const SknParameter* p = match->findParam("g_ScrollSpeedU")) sm.scroll_u = p->floatVal;
                                    if (const SknParameter* p = match->findParam("g_ScrollSpeedV")) sm.scroll_v = p->floatVal;
                                    if (const SknParameter* p = match->findParam("g_MaskTex")) {
                                        const std::string mn = clean_str(p->stringVal);
                                        if (!mn.empty() && load_texture(mn)) sm.mask_tex_name = mn;
                                    }
                                }
                                if (mat.diffuseTexName.empty()) continue; // missing texture: sm.tex == null -> skip
                                sm.tex_name = mat.diffuseTexName;
                                if (!load_texture(mat.diffuseTexName)) continue;
                                subs->push_back(std::move(sm));
                            }
                            if (!subs->empty()) {
                                res = subs;
                                ++loaded_meshes;
                            }
                        }
                    }
                }
            }
        } catch (...) {
            failed = true;
            res.reset();
        }
        if (!res && failed && logged.insert("mesh:" + key).second) {
            log("FX mesh load failed: " + skn_name);
        }
        mesh_cache.emplace(key, res);
        return res;
    }

    // --- Signal parsing (parseSignals) --------------------------------------------------
    std::vector<SignalSpawn> parse_signals(const std::vector<const ActAction*>& actions) const {
        std::vector<SignalSpawn> out;
        for (const ActAction* a : actions) {
            if (a == nullptr) continue;
            for (const ActSignal& s : a->signals) {
                const int si = s.signal_index;
                if (si == 79 || si == 80) {
                    SignalSpawn sp;
                    sp.signal_index = si;
                    sp.stop_signal = true;
                    sp.start_frame = s.start_frame;
                    sp.end_frame = s.end_frame;
                    sp.file_name = clean_str(s.string_at_slot(0));
                    sp.stop_immediate = (si == 79) || s.data_int(1) != 0;
                    out.push_back(std::move(sp));
                    continue;
                }
                if (si != 12 && si != 33 && si != 51) continue;
                const int start = s.start_frame;
                const int end = s.end_frame;
                if (end <= start) continue; // never fires (end == start)
                SignalSpawn sp;
                sp.signal_index = si;
                sp.start_frame = start;
                sp.end_frame = end;
                if (si == 12) {
                    sp.file_name = clean_str(s.string_at_slot(0));
                    if (sp.file_name.empty()) continue;
                    if (const auto v = s.vec3_at_slot(3)) sp.pos = *v;
                    if (const auto v = s.vec3_at_slot(9)) sp.rot = *v;
                    const std::string bone = clean_str(s.string_at_slot(10));
                    if (!bone.empty()) {
                        sp.has_bone = true;
                        sp.bone_name = normalize_bone_name(bone);
                    }
                    sp.scale = 1.0f + s.data_float(11);
                    const float aov = s.data_float(18);
                    sp.alpha_mul = aov > 0.0f ? aov : 1.0f;
                    sp.double_play = s.data_int(1) != 0;
                    sp.tracked = s.data_int(6) != 0;
                } else if (si == 33) {
                    sp.file_name = clean_str(s.string_at_slot(0));
                    if (sp.file_name.empty()) continue;
                    if (const auto v = s.vec3_at_slot(2)) sp.pos = *v;
                    if (const auto v = s.vec3_at_slot(5)) sp.rot = *v;
                    const std::string bone = clean_str(s.string_at_slot(6));
                    if (!bone.empty()) {
                        sp.has_bone = true;
                        sp.bone_name = normalize_bone_name(bone);
                    }
                    sp.scale = 1.0f + s.data_float(7);
                    sp.loop = s.data_int(4) != 0;
                    sp.tracked = s.data_int(3) != 0;
                    const float aov = s.data_float(17);
                    sp.alpha_mul = aov > 0.0f ? aov : 1.0f;
                } else {
                    sp.file_name = clean_str(s.string_at_slot(0));
                    if (sp.file_name.empty() || !ends_with(lower_ascii(sp.file_name), ".dds")) continue;
                    if (const auto v = s.vec3_at_slot(2)) sp.pos = {(*v)[0], 0.0f, (*v)[2]};
                    const float radius = s.data_float(1);
                    sp.decal_size = radius > 0.0f ? radius * 2.0f : 180.0f;
                    const float life = s.data_float(3);
                    sp.decal_life = life > 0.0f ? life * 60.0f : 60.0f;
                    sp.decal_appear = std::max(0.0f, s.data_float(9));
                    sp.decal_rot = static_cast<float>(to_rad(static_cast<double>(s.data_float(4))));
                    // CEtDecal::Render overrides SRCBLEND/DESTBLEND independently (0 = default).
                    const int src = s.data_int(7);
                    const int dst = s.data_int(8);
                    sp.src_blend = (src >= 1 && src <= 14) ? src - 1 : 4; // SRCALPHA
                    sp.dst_blend = (dst >= 1 && dst <= 14) ? dst - 1 : 5; // INVSRCALPHA
                }
                out.push_back(std::move(sp));
            }
        }
        return out;
    }

    // --- Particle creation (buildParticles / CreateEmitterBuffer) -----------------------
    void build_particles(const PtcFile& f, std::vector<ParticleDef>& out_particles, float& out_max_life) const {
        out_particles.clear();
        out_max_life = 0.0f;
        if (f.emitters.empty()) return;
        // Engine maxLife = max(nLifeDuration) only (minimum 1).
        float max_life = 1.0f;
        for (const PtcEmitter& e : f.emitters) {
            if (static_cast<float>(e.life_duration) > max_life) max_life = static_cast<float>(e.life_duration);
        }
        out_max_life = max_life;
        const float inv_sqrt3 = 0.57735026f;
        for (std::size_t ei = 0; ei < f.emitters.size(); ++ei) {
            const PtcEmitter& e = f.emitters[ei];
            int count = e.generate_count;
            if (count <= 0) continue;
            if (count > EffectSystem::kMaxParticlesPerEmitter) count = EffectSystem::kMaxParticlesPerEmitter;
            const int room = EffectSystem::kMaxParticlesPerInstance - static_cast<int>(out_particles.size());
            if (count > room) count = std::max(0, room);
            if (count <= 0) break;

            DnRandom rnd(fx_emitter_seed(e.random_seed, static_cast<int>(ei)));
            const std::array<float, 3> raw = {e.initiate_launch[0], e.initiate_launch[1], e.initiate_launch[2]};
            float ll = len3(raw[0], raw[1], raw[2]);
            std::array<float, 3> launch = raw;
            if (ll < 1e-6f) {
                launch[1] = 1.0f;
                ll = 1.0f;
            }
            launch[0] /= ll;
            launch[1] /= ll;
            launch[2] /= ll;
            // Reserved launch vectors: +/- normalize(1,1,1) => radial launch along the start offset.
            const bool radial_plus = std::fabs(raw[0] - inv_sqrt3) < 1e-4f &&
                                     std::fabs(raw[1] - inv_sqrt3) < 1e-4f &&
                                     std::fabs(raw[2] - inv_sqrt3) < 1e-4f;
            const bool radial_minus = std::fabs(raw[0] + inv_sqrt3) < 1e-4f &&
                                      std::fabs(raw[1] + inv_sqrt3) < 1e-4f &&
                                      std::fabs(raw[2] + inv_sqrt3) < 1e-4f;
            const float spread = std::max(0.0f, e.initiate_launch[3]);
            for (int i = 0; i < count; ++i) {
                ParticleDef p;
                p.em = &e;
                p.birth = static_cast<float>(e.beginning_time) * static_cast<float>(i) / static_cast<float>(count);
                p.life = std::max(1.0f, static_cast<float>(e.life_duration));
                // Start offset inside the inner/outer radius box (CreateEmitterBuffer 181-196).
                float nx = rnd.next_float() * 2.0f - 1.0f;
                float ny = rnd.next_float() * 2.0f - 1.0f;
                float nz = rnd.next_float() * 2.0f - 1.0f;
                float nl = len3(nx, ny, nz);
                if (nl < 1e-6f) {
                    nx = 0.0f;
                    ny = 1.0f;
                    nz = 0.0f;
                    nl = 1.0f;
                }
                nx /= nl;
                ny /= nl;
                nz /= nl;
                const auto& in = e.start_inner_radius;
                const auto& out = e.start_outer_radius;
                const float bx = lerp(in[0], out[0], rnd.next_float());
                const float by = lerp(in[1], out[1], rnd.next_float());
                const float bz = lerp(in[2], out[2], rnd.next_float());
                float off[3] = {0.0f, 0.0f, 0.0f};
                float base_normal[3] = {0.0f, 1.0f, 0.0f};
                const float bl = len3(bx, by, bz);
                if (bl > 1e-6f) {
                    const float fx = (bx / bl) * nx;
                    const float fy = (by / bl) * ny;
                    const float fz = (bz / bl) * nz;
                    const float fl = len3(fx, fy, fz);
                    if (fl > 1e-6f) {
                        base_normal[0] = fx / fl;
                        base_normal[1] = fy / fl;
                        base_normal[2] = fz / fl;
                        off[0] = base_normal[0] * bx;
                        off[1] = base_normal[1] * by;
                        off[2] = base_normal[2] * bz;
                    }
                }
                p.ox = off[0];
                p.oy = off[1];
                p.oz = off[2];
                std::array<float, 3> dir;
                if (radial_plus) {
                    dir = {base_normal[0], base_normal[1], base_normal[2]};
                } else if (radial_minus) {
                    dir = {-base_normal[0], -base_normal[1], -base_normal[2]};
                } else {
                    dir = spread_dir(launch, spread, rnd);
                }
                p.dx = dir[0];
                p.dy = dir[1];
                p.dz = dir[2];
                // Speed range works with reversed min/max.
                p.speed = e.speed_min + rnd.next_float() * (e.speed_max - e.speed_min);
                const float rate = static_cast<float>(e.size_adjust_rate) / 100.0f;
                p.size_mul = 1.0f + (rnd.next_float() * 2.0f - 1.0f) * rate;
                // Engine: spin = (bUseRandomSpin || rand%2) ? +1 : -1 (short-circuit RNG call).
                p.spin_sign = (e.use_random_spin || rnd.next_bool()) ? 1.0f : -1.0f;
                out_particles.push_back(p);
            }
        }
    }

    void build_eff(Instance& inst) {
        const EffFile& f = *inst.eff;
        float total = static_cast<float>(std::max(0, f.total_frame));
        if (total <= 0.0f) {
            for (const EffElement& e : f.elements) total = std::max(total, static_cast<float>(e.end_frame));
        }
        inst.duration_frames = total;
        inst.sub_ptcs.clear();
        for (const EffElement& e : f.elements) {
            if (e.type != EFF_TYPE_PARTICLE) continue;
            if (trim_ascii(e.file_name).empty()) continue;
            const std::string low = lower_ascii(e.file_name);
            if (!ends_with(low, ".ptc")) continue;
            const LoadedAsset o = load_asset(low, e.file_name);
            if (!o.ptc) continue;
            SubPtc sp;
            sp.start_frame = e.start_frame;
            sp.end_frame = e.end_frame;
            sp.file_name = e.file_name;
            sp.ptc = o.ptc;
            build_particles(*o.ptc, sp.particles, sp.max_life);
            if (sp.particles.empty()) continue;
            inst.sub_ptcs.push_back(std::move(sp));
        }
    }

    // --- Spawn / stop ------------------------------------------------------------------------
    void spawn(const SignalSpawn& sp, float trigger_frame) {
        if (active.size() >= static_cast<std::size_t>(EffectSystem::kMaxActiveInstances)) return;
        const std::string low = lower_ascii(sp.file_name);
        Instance inst;
        inst.signal_index = sp.signal_index;
        inst.file_name = sp.file_name;
        inst.trigger_frame = trigger_frame;
        inst.has_bone = sp.has_bone;
        inst.bone_name = sp.bone_name;
        inst.tracked = sp.tracked;
        inst.pos = sp.pos;
        inst.rot = sp.rot;
        inst.scale = sp.scale;
        inst.alpha_mul = sp.alpha_mul;
        inst.loop = sp.loop;
        inst.double_play = sp.double_play;
        inst.decal_size = sp.decal_size;
        inst.decal_rot = sp.decal_rot;
        inst.decal_life = sp.decal_life;
        inst.decal_appear = sp.decal_appear;
        inst.blend_op = sp.blend_op;
        inst.src_blend = sp.src_blend;
        inst.dst_blend = sp.dst_blend;
        if (ends_with(low, ".ptc")) {
            const LoadedAsset o = load_asset(low, sp.file_name);
            if (o.ptc) {
                inst.ptc = o.ptc;
                build_particles(*inst.ptc, inst.particles, inst.ptc_max_life);
                if (inst.particles.empty()) return;
                // SIG12 data[1] == 0: visible for maxLife; != 0: plays twice (2 * maxLife).
                inst.duration_frames = inst.ptc_max_life * (inst.double_play ? 2.0f : 1.0f);
                if (inst.duration_frames <= 0.0f) return;
                active.push_back(std::move(inst));
            } else if (o.eff) {
                inst.eff = o.eff;
                build_eff(inst);
                if (inst.duration_frames <= 0.0f) return;
                active.push_back(std::move(inst));
            }
        } else if (ends_with(low, ".eff")) {
            const LoadedAsset o = load_asset(low, sp.file_name);
            if (o.eff) {
                inst.eff = o.eff;
                build_eff(inst);
                if (inst.duration_frames <= 0.0f) return;
                active.push_back(std::move(inst));
            }
        } else if (ends_with(low, ".dds") && sp.signal_index == 51) {
            // Signal-51 ground decal: only spawns when the texture resolves.
            if (!load_texture(sp.file_name)) return;
            inst.duration_frames = std::max(1.0f, sp.decal_life);
            active.push_back(std::move(inst));
        }
    }

    // Signal 79 (STE_Particle_LoopEnd, immediate) / 80 (STE_FX_LoopEnd, fade over totalFrame).
    void apply_stop(const SignalSpawn& sp) {
        const std::string target = base_name(sp.file_name);
        if (target.empty()) return;
        for (int i = static_cast<int>(active.size()) - 1; i >= 0; --i) {
            Instance& inst = active[static_cast<std::size_t>(i)];
            if (base_name(inst.file_name) != target) continue;
            if (sp.stop_immediate) {
                active.erase(active.begin() + i);
            } else if (inst.fade_frames_total <= 0.0f) {
                inst.loop = false;
                inst.fade_frames_total = std::max(
                    1.0f, inst.eff && inst.eff->total_frame > 0 ? static_cast<float>(inst.eff->total_frame)
                                                                 : inst.duration_frames);
                inst.fade_frames_left = inst.fade_frames_total;
                inst.fade_mul = 1.0f;
                inst.fade_stop_frame = static_cast<float>(sp.start_frame);
            }
        }
    }

    // --- Transforms --------------------------------------------------------------------------
    // makeSpawnXf: ACT local rotation on the (bone) basis + bone attachment offsets.
    SpawnXf make_spawn_xf(const Instance& inst) const {
        SpawnXf xf;
        const std::array<float, 3>& p = inst.pos;
        std::array<float, 9> basis{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
        float tx = p[0], ty = p[1], tz = p[2];
        if (inst.has_bone && !bone_world.empty()) {
            auto it = bone_world.find(inst.bone_name);
            if (it != bone_world.end()) {
                const Mat4& m = it->second;
                const std::array<float, 9> bm = {m[0], m[4], m[8], m[1], m[5], m[9], m[2], m[6], m[10]};
                basis = bm;
                if (inst.tracked) {
                    // Tracked: offsets are rotated by the bone basis and added to bone translation.
                    tx = bm[0] * p[0] + bm[1] * p[1] + bm[2] * p[2] + m[12];
                    ty = bm[3] * p[0] + bm[4] * p[1] + bm[5] * p[2] + m[13];
                    tz = bm[6] * p[0] + bm[7] * p[1] + bm[8] * p[2] + m[14];
                } else {
                    // Untracked: offset in actor basis + bone translation.
                    tx = m[12] + p[0];
                    ty = m[13] + p[1];
                    tz = m[14] + p[2];
                }
            }
        }
        basis = apply_act_rot(basis, inst.rot);
        xf.basis = basis;
        xf.ox = tx;
        xf.oy = ty;
        xf.oz = tz;
        return xf;
    }

    // --- Evaluation --------------------------------------------------------------------------
    void evaluate_ptc(const std::vector<ParticleDef>& particles, float age, const SpawnXf& xf,
                      const EffElement* elem, float elem_tick, const std::array<float, 4>* elem_tint,
                      float alpha_mul, float effect_scale, FxFrame& out) {
        for (const ParticleDef& p : particles) {
            const PtcEmitter& e = *p.em;
            // Emitter is skipped after 2 * lifeDuration ticks (EtBillboardEffectData.cpp:329).
            if (age >= static_cast<float>(e.life_duration) * 2.0f) continue;
            const float a = age - p.birth;
            if (a < 0.0f || a >= p.life) continue;
            const float orig = a / p.life; // fOriginalTime, 0..1
            float cr = 1.0f, cg = 1.0f, cb = 1.0f, ca = 1.0f, scale = 1.0f;
            if (e.has_complete_tracks()) {
                if (const auto c = e.color_track.sample(orig); c && c->components >= 3) {
                    cr = c->value[0];
                    cg = c->value[1];
                    cb = c->value[2];
                }
                if (const auto c = e.alpha_track.sample(orig)) ca = c->value[0];
                if (const auto c = e.scale_track.sample(orig)) scale = c->value[0];
            }
            if (elem_tint != nullptr) {
                cr *= (*elem_tint)[0];
                cg *= (*elem_tint)[1];
                cb *= (*elem_tint)[2];
                ca *= (*elem_tint)[3];
            }
            ca *= alpha_mul;
            // No alpha-based culling: SRCCOLOR/ONE blends ignore alpha and must draw RGB.
            const float size = scale * p.size_mul * effect_scale;
            if (size <= 0.0f) continue;
            // Resist/oppose: motion time tc is slowed after opposeTime (Particle.fx:122-132).
            float tc;
            if (orig > e.oppose_time) {
                tc = (orig - (orig - e.oppose_time) * e.oppose_scale) * (p.life / 60.0f);
            } else {
                tc = orig * (p.life / 60.0f);
            }
            float fx = p.dx * p.speed * tc;
            float fy = p.dy * p.speed * tc;
            float fz = p.dz * p.speed * tc;
            // Gravity: pow(fallSpeed * effectScale, tc/2 + 1) * rawFallVec * tc (Particle.fx:135).
            const float grav_base = e.fall_speed * effect_scale;
            if (grav_base > 0.0f) {
                const float gv = static_cast<float>(std::pow(static_cast<double>(grav_base),
                                                           static_cast<double>(tc * 0.5f + 1.0f)));
                fx += gv * e.fall_vector[0] * tc;
                fy += gv * e.fall_vector[1] * tc;
                fz += gv * e.fall_vector[2] * tc;
            }
            float lx = p.ox + fx;
            float ly = p.oy + fy;
            float lz = p.oz + fz;
            if (elem != nullptr) {
                // Nested PTC inside an EFF element: element transform (uniform scale only).
                const std::array<float, 3> ep = elem_pos(*elem, elem_tick);
                const std::array<float, 9> em = elem_basis(*elem, elem_tick);
                const float es = elem_scale_uniform(*elem, elem_tick);
                const float ex = ep[0] + (em[0] * lx + em[1] * ly + em[2] * lz) * es;
                const float ey = ep[1] + (em[3] * lx + em[4] * ly + em[5] * lz) * es;
                const float ez = ep[2] + (em[6] * lx + em[7] * ly + em[8] * lz) * es;
                lx = ex;
                ly = ey;
                lz = ez;
            }
            float w[3];
            xf.point(lx, ly, lz, w);
            // Rotation uses fOriginalTime and the per-particle spin sign (Particle.fx:126).
            const float deg = e.rotate_start + (e.rotate_end - e.rotate_start) * orig;
            const float rot = static_cast<float>(to_rad(static_cast<double>(deg))) * p.spin_sign;
            FxSprite s;
            s.x = w[0];
            s.y = w[1];
            s.z = w[2];
            s.size = size;
            s.rot = rot;
            // Color tracks can be HDR-ish / additive; keep full range, alpha clamped 0..1.
            s.r = clamp_range(cr, 0.0f, 4.0f);
            s.g = clamp_range(cg, 0.0f, 4.0f);
            s.b = clamp_range(cb, 0.0f, 4.0f);
            s.a = clamp01(ca);
            s.tex_name = e.texture_name;
            if (!load_texture(e.texture_name)) continue;
            s.blend_op = clamp_int(e.blend_op, 0, 4);
            s.src_blend = clamp_int(e.src_blend, 0, 10);
            s.dst_blend = clamp_int(e.dest_blend, 0, 10);
            s.y_billboard = e.use_y_billboard;
            s.bump = e.use_bump_effect_texture;
            out.sprites.push_back(std::move(s));
            ++out.particle_count;
            if (out.sprites.size() > static_cast<std::size_t>(EffectSystem::kMaxSpritesPerFrame)) return;
        }
    }

    void evaluate_decal(const Instance& inst, float age, const SpawnXf& xf, FxFrame& out) {
        if (!load_texture(inst.file_name)) return;
        FxSprite s;
        s.x = xf.ox;
        s.y = xf.oy + 1.0f; // CEtDecal fBiasY = terrain height + 1.0
        s.z = xf.oz;
        s.size = inst.decal_size;
        const float actor_yaw_deg = static_cast<float>(std::atan2(xf.basis[2], xf.basis[8]) * (180.0 / kPiD));
        // CEtDecal::Update applies Rz(theta) to WORLD->UV; negate for the ground quad orientation.
        s.rot = -(static_cast<float>(to_rad(static_cast<double>(actor_yaw_deg))) + inst.decal_rot);
        s.ground = true;
        s.r = s.g = s.b = 1.0f;
        // Linear fade-in over appearTime, then linear fade-out over the final 0.5 s.
        const float t_sec = age / 60.0f;
        const float life_sec = std::max(0.001f, inst.decal_life / 60.0f);
        float alpha = 1.0f;
        if (inst.decal_appear > 0.0f && t_sec < inst.decal_appear) alpha = clamp01(t_sec / inst.decal_appear);
        const float rem = life_sec - t_sec;
        if (rem <= 0.5f) alpha = clamp01(rem / 0.5f);
        s.a = alpha * inst.fade_mul;
        s.tex_name = inst.file_name;
        s.blend_op = inst.blend_op;
        s.src_blend = inst.src_blend;
        s.dst_blend = inst.dst_blend;
        out.sprites.push_back(std::move(s));
        ++out.decal_count;
    }

    void evaluate_eff(const Instance& inst, float age, const SpawnXf& xf, FxFrame& out) {
        const EffFile& f = *inst.eff;
        if (f.elements.empty()) return;
        const float total = std::max(1.0f, static_cast<float>(f.total_frame));
        const float ef = std::fmod(age, total); // loop per instance lifetime
        for (const EffElement& e : f.elements) {
            if (e.end_frame <= e.start_frame) continue;
            if (ef < static_cast<float>(e.start_frame) || ef >= static_cast<float>(e.end_frame)) continue;
            const float span = std::max(1.0f, static_cast<float>(e.end_frame - e.start_frame - 1));
            const float tn = clamp01((ef - static_cast<float>(e.start_frame)) / span);
            const float tt = ef - static_cast<float>(e.start_frame); // frame-index time for pos/rot
            const std::array<float, 3> col = e.color_track.sample_vec3(tn, {1.0f, 1.0f, 1.0f});
            const float alpha = clamp01(e.alpha_track.sample_scalar(tn, 1.0f));
            if (e.type == EFF_TYPE_PARTICLE) {
                for (const SubPtc& sp : inst.sub_ptcs) {
                    if (sp.start_frame != e.start_frame || sp.end_frame != e.end_frame) continue;
                    if (base_name(sp.file_name) != base_name(e.file_name)) continue;
                    float local_age = ef - static_cast<float>(e.start_frame);
                    if (e.loop != 0 && sp.max_life > 0.0f) {
                        local_age = std::fmod(local_age, sp.max_life);
                    } else if (local_age >= sp.max_life * 2.0f) {
                        continue;
                    }
                    const std::array<float, 4> tint = {col[0], col[1], col[2],
                                                       alpha * inst.alpha_mul * inst.fade_mul};
                    evaluate_ptc(sp.particles, local_age, xf, &e, ef, &tint, 1.0f, inst.scale, out);
                }
            } else if (e.type == EFF_TYPE_MESH) {
                if (alpha <= 0.002f) continue;
                const std::shared_ptr<const FxMeshRes> res = load_mesh_res(e.file_name);
                if (!res || res->empty()) continue;
                const std::array<float, 3> ep = sample_position(e, tt);
                // CEtMeshElementData::CalcWorldMat: fScale = 1; multiplied by scaleTrack * ACT scale
                // only when the EFF Scale track has keys.
                float sc = 1.0f;
                if (const auto sv = e.scale_track.sample(tn)) sc = sv->value[0] * inst.scale;
                float sx = sc, sy = sc, sz = sc;
                if (e.has_scale_axis_tracks) {
                    sx *= e.scale_axis_tracks[0].sample_scalar(tn, 1.0f);
                    sy *= e.scale_axis_tracks[1].sample_scalar(tn, 1.0f);
                    sz *= e.scale_axis_tracks[2].sample_scalar(tn, 1.0f);
                }
                const std::array<float, 3> rot = e.rotation_track.sample_vec3(tt, {0.0f, 0.0f, 0.0f});
                // EFF rotation track: D3DX YawPitchRoll(x,y,z) = Ry(yaw) Rx(pitch) Rz(roll).
                const std::array<float, 9> elem_r = rot_basis(rot);
                FxMeshDraw d;
                d.name = e.file_name;
                d.subs = res;
                float wp[3];
                xf.point(ep[0], ep[1], ep[2], wp);
                d.tx = wp[0];
                d.ty = wp[1];
                d.tz = wp[2];
                const std::array<float, 9> basis = mul3(xf.basis, elem_r);
                d.basis = {basis[0] * sx, basis[1] * sy, basis[2] * sz,
                           basis[3] * sx, basis[4] * sy, basis[5] * sz,
                           basis[6] * sx, basis[7] * sy, basis[8] * sz};
                d.r = clamp_range(col[0], 0.0f, 4.0f);
                d.g = clamp_range(col[1], 0.0f, 4.0f);
                d.b = clamp_range(col[2], 0.0f, 4.0f);
                d.a = clamp01(alpha * inst.alpha_mul * inst.fade_mul);
                if (e.blend_op >= 1 && e.blend_op <= 5) {
                    d.blend_op = e.blend_op - 1;
                    d.src_blend = clamp_int(e.src_blend - 1, 0, 15);
                    d.dst_blend = clamp_int(e.dest_blend - 1, 0, 15);
                } else {
                    d.blend_op = 0;
                    d.src_blend = 4;
                    d.dst_blend = 5;
                }
                d.billboard = (e.fixed_axis != 0 || e.view_axis != 0);
                d.view_axis = e.view_axis;
                d.fixed_axis = e.fixed_axis;
                d.tiling_mode = e.tiling_mode != 0;
                if (d.billboard) {
                    d.sx = sx;
                    d.sy = sy;
                    d.sz = sz;
                    // FixedAxis=4/ViewAxis=0 full billboard: element rotation does not roll the card.
                    d.roll = (e.view_axis == 0 && e.fixed_axis == 4)
                                 ? 0.0f
                                 : static_cast<float>(to_rad(static_cast<double>(rot[2])));
                }
                out.meshes.push_back(std::move(d));
            }
        }
    }

    // evaluate(frame): advances fade, culls dead instances, builds the snapshot.
    FxFrame evaluate(float frame) {
        FxFrame out;
        out.clock_frame = frame;
        if (active.empty()) return out;
        bool need_bones = false;
        for (const Instance& in : active) {
            if (in.has_bone) {
                need_bones = true;
                break;
            }
        }
        if (need_bones) {
            if (ani != nullptr && !ani->compound) {
                bone_world = compute_world_matrices(*ani, anim_index, frame);
            } else {
                bone_world.clear();
            }
        }
        for (int idx = static_cast<int>(active.size()) - 1; idx >= 0; --idx) {
            Instance& inst = active[static_cast<std::size_t>(idx)];
            // Both ANI and effect timelines are 60 fps (client CDnActionBase fps = 60).
            const float age = frame - inst.trigger_frame;
            if (age < 0.0f) continue;
            if (inst.fade_frames_total > 0.0f) {
                // Timeline-based fade: first decrement happens at the stop frame ((T-1)/T,
                // matching the reference 60 fps per-frame countdown) but large/irregular
                // frame steps scale by elapsed frames, not by evaluate() call count.
                const float elapsed = frame - (inst.fade_stop_frame - 1.0f);
                inst.fade_frames_left = std::max(0.0f, inst.fade_frames_total - elapsed);
                inst.fade_mul = clamp01(inst.fade_frames_left / std::max(1.0f, inst.fade_frames_total));
                if (inst.fade_mul <= 0.0f) {
                    active.erase(active.begin() + idx);
                    continue;
                }
            }
            if (!(inst.loop && inst.eff) && inst.fade_frames_left <= 0.0f && age >= inst.duration_frames) {
                active.erase(active.begin() + idx);
                continue;
            }
            ++out.active_instances;
            const float alpha = inst.alpha_mul * inst.fade_mul;
            const SpawnXf xf = make_spawn_xf(inst);
            if (inst.ptc) {
                evaluate_ptc(inst.particles, age, xf, nullptr, 0.0f, nullptr, alpha, inst.scale, out);
                // data[1] != 0: a second billboard instance plays at tick - maxLife once tick >= maxLife.
                if (inst.double_play && age >= inst.ptc_max_life) {
                    evaluate_ptc(inst.particles, age - inst.ptc_max_life, xf, nullptr, 0.0f, nullptr, alpha,
                                 inst.scale, out);
                }
            } else if (!inst.eff) {
                evaluate_decal(inst, age, xf, out);
            }
            if (inst.eff) evaluate_eff(inst, age, xf, out);
        }
        return out;
    }

    // --- Clock / triggers --------------------------------------------------------------------
    void clear_runtime() {
        active.clear();
        prev_frame = -1.0f;
        has_prev = false;
        bone_world.clear();
    }

    void trigger_crossing(float from_exclusive, float to_inclusive) {
        for (const SignalSpawn& sp : signals) {
            const float sf = static_cast<float>(sp.start_frame);
            if (sf > from_exclusive && sf <= to_inclusive) {
                if (sp.stop_signal) {
                    apply_stop(sp);
                } else {
                    spawn(sp, sf);
                }
            }
        }
    }

    bool same_actions(const std::vector<const ActAction*>& actions) const noexcept {
        if (actions.size() != last_actions.size()) return false;
        for (std::size_t i = 0; i < actions.size(); ++i) {
            if (actions[i] != last_actions[i]) return false;
        }
        return true;
    }

    FxFrame update(float frame, int anim_frame_count) {
        int afc = anim_frame_count;
        if (afc <= 0) afc = last_frame_count > 0 ? last_frame_count : 1;
        if (frame < 0.0f) frame = 0.0f;
        const bool wrapped = has_prev && frame + 0.5f < prev_frame;
        if (last_frame_count != afc) {
            active.clear();
            has_prev = false;
            last_frame_count = afc;
        }
        if (wrapped) {
            active.clear();
            has_prev = false;
        }
        if (!has_prev) {
            // Fresh start / seek: trigger every signal whose start frame has been reached.
            trigger_crossing(-1.0f, frame);
            has_prev = true;
        } else if (frame > prev_frame) {
            trigger_crossing(prev_frame, frame);
        }
        prev_frame = frame;
        last_frame = evaluate(frame);
        return last_frame;
    }

    void reset_state() {
        clear_runtime();
        clock = 0.0;
        last_frame.clear();
    }
};

// =================================================================================================
// EffectSystem
// =================================================================================================
EffectSystem::EffectSystem() : impl_(std::make_unique<Impl>()) {}
EffectSystem::~EffectSystem() = default;
EffectSystem::EffectSystem(EffectSystem&&) noexcept = default;
EffectSystem& EffectSystem::operator=(EffectSystem&&) noexcept = default;

void EffectSystem::set_asset_provider(EffectAssetProvider provider) {
    Impl& m = *impl_;
    m.provider = std::move(provider);
    // A new provider invalidates cached lookups (live instances keep their shared assets).
    m.asset_cache.clear();
    m.mesh_cache.clear();
    m.tex_cache.clear();
    m.logged.clear();
    m.logged_parse.clear();
    m.missing_assets.clear();
    m.loaded_assets = 0;
    m.failed_assets = 0;
    m.loaded_meshes = 0;
    m.missing_textures = 0;
}

void EffectSystem::set_logger(EffectLogger logger) { impl_->logger = std::move(logger); }

void EffectSystem::set_base_dir(std::string prefer_dir) { impl_->base_dir = std::move(prefer_dir); }

void EffectSystem::set_animation(const Ani* ani, int anim_index) {
    impl_->ani = ani;
    impl_->anim_index = anim_index;
}

void EffectSystem::set_actions(std::vector<const ActAction*> actions) {
    Impl& m = *impl_;
    if (m.same_actions(actions)) return;
    m.last_actions = std::move(actions);
    m.signals = m.parse_signals(m.last_actions);
    m.reset_state();
}

void EffectSystem::reset() { impl_->reset_state(); }

FxFrame EffectSystem::set_time(float frame, int anim_frame_count) {
    Impl& m = *impl_;
    m.reset_state();
    m.clock = frame;
    return m.update(frame, anim_frame_count);
}

FxFrame EffectSystem::update(float frame, int anim_frame_count) {
    Impl& m = *impl_;
    m.clock = frame;
    return m.update(frame, anim_frame_count);
}

FxFrame EffectSystem::advance(float dt_seconds, float override_frame, int anim_frame_count) {
    Impl& m = *impl_;
    if (override_frame >= 0.0f) {
        m.clock = static_cast<double>(override_frame);
        return update(override_frame, anim_frame_count);
    }
    double dt = static_cast<double>(dt_seconds);
    if (!(dt > 0.0)) dt = 0.0;
    if (dt > 0.25) dt = 0.25; // app timer cap
    m.clock += dt * static_cast<double>(kFps);
    return update(static_cast<float>(m.clock), anim_frame_count);
}

FxFrame EffectSystem::evaluate(float frame) {
    DNTOOLS_TRACY_ZONE_N("EffectSystem.evaluate");
    Impl& m = *impl_;
    m.last_frame = m.evaluate(frame);
    return m.last_frame;
}

const FxFrame& EffectSystem::frame() const { return impl_->last_frame; }
float EffectSystem::clock() const { return static_cast<float>(impl_->clock); }
int EffectSystem::active_instance_count() const { return static_cast<int>(impl_->active.size()); }

std::vector<std::string> EffectSystem::active_instance_names() const {
    std::vector<std::string> out;
    out.reserve(impl_->active.size());
    for (const Instance& inst : impl_->active) out.push_back(inst.file_name);
    return out;
}
int EffectSystem::signal_count() const { return static_cast<int>(impl_->signals.size()); }
const std::vector<std::string>& EffectSystem::missing_assets() const { return impl_->missing_assets; }
int EffectSystem::loaded_effect_asset_count() const { return impl_->loaded_assets; }
int EffectSystem::failed_effect_asset_count() const { return impl_->failed_assets; }
int EffectSystem::loaded_mesh_asset_count() const { return impl_->loaded_meshes; }

int EffectSystem::loaded_texture_count() const {
    int n = 0;
    for (const auto& kv : impl_->tex_cache) {
        if (!kv.second.empty()) ++n;
    }
    return n;
}

int EffectSystem::missing_texture_count() const { return impl_->missing_textures; }

const std::vector<std::uint8_t>& EffectSystem::texture_bytes(const std::string& name) const {
    Impl& m = *impl_;
    const std::string key = base_name(name);
    auto it = m.tex_cache.find(key);
    if (it == m.tex_cache.end()) {
        m.load_texture(name);
        it = m.tex_cache.find(key);
    }
    static const std::vector<std::uint8_t> kEmpty;
    return it == m.tex_cache.end() ? kEmpty : it->second;
}

bool EffectSystem::has_texture(const std::string& name) const {
    const std::vector<std::uint8_t>& b = texture_bytes(name);
    return !b.empty();
}

} // namespace dnt::viewers
