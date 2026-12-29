#ifndef DNT_VIEWERS_ETWORLD_SCENE_HPP
#define DNT_VIEWERS_ETWORLD_SCENE_HPP

// CPU scene builder for the EtWorld viewer: converts parsed terrain sectors + props into the
// renderer inputs (layered terrain batches + a synthetic combined Msh/Skn for props/water)
// using the existing MSH/SKN/material/skeleton pipeline for prop assets.

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "viewers/etworld.hpp"
#include "viewers/mesh_renderer.hpp"
#include "viewers/msh.hpp"
#include "viewers/skn.hpp"

namespace dnt::viewers {

struct EtWorldSceneOptions {
    bool terrain = true;
    bool props = true;
    bool water = true;
    bool show_rivers = true;
    bool show_event_areas = false;
    bool show_decals = false;
    bool show_navmesh = false;
    int max_props = 0; // 0 = unlimited (diagnostics/preview cap)
    int max_event_areas = 300;
    int max_decals = 300;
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
    int water_planes = 0;
    int water_alpha_textures = 0;
    int river_count = 0;
    int river_quads = 0;
    int event_area_overlays = 0;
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

struct EtWorldScene {
    Msh msh;   // synthetic combined prop/water geometry (renderMode Triangles, no bones)
    Skn skn;   // synthetic materials paired 1:1 with msh.meshes
    std::vector<TerrainBatch> terrain;
    // Pre-resolved DDS bytes keyed by lowercase texture name (terrain Tile textures + prop SKN textures).
    std::unordered_map<std::string, std::vector<std::uint8_t>> textures;
    EtWorldSceneStats stats;
};

// Reads raw bytes for an exact PAK-relative path; returns empty when missing.
using EtWorldReadFn = std::function<std::vector<std::uint8_t>(const std::string& path)>;
// Resolves a loose asset (DDS / MSH / SKN) preferring `prefer_dir`; returns the PAK-relative path
// or empty when missing.
using EtWorldResolveFn = std::function<std::string(const std::string& name, const std::string& prefer_dir)>;

bool build_etworld_scene(const EtWorld& world, const EtWorldSceneOptions& options, const EtWorldReadFn& read_path,
                         const EtWorldResolveFn& resolve_asset, EtWorldScene& out, std::string* error = nullptr);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_ETWORLD_SCENE_HPP
