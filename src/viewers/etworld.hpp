#ifndef DNT_VIEWERS_ETWORLD_HPP
#define DNT_VIEWERS_ETWORLD_HPP

// Dragon Nest EtWorld (map/stage) format parser.
//
// EtWorld data is a folder tree (not a single file):
//   <world>\Infomation                        36 bytes: "Eternity World Infomation File" + version 100
//   <world>\Grid\<grid>\GridInfo.ini          84 bytes: sector grid dimensions + tile size
//   <world>\Grid\<grid>\<x>_<y>\Height.ini    float heightMultiply, int32 count, int16 heights[, int16 collisions]
//   ... AlphaTable.ini, TexTable.ini, HeightAttribute.ini, SectorSize.ini, Water.ini, PropInfo.ini, ...
//
// All files are binary and little-endian; strings are int32 length (usually including the
// trailing NUL) followed by bytes. All parsing is bounds-checked; functions return false and
// fill *error on malformed input. Missing optional files are tolerated by the grid loader.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

inline constexpr int ETWORLD_VERSION = 100;
inline constexpr std::size_t ETWORLD_INFO_SIZE = 36;
inline constexpr std::size_t ETWORLD_GRID_INFO_SIZE = 84;
inline constexpr int ETWORLD_TERRAIN_BLOCK_TILES = 50;

struct EtWorldInfo {
    std::string magic;
    std::int32_t version = 0;
};

struct EtGridInfo {
    std::string parent_name;
    std::uint32_t grid_x = 0;
    std::uint32_t grid_y = 0;
    std::uint32_t grid_width = 0;  // sector width / depth in units of 100 world units
    std::uint32_t grid_height = 0;
    std::uint32_t tile_size = 0;   // tile edge length in world units
};

struct EtTerrainHeights {
    float height_multiply = 1.0f;
    std::vector<std::int16_t> heights;
    std::vector<std::int16_t> collisions;
    bool has_collisions = false;
};

struct EtTexBlock {
    std::int32_t type = 0; // TerrainType: 0 normal, 1 cliff, 2 detail normal, 3 detail cliff
    std::vector<std::string> layers;
    std::vector<float> distances; // world units per texture repeat
    std::vector<float> rotations; // degrees (optional section)
};

struct EtTexTable {
    std::int32_t block_count = 0;
    std::vector<EtTexBlock> blocks;
};

struct EtHeightAttribute {
    std::int32_t block_size = 0;
    std::vector<std::uint8_t> data;
};

struct EtSectorSize {
    float center_height = 0.0f;
    float radius = 0.0f;
};

struct EtWaterRiver {
    std::string name;
    std::int32_t interpolation = 0;
    float width = 0.0f;
    std::int32_t alpha_width = 0;
    std::int32_t alpha_height = 0;
    float uv_ratio_x = 0.0f;
    float uv_ratio_y = 0.0f;
    std::vector<std::array<float, 3>> points;
    std::vector<std::uint8_t> alpha; // alpha_width * alpha_height
    std::int32_t border_reduction = 0;
    std::int32_t gaussian_value = 0;
    float gaussian_epsilon = 0.0f;
    std::int32_t min_alpha = 0;
    std::int32_t max_alpha = 0;
    float revision_alpha = 1.0f;
    std::string shader_name;
};

struct EtWater {
    bool present = false;
    bool enabled = false;
    bool new_format = false; // "WATE" v1: 4x4 magic + version + two extra W*H maps
    std::int32_t alpha_width = 0;
    std::int32_t alpha_height = 0;
    float grid_size = 200.0f;
    float uv_ratio_x = 5.0f;
    float uv_ratio_y = 5.0f;
    float water_level = 0.0f;
    std::vector<std::uint8_t> alpha; // alpha_width * alpha_height
    std::vector<std::uint8_t> extra_maps; // WATE v1 only: 2 * alpha_width * alpha_height flow bytes
    std::int32_t border_reduction = 0;
    std::int32_t gaussian_value = 0;
    float gaussian_epsilon = 0.0f;
    std::int32_t min_alpha = 0;
    std::int32_t max_alpha = 0;
    float revision_alpha = 1.0f;
    std::string shader_name;
    std::int32_t river_count = 0;
    std::vector<EtWaterRiver> rivers;
};

struct EtProp {
    std::string name; // skin name, usually "*.skn" (e.g. "Greenland_Treegate01.skn")
    std::array<float, 3> position{0.0f, 0.0f, 0.0f};
    std::array<float, 3> rotation{0.0f, 0.0f, 0.0f}; // x=Pitch, y=Yaw, z=Roll (degrees)
    std::array<float, 3> scale{1.0f, 1.0f, 1.0f};
    bool cast_shadow = false;
    bool receive_shadow = false;
    bool ignore_build_nav = false;
    bool ignore_build_col = false;
    bool control_lock = false;
    std::int32_t unique_id = 0;
    std::int32_t nav_type = 0;
};

struct EtPropInfo {
    std::int32_t version = 0; // 0 = legacy (no magic); 1..3 = "PROP" v1..v3
    std::int32_t unique_counter = 0;
    std::vector<EtProp> props;
};

struct EtEventArea {
    std::int32_t control_id = 0;
    std::string name;
    std::array<float, 3> min{0.0f, 0.0f, 0.0f};
    std::array<float, 3> max{0.0f, 0.0f, 0.0f};
    float rotate = 0.0f;
    std::int32_t unique_id = 0;
};

struct EtEventInfo {
    bool new_format = false; // "EVENT" v1 (5-byte magic + version)
    std::int32_t version = 0;
    std::int32_t counter = 0;
    std::vector<EtEventArea> areas;
};

struct EtDecal {
    std::array<float, 2> pos{0.0f, 0.0f}; // world XZ directly
    float radius = 0.0f;
    float rotate = 0.0f;
    std::array<float, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    float alpha = 1.0f;
    std::string texture;
};

struct EtSoundEnv {
    std::string name;
    std::string file;
    std::array<float, 3> pos{0.0f, 0.0f, 0.0f}; // sector-local (+ prop vOffset)
    float range = 0.0f;
    float rolloff = 1.0f;
    float volume = 1.0f;
    bool stream = false;
};

struct EtSoundInfo {
    std::string bgm;
    float volume = 1.0f;
    std::vector<EtSoundEnv> envs;
};

struct EtTriggerDefine {
    std::int32_t unique_id = 0;
    std::string name;
    std::int32_t param_type = 0; // 0 int, 1 float, 2 string
    std::int32_t int_value = 0;
    float float_value = 0.0f;
    std::string string_value;
};

struct EtTriggerObject {
    std::string category;
    std::string name;
    std::string description;
    bool repeat = false;
    int condition_count = 0;
    int action_count = 0;
    int event_count = 0;
    // Script names (condition/action/event elements) and EventArea unique_id refs (param_type 6,
    // int32) linking this trigger to EtEventArea::unique_id hitboxes in EventAreaInfo.ini.
    std::vector<std::string> scripts;
    std::vector<std::int32_t> event_area_refs;
};

// Per-sector terrain (the visual mesh source + optional terrain data).
struct EtSectorTerrain {
    bool has_heights = false;
    bool has_alpha = false;
    bool has_tex = false;
    bool has_attribute = false;
    bool has_sector_size = false;

    float height_multiply = 1.0f;
    int width_vertices = 0;  // TileWidthCount = 1 + (GridWidth*100)/TileSize
    int height_vertices = 0; // TileHeightCount
    int tiles_x = 0;         // width_vertices - 1
    int tiles_y = 0;         // height_vertices - 1
    std::vector<std::int16_t> heights; // row-major [y * width_vertices + x]
    std::vector<std::int16_t> collisions;
    bool has_collisions = false;

    // Packed D3DCOLOR weights (file order bytes B,G,R,A; layers = A,R,G,B), row-major.
    std::vector<std::uint32_t> alpha;

    int blocks_x = 0;
    int blocks_y = 0;
    EtTexTable tex;

    EtHeightAttribute attribute;
    EtSectorSize sector_size;
};

// One walkable navigation triangle (vertex positions are sector-local around sector center).
struct EtNavCell {
    std::array<std::array<float, 3>, 3> vertex{};
    std::int32_t flag = 0;
    std::array<std::int32_t, 3> neighbors{-1, -1, -1};
};

struct EtNavMesh {
    bool present = false;
    std::int32_t version = 0; // 0 = legacy (no 0xEFEFEFEF signature), otherwise 10/11/12
    std::int32_t cell_count = 0;
    std::vector<EtNavCell> cells;
};

struct EtSector {
    std::uint32_t x = 0;
    std::uint32_t y = 0;
    float center_x = 0.0f; // m_Offset (sector center)
    float center_z = 0.0f;
    float origin_x = 0.0f; // terrain minimum corner = center - half sector
    float origin_z = 0.0f;
    float tile_size = 0.0f;
    EtSectorTerrain terrain;
    EtWater water;
    bool has_prop_info = false;
    EtPropInfo prop_info;
    bool has_event_info = false;
    EtEventInfo event_info;
    bool has_sound_info = false;
    EtSoundInfo sound;
    bool has_decal_info = false;
    std::vector<EtDecal> decals;
    bool has_navmesh = false;
    EtNavMesh navmesh;
    bool has_trigger_define = false;
    std::vector<EtTriggerDefine> trigger_defines;
    bool has_trigger_info = false;
    std::vector<EtTriggerObject> triggers;
};

struct EtWorld {
    std::string world_folder; // normalized with '\' and no trailing slash
    std::string grid_name;
    EtWorldInfo info;
    EtGridInfo grid;
    std::vector<EtSector> sectors; // x-major: index = x * grid.grid_y + y
    std::size_t missing_terrain_sectors = 0;
    std::vector<std::string> warnings;

    const EtSector* sector(std::uint32_t x, std::uint32_t y) const {
        if (x >= grid.grid_x || y >= grid.grid_y) return nullptr;
        return &sectors[static_cast<std::size_t>(x) * grid.grid_y + y];
    }
};

// Returns raw bytes for a PAK-relative path (e.g. "mapdata\Grid\foo\GridInfo.ini"), or an empty
// vector when the file does not exist / cannot be read.
using EtWorldProvider = std::function<std::vector<std::uint8_t>(const std::string& path)>;

// Normalizes a world/grid path (leading/trailing '\' removed, '/' -> '\').
std::string etworld_normalize_folder(std::string_view folder);
std::string etworld_grid_info_path(const std::string& world_folder, const std::string& grid_name);
std::string etworld_sector_path(const std::string& world_folder, const std::string& grid_name,
                                std::uint32_t x, std::uint32_t y);
// Given "...\Grid\<grid>\GridInfo.ini", returns world folder + grid name. Empty result on failure.
bool etworld_split_grid_info_path(const std::string& grid_info_path, std::string& world_folder,
                                  std::string& grid_name);

bool parse_etworld_info(std::span<const std::uint8_t> bytes, EtWorldInfo& out, std::string* error = nullptr);
bool parse_etgrid_info(std::span<const std::uint8_t> bytes, EtGridInfo& out, std::string* error = nullptr);
bool parse_et_height(std::span<const std::uint8_t> bytes, std::size_t expected_count, EtTerrainHeights& out,
                     std::string* error = nullptr);
bool parse_et_alpha_table(std::span<const std::uint8_t> bytes, std::size_t expected_count,
                          std::vector<std::uint32_t>& out, std::string* error = nullptr);
bool parse_et_tex_table(std::span<const std::uint8_t> bytes, int expected_blocks_x, int expected_blocks_y,
                        EtTexTable& out, std::string* error = nullptr);
bool parse_et_height_attribute(std::span<const std::uint8_t> bytes, EtHeightAttribute& out,
                               std::string* error = nullptr);
bool parse_et_sector_size(std::span<const std::uint8_t> bytes, EtSectorSize& out, std::string* error = nullptr);
bool parse_et_water(std::span<const std::uint8_t> bytes, EtWater& out, std::string* error = nullptr);
bool parse_et_navmesh(std::span<const std::uint8_t> bytes, EtNavMesh& out, std::string* error = nullptr);
bool parse_et_prop_info(std::span<const std::uint8_t> bytes, EtPropInfo& out, std::string* error = nullptr);
bool parse_et_event_info(std::span<const std::uint8_t> bytes, EtEventInfo& out, std::string* error = nullptr);
bool parse_et_decal_info(std::span<const std::uint8_t> bytes, std::vector<EtDecal>& out, std::string* error = nullptr);
bool parse_et_sound_info(std::span<const std::uint8_t> bytes, EtSoundInfo& out, std::string* error = nullptr);
bool parse_et_trigger_define(std::span<const std::uint8_t> bytes, std::vector<EtTriggerDefine>& out,
                             std::string* error = nullptr);
bool parse_et_trigger_info(std::span<const std::uint8_t> bytes, std::vector<EtTriggerObject>& out,
                           std::string* error = nullptr);

// Loads a complete grid (world header + GridInfo + every sector's terrain and optional data).
// `world_folder` is e.g. "mapdata"; grid_name is a folder under <world>\Grid.
bool load_etworld_grid(const std::string& world_folder, const std::string& grid_name,
                       const EtWorldProvider& provider, EtWorld& out, std::string* error = nullptr);

// Computes the terrain vertex counts for a grid (TileWidthCount/TileHeightCount).
bool etworld_tile_counts(const EtGridInfo& grid, int& width_vertices, int& height_vertices,
                         std::string* error = nullptr);

// Human-readable structure dump for the Structure tab / tests.
std::string build_etworld_text(const EtWorld& world, const std::string& display_name = {});

} // namespace dnt::viewers

#endif // DNT_VIEWERS_ETWORLD_HPP
