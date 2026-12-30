#ifndef DNT_VIEWERS_ETWORLD_SCENE_HPP
#define DNT_VIEWERS_ETWORLD_SCENE_HPP

// CPU scene builder for the EtWorld viewer: converts parsed terrain sectors + props into the
// renderer inputs (layered terrain batches + a synthetic combined Msh/Skn for props/water)
// using the existing MSH/SKN/material/skeleton pipeline for prop assets.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "viewers/etworld.hpp"
#include "viewers/mesh_renderer.hpp"
#include "viewers/msh.hpp"
#include "viewers/skn.hpp"

namespace dnt::viewers {

class PropTable;
class EtWorldAnimRuntime;

struct EtWorldSceneOptions {
    bool terrain = true;
    bool props = true;
    bool water = true;
    bool show_rivers = true;
    bool show_event_areas = false;
    bool show_decals = false;
    bool show_navmesh = false;
    bool show_triggers = false; // trigger hitboxes = EventArea boxes referenced by Trigger.ini param_type 6
    int max_props = 0; // 0 = unlimited (diagnostics/preview cap)
    int max_event_areas = 300;
    int max_decals = 300;
    int max_trigger_boxes = 3000;
    // Full-world CPU-animated ActProp preview (IDA proptable.dnt rules; off by default).
    bool animate_props = false;
    const PropTable* prop_table = nullptr; // required when animate_props is true
    int max_animated_props = 256;          // cap animated instances for bounded CPU/memory
};

struct EtWorldSceneStats {
    int sectors_with_terrain = 0;
    int terrain_blocks = 0;
    int terrain_vertices = 0;
    int terrain_triangles = 0;
    int props_total = 0;
    int props_loaded = 0;
    int props_missing_asset = 0;
    int props_failed = 0;
    int props_skipped = 0;
    int prop_meshes = 0;
    int prop_vertices = 0;
    int prop_triangles = 0;
    int props_animated = 0;         // animated instances attempted/classified
    int props_animated_loaded = 0;  // instances with SKN+MSH+ANI successfully set up
    int animated_prop_skins = 0;    // unique dynamic submeshes
    int animated_prop_vertices = 0; // total vertices in dynamic staging buffers
    int water_planes = 0;
    int water_alpha_textures = 0;
    int river_count = 0;
    int river_quads = 0;
    int event_area_overlays = 0;
    int trigger_boxes = 0;
    int trigger_refs_matched = 0;
    int trigger_areas_referenced = 0;
    int decal_overlays = 0;
    int navmesh_cells = 0;
    int navmesh_triangles = 0;
    int textures_resolved = 0;
    int textures_missing = 0;
    std::array<float, 3> bounds_min{0.0f, 0.0f, 0.0f};
    std::array<float, 3> bounds_max{0.0f, 0.0f, 0.0f};
    bool has_bounds = false;
    std::vector<std::string> warnings;
};

// One CPU-staged dynamic vertex range for an animated ActProp group. Ties a range in
// `vertices` to `scene.msh.meshes[mesh_index]` so MeshRenderer::update_dynamic_mesh can upload it.
struct EtDynamicMeshSlot {
    int mesh_index = -1; // index in scene.msh.meshes (matches MeshRenderer g.mesh_index)
    std::uint32_t vertex_offset = 0;
    std::uint32_t vertex_count = 0;
    std::vector<DynamicMeshVertex> vertices; // CPU staging, kept in EtWorldScene
};

struct EtWorldScene {
    Msh msh;   // synthetic combined prop/water geometry (renderMode Triangles, no bones)
    Skn skn;   // synthetic materials paired 1:1 with msh.meshes
    std::vector<TerrainBatch> terrain;
    // Pre-resolved DDS bytes keyed by lowercase texture name (terrain Tile textures + prop SKN textures).
    std::unordered_map<std::string, std::vector<std::uint8_t>> textures;
    EtWorldSceneStats stats;
    std::vector<EtDynamicMeshSlot> dynamic_slots;
    // Opaque runtime state for per-instance skinning/ACT timelines (shared_ptr to avoid header deps).
    std::shared_ptr<EtWorldAnimRuntime> anim_runtime;
};

// Reads raw bytes for an exact PAK-relative path; returns empty when missing.
using EtWorldReadFn = std::function<std::vector<std::uint8_t>(const std::string& path)>;
// Resolves a loose asset (DDS / MSH / SKN) preferring `prefer_dir`; returns the PAK-relative path
// or empty when missing.
using EtWorldResolveFn = std::function<std::string(const std::string& name, const std::string& prefer_dir)>;

bool build_etworld_scene(const EtWorld& world, const EtWorldSceneOptions& options, const EtWorldReadFn& read_path,
                         const EtWorldResolveFn& resolve_asset, EtWorldScene& out, std::string* error = nullptr);

// Samples every animated ActProp instance at 60 fps and rewrites `scene.dynamic_slots[*].vertices`
// in place (world-transformed skinned positions/normals + rest UVs). Returns false when the scene
// has no animated runtime; non-finite values are skipped per vertex.
bool update_etworld_animated(EtWorldScene& scene, float frame60);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_ETWORLD_SCENE_HPP
