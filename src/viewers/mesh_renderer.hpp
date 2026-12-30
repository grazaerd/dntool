#ifndef DNT_VIEWERS_MESH_RENDERER_HPP
#define DNT_VIEWERS_MESH_RENDERER_HPP

// Direct3D 11 offscreen mesh renderer (MSH + SKN materials + ANI skeletal animation).
//
// Renders into an offscreen RGBA8 texture whose ID3D11ShaderResourceView* can be passed to
// ImGui::Image() by the application.  Pure offscreen: no swap chain, no window, no ImGui
// dependency.
//
// Usage:
//   MeshRenderer r;
//   r.init(device, context);               // compiles HLSL, creates states + placeholder texture
//   r.resize(w, h);                        // (re)creates the RGBA8 color texture + D24S8 depth
//   r.set_scene(&msh, &skn, &ani, animIdx, provider);  // copies the model, resolves materials,
//                                                      // decodes DDS textures via provider
//   r.set_frame(frame);                    // CPU skinning (deform_all) for this frame
//   r.render(camera);                      // draws offscreen; leaves RTV/DSV unbound
//   ImGui::Image((ImTextureID)r.color_srv(), ImVec2((float)r.width(), (float)r.height()));
//
// Threading / state contract:
//   - All calls must happen on the thread that owns `context`.
//   - Call render() from OnGui before drawing ImGui::Image (any time before ImGui's DX11 draw
//     pass).  render() binds its own RTV/DSV and full pipeline state, then unbinds render
//     targets, PS shader resources and shaders when done, so the ImGui DX11 backend (which
//     sets its own full state per frame) is unaffected.  render() does not depend on any
//     prior D3D11 state and does not call Present or Flush.
//
// Lifetime:
//   - Device/context are borrowed (not AddRef'd, not released); they must outlive the renderer.
//   - set_scene() COPIES the Msh and (when non-null) the Ani, and extracts everything it needs
//     from the Skn into per-mesh material records, so the caller may free its objects right
//     after set_scene() returns.  The TextureProvider is invoked synchronously inside
//     set_scene() only (once per distinct diffuse texture name) and is not stored.
//
// Visual semantics (matching the GlMeshRenderer / client Diffuse.fx path):
//   - Scene bounds from rest-pose vertices: center=(min+max)/2, normScale = 60/extent.
//   - Camera: orbit around `target` in normalized model space (model center = origin, extent
//     ~60): yaw=45, pitch=-30, distance=400; view = Rx(pitch) * Ry(yaw) turntable; focal =
//     max(250, min(w,h)*2).  eye = target - forward*distance.
//   - Lighting: view-space key light (world-fixed sun (1,1,1)/sqrt3) + fill light + 0.55
//     ambient, same formula as the reference's FRAG_SRC; two-sided normal flip via SV_IsFrontFace.
//   - Alpha: alpha = ambient.a * texel.a; opaque meshes output (rgb, 1); cutout meshes
//     discard when alpha8 < 128 (8-bit quantized, matching client ALPHAREF=127/GREATER);
//     alpha-blended meshes (material.alphaBlend || material.alpha < 1) output premultiplied
//     (rgb*alpha, alpha) with blend ONE / INV_SRC_ALPHA, depth-write off, sorted back-to-front.
//   - Draw order: opaque + cutout (depth write on) -> optional floor grid/axes (depth write
//     off, alpha blend) -> alpha-blended meshes (depth write off).
//   - No backface culling (two-sided, like the reference).
//
// Coordinate conventions: raw MSH coordinates are Y-up, DirectX UVs (v=0 top).  No flips.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct ID3D11Device;
struct ID3D11DeviceContext;
struct ID3D11ShaderResourceView;
struct ID3D11Texture2D;

namespace dnt::viewers {

struct Msh;
struct Skn;
struct Ani;
class EffectSystem;

// Resolves a .dds filename (as stored in the SKN material, e.g. "Ar_Head01.dds") to raw DDS
// file bytes (the caller searches its loaded PAKs / disk).  Return an empty vector when the
// file cannot be resolved; the renderer then falls back to an untextured (white) material.
using TextureProvider = std::function<std::vector<std::uint8_t>(const std::string& dds_file_name)>;
// Resolves a game shader-pack name (e.g. "resource\sharedeffect\dnshaders2.dat") to raw SHD1
// bytes from the loaded PAKs / disk. When available the FX pass uses the client's compiled
// vertex/pixel shaders (vs_default, fs_particle, fs_flat, fs_diffuseuvscroll, ...) instead
// of the built-in approximation HLSL.
using ShaderPackProvider = std::function<std::vector<std::uint8_t>(const std::string& shader_pack_name)>;

// Layered terrain vertex/batch for the optional terrain pass. Positions/normals are in the same
// raw model space as MSH vertices (bounds normalization already applied by the renderer).
struct TerrainVertex {
    float pos[3]{};
    float nrm[3]{};
    float weights[4]{}; // up to 4 layer weights (already normalized; PS can normalize if needed)
};
struct TerrainBatch {
    std::vector<TerrainVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::array<std::string, 4> textures; // DDS names, empty = white
    std::array<float, 4> distances{500.0f, 500.0f, 500.0f, 500.0f}; // world units per UV repeat
    std::array<float, 4> rotations{}; // degrees (optional, 0 default)
};

// Interleaved vertex layout of a dynamic GPU mesh (32 bytes, matches the renderer's MeshVertex).
struct DynamicMeshVertex {
    float pos[3]{};
    float nrm[3]{};
    float uv[2]{};
};

// Orbit camera in normalized model space (model center at origin, extent ~60 units).
struct Camera {
    float yaw = 45.0f;       // degrees, rotation around world Y first
    float pitch = -30.0f;    // degrees, rotation around X second (negative = looking down)
    float distance = 400.0f; // eye distance from target (default 400)
    std::array<float, 3> target{0.0f, 0.0f, 0.0f}; // orbit pivot / look-at point
};

class MeshRenderer {
public:
    static constexpr float kDefaultYaw = 45.0f;
    static constexpr float kDefaultPitch = -30.0f;
    static constexpr float kDefaultDistance = 400.0f;
    static constexpr float kDefaultDistanceMin = 5.0f;
    static constexpr float kNormalizedExtent = 60.0f;
    static constexpr float kAlphaRef8Bit = 128.0f;
    static constexpr float kLightAmbient = 0.55f;
    static constexpr float kNear = 1.0f;
    static constexpr float kFar = 100000.0f;

    MeshRenderer();
    ~MeshRenderer();
    MeshRenderer(const MeshRenderer&) = delete;
    MeshRenderer& operator=(const MeshRenderer&) = delete;

    // Compiles HLSL vs_5_0/ps_5_0 via D3DCompile and creates input layouts, constant buffers,
    // rasterizer/depth/blend/sampler states and a 1x1 white fallback texture.  Must be called
    // before resize()/set_scene()/render().  Calling it again releases old GPU objects and
    // re-initializes.  Returns false and fills last_error() on failure.
    bool init(ID3D11Device* device, ID3D11DeviceContext* context);

    // Sets the provider used to load resource\sharedeffect\dnshaders2.dat (SHD1 game shader
    // pack). May be called before or after init(); may be empty to keep the built-in FX shaders.
    void set_shader_pack_provider(ShaderPackProvider provider);
    // True when the FX pass is using the game's DNshaders2 SHD1 shaders (vs_default/fs_particle/
    // fs_flat/...); false when the built-in approximation HLSL is used.
    bool using_game_fx_shaders() const;

    // Replaces the scene.  msh is required; skn/ani may be null (no materials / static mesh).
    // animIndex < 0 or a compound / empty Ani selects the static rest pose.  provider may be
    // empty (no textures).  Returns false and fills last_error() on failure (e.g. not init'd).
    bool set_scene(const Msh* msh, const Skn* skn, const Ani* ani, int animIndex,
                   TextureProvider provider);

    // --- Dynamic mesh vertex updates (e.g. CPU-animated EtWorld prop instances) ---------------
    // Marks the given `Msh::meshes` indices as caller-owned dynamic meshes after set_scene().
    // Each index must correspond to a live GpuMesh (submeshes dropped by skipSubmesh / empty
    // faces are rejected); returns false with last_error() set otherwise.  A CPU shadow of the
    // current vertex data is allocated for each mesh; bounds, index buffers, materials and
    // textures remain immutable.  Shadows are cleared by set_scene()/release_scene().
    bool set_dynamic_meshes(const std::vector<int>& mesh_indices);
    // Updates [vertex_offset, vertex_offset + vertex_count) of a dynamic mesh's CPU shadow from
    // `vertices`, then re-uploads the full shadow to its DYNAMIC vertex buffer with
    // D3D11_MAP_WRITE_DISCARD.  Returns false with last_error() set on invalid input or Map
    // failure; never throws.  No-op (true) when vertex_count == 0 and the mesh/range is valid.
    bool update_dynamic_mesh(int mesh_index, std::uint32_t vertex_offset, std::uint32_t vertex_count,
                             const DynamicMeshVertex* vertices);

    // Replaces the optional static terrain pass (rendered opaque/lit in the same offscreen target,
    // camera and bounds normalization as the mesh scene). Caller calls set_scene(...) for
    // props/objects first, then set_terrain(...) so terrain uploads textures through the provider
    // and extends bounds to include terrain vertices. set_scene()/release_scene() clear the
    // terrain pass too. May also be called with no mesh scene: terrain-only rendering is
    // supported and has_scene() stays true while either scene or terrain exists.
    bool set_terrain(const std::vector<TerrainBatch>& batches, TextureProvider provider);
    // Removes the terrain pass, its GPU buffers/textures and its contribution to the bounds.
    void clear_terrain();

    // Samples the animation on the CPU (compute_skin_matrices + deform_all) for fractional
    // frame `frame`; static scenes just copy the rest pose.  Vertex buffers are re-uploaded on
    // the next render().  No-op (frame is still stored) when no scene is set.
    void set_frame(float frame);

    // Number of frames in the selected animation, or 0 for static scenes / no scene.
    int frame_count() const;
    float frame() const;
    bool has_scene() const;

    // (Re)creates the offscreen RGBA8 color texture (+ SRV/RTV) and D24S8 depth buffer at the
    // given pixel size.  Returns true when the size is unchanged or resources were created;
    // false and fills last_error() on failure.  Width/height are clamped to [1, 8192].
    bool resize(int width, int height);

    // Renders the current scene/frame with the given camera.  Call set_frame() (or set_scene)
    // before render() to pick the animation frame.  Safe to call from OnGui; leaves render
    // targets and PS resources unbound.
    void render(const Camera& camera);

    // Texture shown by ImGui::Image (RGBA8, top-down, alpha = 1 in the background).
    ID3D11ShaderResourceView* color_srv() const;
    // Underlying render-target texture (e.g. for a staging-texture readback in tests).
    ID3D11Texture2D* color_texture() const;
    int width() const;
    int height() const;

    // Viewport background (default #333333 = 0.2, 0.2, 0.2) and floor grid/axes toggle
    // (default on).
    void set_background(float r, float g, float b);
    void set_show_grid(bool show);
    bool show_grid() const;
    void set_wireframe(bool wire);
    bool wireframe() const;

    // --- Camera helpers (normalized model space unless noted) ---------------------------------
    // Restores yaw=45, pitch=-30, distance=400, target=(0,0,0).
    static void reset_camera(Camera& camera);
    // Orbit around the target (Alt+LMB: yaw -= dx*0.30, pitch -= dy*0.30, pitch +-89).
    static void orbit_camera(Camera& camera, float dx_pixels, float dy_pixels);
    // FPS look in place (RMB: yaw -= dx*0.20, pitch -= dy*0.20, pitch +-89); the eye
    // position stays fixed while the view direction rotates.
    static void look_camera(Camera& camera, float dx_pixels, float dy_pixels);
    // Pan the camera and its target in the view plane (MMB: 0.12*max(0.25, dist/400)).
    static void pan_camera(Camera& camera, float dx_pixels, float dy_pixels);
    // Unity Scene-view fly/strafe (WASD/QE): forward/right/up are input components in
    // [-1,1]; the normalized direction is applied along the camera basis for `distance_units`
    // (typically 60*dt*(Shift?3:1)). Works even with the animation paused.
    static void move_camera(Camera& camera, float forward, float right, float up, float distance_units);
    // Dolly toward/away from the target (12 units per notch, min distance 5).
    static void zoom_camera(Camera& camera, float notches);

    // --- ACT effects / particles (optional; see viewers/effect_system.hpp) -------------------
    // Attaches an EffectSystem whose current snapshot (EffectSystem::frame()) is drawn in the
    // same offscreen pass, camera and normalized model space as the scene: EFF mesh cards
    // (lit/unlit, 8-bit alpha test, per-batch D3D blend, billboards), particle quads (camera /
    // Y billboards, bump refraction of the already-rendered frame, per-batch D3D blend) and
    // signal-51 ground decals.  FX are depth-tested against the scene with depth writes off,
    // drawn after meshes / grid / alpha-blended meshes in client order (non-bump mesh cards
    // far->near, then non-bump particles, then bump particles).  Textures are decoded from the
    // EffectSystem's own provider cache (EffectSystem::texture_bytes), so no extra provider is
    // needed.  `fx` is borrowed and must outlive its use (detach with nullptr).  The snapshot is
    // read at render() time: call fx.update()/advance()/set_time() before render() each frame.
    // When detached/disabled the FX pass is skipped and render() output is unchanged.
    void set_action_effects(const EffectSystem* fx);
    const EffectSystem* action_effects() const;
    void set_show_effects(bool show);
    bool show_effects() const;

    // Counters from the FX pass of the most recent render() call.
    struct FxRenderStats {
        int batches = 0;                  // FX draw batches (sprite quads + mesh-card submeshes)
        int sprites = 0;                  // particle / decal quads drawn
        int mesh_cards = 0;               // EFF mesh-card submeshes drawn
        int decals = 0;                   // signal-51 ground decal quads drawn
        int bump_particles = 0;           // bump-refraction sprites drawn
        int skipped_missing_textures = 0; // FX items skipped because the DDS failed to decode
        int blend_state_failures = 0;     // batches whose D3D11 blend state could not be created
        int vertices = 0;                 // vertices submitted in the FX pass
    };
    FxRenderStats fx_stats() const;

    // --- Diagnostics / stats -----------------------------------------------------------------
    // Scene bounds in raw MSH units (rest pose) and normalization applied by the renderer.
    std::array<float, 3> bounds_center() const;
    std::array<float, 3> bounds_min() const;
    std::array<float, 3> bounds_max() const;
    float norm_scale() const;
    // Drawn meshes in the current scene.
    int draw_mesh_count() const;
    // Textures successfully uploaded in the current scene (does not count the 1x1 white).
    int loaded_texture_count() const;
    // Texture names requested from the provider that failed to resolve/decode (cached).
    int missing_texture_count() const;
    // Last error from init/set_scene/resize or the most recent render; cleared by the next
    // successful call of the respective operation.
    const std::string& last_error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dnt::viewers

#endif // DNT_VIEWERS_MESH_RENDERER_HPP
