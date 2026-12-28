#ifndef DNT_VIEWERS_EFFECT_SYSTEM_HPP
#define DNT_VIEWERS_EFFECT_SYSTEM_HPP

// ACT-driven particle (.ptc) and effect (.eff) runtime for the 3D viewer.
//
// C++20 runtime for ACT-driven effects (EffectSystem, see
// the Dragon Nest client ACT/effect runtime).
//
// The runtime is fed by zero or more ACT actions (typically ActLibrary::find_actions() for the
// selected ANI animation, or one pinned action).  It spawns .ptc / .eff / .dds-decal instances
// when the playhead crosses an ACT signal's startFrame, simulates them deterministically at the
// client's 60 fps timeline, and produces a render-ready snapshot (FxFrame):
//
//   - FxSprite   : camera-facing particle quads + signal-51 ground decals, in raw model space
//   - FxMeshDraw : EFF mesh element instances (static .skn/.msh binds + transform)
//   - FxFrame    : stats (activeInstances / particleCount / meshCard count / decal count)
//
// Signal mapping (verified against the client):
//   sig 12 : .ptc particle      str0=file, vec3 3=pos, vec3 9=rot(deg x,y,z), str10=bone,
//                               f11=scale(+1), i1=doublePlay, i6=tracked, f18=alpha override
//   sig 33 : .eff effect        str0=file, vec3 2=pos, vec3 5=rot, str6=bone,
//                               f7=scale(+1), i3=tracked, i4=loop, f17=master alpha
//   sig 51 : .dds ground decal  str0=file, vec3 2=pos(x,z), f1=radius, f3=life(s), f4=rotate(deg),
//                               i7/i8=D3D blend (1-based), f9=appear(s)
//   sig 79 : stop immediately (STE_Particle_LoopEnd); sig 80: stop+fade linearly over the
//            effect's totalFrame (i1 != 0 -> immediate)
//   Spawns are NOT deduplicated (same-frame duplicate signals layer, like the client).
//
// Determinism / clock:
//   - the 48-bit LCG PRNG is reproduced bit-exactly for particle creation; all
//     randomness happens at spawn time in build_particles().
//   - Triggers fire once when the playhead enters [startFrame, endFrame) (startFrame crossing);
//     endFrame does not stop an effect - lifetime comes from the asset (PTC maxLife, EFF
//     totalFrame) or the loop flag.
//   - update(frame) implements the EffectSystem.update() semantics: first call after
//     reset() fires every signal with startFrame <= frame (seek), later increases fire only the
//     crossed signals, a backward jump (frame + 0.5 < prevFrame, loop wrap) clears live
//     instances and re-fires, and an anim_frame_count change clears and re-fires.
//   - reset() clears live instances; the same sequence of update() calls then reproduces the
//     same spawns and snapshot.
//
// Asset resolution: every .ptc/.eff/.dds/.skn/.msh lookup goes through the caller-supplied
// EffectAssetProvider (raw bytes by file name, empty vector = missing).  Results are cached by
// lowercased basename (like baseName()), missing/parse-failed assets are logged once via
// the optional logger and skipped.  Texture existence is validated by non-empty provider bytes
// (the renderer decodes DDS and skips batches that fail to decode).
//
// Threading: not thread-safe; use from the thread that owns the GL/D3D context.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

struct ActAction;
struct Ani;

// Raw bytes of an asset referenced by name (as stored in ACT/EFF/PTC). Empty vector = missing.
using EffectAssetProvider = std::function<std::vector<std::uint8_t>(const std::string& file_name)>;
// Diagnostic sink ("FX asset not found: ...", "FX parse failed: ...", "FX texture not found: ...").
using EffectLogger = std::function<void(const std::string& message)>;

// Camera-facing particle quad or ground decal in raw model space (canvas of the scene model;
// the renderer normalizes with the scene bounds like GlMeshRenderer.drawEffects).
struct FxSprite {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    float size = 0.0f;
    float rot = 0.0f; // radians
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    std::string tex_name;
    // Zero-based D3D9 blend enums: op 0 ADD/1 SUBTRACT/2 REVSUBTRACT/3 MIN/4 MAX;
    // src/dst 0 ZERO, 1 ONE, 2 SRCCOLOR, 3 INVSRCCOLOR, 4 SRCALPHA, 5 INVSRCALPHA, ...
    int blend_op = 0;
    int src_blend = 4; // SRCALPHA
    int dst_blend = 5; // INVSRCALPHA
    bool y_billboard = false; // upright Y-axis billboard (particles)
    bool ground = false;      // horizontal XZ ground decal (signal 51), never camera-facing
    bool bump = false;        // back-buffer refraction (fs_particle_bump)
};

// One EFF mesh-element submesh: static bind-pose triangles with its own material.
struct FxSubMesh {
    std::vector<float> pos; // expanded triangle list, 9 floats per triangle (x,y,z * 3)
    std::vector<float> uv;  // 6 floats per triangle (u,v * 3)
    std::string tex_name;
    std::string fx_name; // SKN material shader filename (e.g. "Flat.fx", "DiffuseUVScroll.fx")
    float dr = 1.0f, dg = 1.0f, db = 1.0f, da = 1.0f;
    bool lit = false; // Diffuse.fx effect mesh needs lighting; Flat.fx does not
    // DiffuseUVScroll* materials (game PS 102994 / PS 103239): the diffuse UV is offset by
    // frac(scroll * time) and the mask texture's channels modulate scroll (R) and alpha (A).
    // SKN params: g_ScrollSpeedU, g_ScrollSpeedV, g_MaskTex.
    float scroll_u = 0.0f;
    float scroll_v = 0.0f;
    bool scroll_mask = false;
    std::string mask_tex_name; // g_MaskTex (empty when absent/unresolvable)
};

// Cached submeshes of one EFF mesh resource, shared by all FxMeshDraw instances (cheap copies).
using FxMeshRes = std::vector<FxSubMesh>;

// Static effect mesh (.skn/.msh) instance transform for one frame.
struct FxMeshDraw {
    std::shared_ptr<const FxMeshRes> subs;
    std::string name; // EFF element file name (.skn)
    float tx = 0.0f, ty = 0.0f, tz = 0.0f; // origin (raw model space)
    // Row-major 3x3 local -> world basis (point p = basis * p + t; FxMeshDraw.basis).
    std::array<float, 9> basis{1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    int blend_op = 0;
    int src_blend = 4;
    int dst_blend = 5;
    bool billboard = false; // view-aligned card (fixedAxis/viewAxis billboard)
    int view_axis = 0;
    int fixed_axis = 0;
    bool tiling_mode = false;
    float sx = 1.0f, sy = 1.0f, sz = 1.0f, roll = 0.0f; // billboard scale + roll
};

// Render-ready snapshot for one frame.
struct FxFrame {
    // Particle quads followed by decals (both drawn as camera-facing / ground quads).
    // Decals have ground == true. Order matches the EffectSystem.Frame.
    std::vector<FxSprite> sprites;
    // EFF mesh element instances; each carries its shared cached submeshes.
    std::vector<FxMeshDraw> meshes;
    int active_instances = 0; // live instances evaluated at this frame
    int particle_count = 0;   // sprites produced by PTC emitters (excludes decals)
    int decal_count = 0;      // signal-51 ground decals inside sprites
    float clock_frame = 0.0f; // timeline frame (60 fps) this snapshot was evaluated at

    [[nodiscard]] int sprite_count() const noexcept { return static_cast<int>(sprites.size()); }
    [[nodiscard]] int mesh_card_count() const noexcept { return static_cast<int>(meshes.size()); }
    [[nodiscard]] bool empty() const noexcept { return sprites.empty() && meshes.empty(); }
    void clear() noexcept {
        sprites.clear();
        meshes.clear();
        active_instances = particle_count = decal_count = 0;
        clock_frame = 0.0f;
    }
};

class EffectSystem {
public:
    static constexpr float kFps = 60.0f;
    static constexpr int kMaxActiveInstances = 600;
    static constexpr int kMaxParticlesPerInstance = 2400;
    static constexpr int kMaxSpritesPerFrame = 12000;
    static constexpr int kMaxParticlesPerEmitter = 500;

    EffectSystem();
    ~EffectSystem();
    EffectSystem(EffectSystem&&) noexcept;
    EffectSystem& operator=(EffectSystem&&) noexcept;
    EffectSystem(const EffectSystem&) = delete;
    EffectSystem& operator=(const EffectSystem&) = delete;

    // --- Configuration -----------------------------------------------------------------------
    // Asset resolver (must be set before update() for any asset to load). Caches persist across
    // reset()/set_actions(); pass an empty function to disable loading.
    void set_asset_provider(EffectAssetProvider provider);
    // Optional log sink for missing / unparseable assets (default silent; see missing_assets()).
    void set_logger(EffectLogger logger);
    // Informational preferred directory of the model/ACT (used by the caller's provider; kept for
    // diagnostics and parity with the reference's baseDir).
    void set_base_dir(std::string prefer_dir);
    // Animation used to compute bone world matrices for bone-attached signals (optional).
    // `ani` is borrowed and must outlive its use (or call set_animation(nullptr, -1)).
    void set_animation(const Ani* ani, int anim_index);

    // Replaces the ACT action set. If the action pointers differ from the current set the
    // signals are re-parsed and the runtime is reset (sameActions()); an identical set is a
    // no-op so per-frame calls are cheap. `actions` may be empty (clears effects).
    // Takes the vector returned by ActLibrary::find_actions() or a pinned {action} list.
    void set_actions(std::vector<const ActAction*> actions);

    // --- Clock / control ---------------------------------------------------------------------
    // Clears all live instances and previous-frame tracking (animation switch / seek / loop).
    // The next update() fires every signal with startFrame <= frame (fresh deterministic run).
    void reset();

    // Seek: reset() + update(frame) - fresh deterministic simulation evaluated at `frame`.
    FxFrame set_time(float frame, int anim_frame_count = 0);

    // Core update at an absolute ANI frame (60 fps timeline), mirroring EffectSystem.update:
    //  - first call / after reset: fires every signal with startFrame <= frame
    //  - frame > prev_frame: fires signals with prev_frame < startFrame <= frame
    //  - frame + 0.5 < prev_frame: loop wrap -> clears live instances and fires as for a seek
    //  - anim_frame_count <= 0: reuses the last count (default 1); a change clears and re-fires
    // Evaluates all live instances at `frame` and returns the snapshot (also stored, see frame()).
    FxFrame update(float frame, int anim_frame_count = 0);

    // Advances the built-in 60 fps clock by dt_seconds (clamped to [0, 0.25] like the app's
    // timer) and calls update(); when override_frame >= 0 the clock is set to that frame instead
    // (caller drives the ANI clock). populates snapshot, returns it.
    FxFrame advance(float dt_seconds, float override_frame = -1.0f, int anim_frame_count = 0);

    // Evaluates the current live instances at `frame` without triggering new spawns or
    // touching the clock (EffectSystem.evaluate). Fade alpha is computed from the frame
    // timeline (not decremented per call), so results are independent of GUI update rate.
    FxFrame evaluate(float frame);

    // --- Queries -----------------------------------------------------------------------------
    // Snapshot produced by the most recent update()/advance()/set_time()/evaluate().
    const FxFrame& frame() const;
    // Built-in clock in frames (only used by advance(dt) without an override frame).
    float clock() const;
    int active_instance_count() const;
    // File names of the live instances, in spawn order (diagnostics / tests).
    std::vector<std::string> active_instance_names() const;
    int signal_count() const; // parsed spawn + stop signals from the current actions
    // Display names of assets/textures that could not be resolved (in first-encounter order).
    const std::vector<std::string>& missing_assets() const;
    // Counters for diagnostics/tests.
    int loaded_effect_asset_count() const; // distinct .ptc/.eff parsed successfully
    int failed_effect_asset_count() const; // distinct .ptc/.eff missing or unparseable
    int loaded_mesh_asset_count() const;   // distinct EFF mesh (.skn/.msh) resources built
    int loaded_texture_count() const;      // distinct texture names with provider bytes
    int missing_texture_count() const;     // distinct texture names without bytes

    // Renderer helper: raw DDS bytes for a texture name through the same provider/cache
    // (empty vector when missing). Used by MeshRenderer's FX pass so each file is read once.
    const std::vector<std::uint8_t>& texture_bytes(const std::string& name) const;
    bool has_texture(const std::string& name) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// --- Helper shared with the renderer / tests ----------------------------------------------------
// 48-bit LCG PRNG - exposed for tests that verify particle determinism.
class DnRandom {
public:
    explicit DnRandom(std::uint64_t seed) noexcept;
    std::uint32_t next(int bits) noexcept;
    float next_float() noexcept; // next(24) / 2^24
    bool next_bool() noexcept;   // next(1) != 0
    double next_double() noexcept;

private:
    std::uint64_t seed_ = 0;
};

// EffectSystem.buildParticles seed mixing for emitter `emitter_index` (0-based).
std::uint64_t fx_emitter_seed(std::uint32_t random_seed, int emitter_index) noexcept;

} // namespace dnt::viewers

#endif // DNT_VIEWERS_EFFECT_SYSTEM_HPP
