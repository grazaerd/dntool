#include "viewers/etworld.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace dnt::viewers {
namespace {

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool iequals(std::string_view a, std::string_view b) {
    return lower_ascii(a) == lower_ascii(b);
}

struct Reader {
    std::span<const std::uint8_t> data;
    std::size_t pos = 0;
    std::string error;

    explicit Reader(std::span<const std::uint8_t> d) : data(d) {}

    std::size_t remaining() const { return data.size() - pos; }
    bool ok() const { return error.empty(); }
    bool need(std::size_t n) {
        if (n > remaining()) {
            if (error.empty()) error = "truncated data";
            return false;
        }
        return true;
    }
    bool u8(std::uint8_t& v) {
        if (!need(1)) return false;
        v = data[pos++];
        return true;
    }
    bool u32(std::uint32_t& v) {
        if (!need(4)) return false;
        v = static_cast<std::uint32_t>(data[pos]) | (static_cast<std::uint32_t>(data[pos + 1]) << 8) |
            (static_cast<std::uint32_t>(data[pos + 2]) << 16) | (static_cast<std::uint32_t>(data[pos + 3]) << 24);
        pos += 4;
        return true;
    }
    bool i32(std::int32_t& v) {
        std::uint32_t u = 0;
        if (!u32(u)) return false;
        std::memcpy(&v, &u, sizeof(v));
        return true;
    }
    bool u64(std::uint64_t& v) {
        if (!need(8)) return false;
        v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(data[pos + i]) << (8 * i);
        pos += 8;
        return true;
    }
    bool f32(float& v) {
        std::uint32_t u = 0;
        if (!u32(u)) return false;
        std::memcpy(&v, &u, sizeof(v));
        return true;
    }
    bool i16(std::int16_t& v) {
        if (!need(2)) return false;
        const std::uint16_t u = static_cast<std::uint16_t>(data[pos]) |
                                static_cast<std::uint16_t>(static_cast<std::uint16_t>(data[pos + 1]) << 8);
        std::memcpy(&v, &u, sizeof(v));
        pos += 2;
        return true;
    }
    bool skip(std::size_t n) {
        if (!need(n)) return false;
        pos += n;
        return true;
    }
    bool raw_bytes(std::vector<std::uint8_t>& out, std::size_t n) {
        if (!need(n)) return false;
        out.assign(data.begin() + static_cast<std::ptrdiff_t>(pos),
                   data.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
        return true;
    }
    bool raw_bytes_fixed(std::uint8_t* out, std::size_t n) {
        if (!need(n)) return false;
        std::memcpy(out, data.data() + pos, n);
        pos += n;
        return true;
    }
    // int32 length + bytes; real files include the trailing NUL in length.
    bool str(std::string& out) {
        std::int32_t len = 0;
        if (!i32(len)) return false;
        if (len < 0 || static_cast<std::size_t>(len) > remaining()) {
            if (error.empty()) error = "invalid string length";
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data.data() + pos), static_cast<std::size_t>(len));
        pos += static_cast<std::size_t>(len);
        const std::size_t nul = out.find('\0');
        if (nul != std::string::npos) out.resize(nul);
        return true;
    }
};

std::string fixed_str(const std::uint8_t* p, std::size_t n) {
    std::size_t len = 0;
    while (len < n && p[len] != 0) ++len;
    return std::string(reinterpret_cast<const char*>(p), len);
}

bool fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}

// Skips the four pointer tables that follow the 1024-byte class custom block in PropInfo /
// EventArea records: vec2, vec3, vec4 (count + int32 slots + float[count][dim]) then strings
// (count + int32 slots + ReadStdString[count]).
bool skip_pointer_tables(Reader& r, std::string& err) {
    for (int dim : {2, 3, 4}) {
        std::int32_t count = 0;
        if (!r.i32(count)) { err = "truncated table count: " + r.error; return false; }
        if (count < 0 || count > 100000) { err = "invalid table count"; return false; }
        if (!r.skip(static_cast<std::size_t>(count) * 4u) ||
            !r.skip(static_cast<std::size_t>(count) * static_cast<std::size_t>(dim) * 4u)) {
            err = "truncated table data: " + r.error;
            return false;
        }
    }
    std::int32_t str_count = 0;
    if (!r.i32(str_count)) { err = "truncated string table count: " + r.error; return false; }
    if (str_count < 0 || str_count > 100000) { err = "invalid string table count"; return false; }
    if (!r.skip(static_cast<std::size_t>(str_count) * 4u)) { err = "truncated string slots"; return false; }
    for (std::int32_t i = 0; i < str_count; ++i) {
        std::string s;
        if (!r.str(s)) { err = "truncated table string: " + r.error; return false; }
    }
    return true;
}

bool parse_custom_params(Reader& r, std::int32_t count, std::string& err) {
    if (count < 0 || count > 10000) {
        err = "invalid custom parameter count";
        return false;
    }
    for (std::int32_t i = 0; i < count; ++i) {
        std::string name;
        std::int32_t type = 0;
        if (!r.str(name) || !r.i32(type)) {
            err = "truncated water custom parameter";
            return false;
        }
        switch (type) {
            case 0:
            case 1:
                if (!r.skip(4)) { err = "truncated water custom parameter"; return false; }
                break;
            case 2:
                if (!r.skip(16)) { err = "truncated water custom parameter"; return false; }
                break;
            case 3: {
                std::string s;
                if (!r.str(s)) { err = "truncated water custom string parameter"; return false; }
                break;
            }
            default:
                err = "unknown water custom parameter type " + std::to_string(type);
                return false;
        }
    }
    return true;
}

} // namespace

std::string etworld_normalize_folder(std::string_view folder) {
    std::string out;
    out.reserve(folder.size());
    for (char c : folder) {
        if (c == '/') c = '\\';
        out.push_back(c);
    }
    std::size_t a = 0;
    while (a < out.size() && out[a] == '\\') ++a;
    std::size_t b = out.size();
    while (b > a && out[b - 1] == '\\') --b;
    return out.substr(a, b - a);
}

std::string etworld_grid_info_path(const std::string& world_folder, const std::string& grid_name) {
    const std::string w = etworld_normalize_folder(world_folder);
    return (w.empty() ? std::string() : w + "\\") + "Grid\\" + grid_name + "\\GridInfo.ini";
}

std::string etworld_sector_path(const std::string& world_folder, const std::string& grid_name,
                                std::uint32_t x, std::uint32_t y) {
    const std::string w = etworld_normalize_folder(world_folder);
    return (w.empty() ? std::string() : w + "\\") + "Grid\\" + grid_name + "\\" + std::to_string(x) + "_" +
           std::to_string(y);
}

bool etworld_split_grid_info_path(const std::string& grid_info_path, std::string& world_folder,
                                  std::string& grid_name) {
    const std::string norm = etworld_normalize_folder(grid_info_path);
    const std::string low = lower_ascii(norm);
    const std::string suffix = "\\gridinfo.ini";
    if (low.size() <= suffix.size() || low.compare(low.size() - suffix.size(), suffix.size(), suffix) != 0) {
        return false;
    }
    const std::string without_file = norm.substr(0, norm.size() - suffix.size()); // ...\Grid\<grid[\sub]>
    const std::string low_body = lower_ascii(without_file);
    const std::string marker = "\\grid\\";
    const std::size_t marker_pos = low_body.find(marker);
    if (marker_pos == std::string::npos) return false;
    const std::string w = without_file.substr(0, marker_pos);
    const std::string g = without_file.substr(marker_pos + marker.size());
    if (w.empty() || g.empty()) return false;
    world_folder = etworld_normalize_folder(w);
    grid_name = g;
    return true;
}

bool etworld_tile_counts(const EtGridInfo& grid, int& width_vertices, int& height_vertices, std::string* error) {
    if (grid.grid_x == 0 || grid.grid_y == 0 || grid.grid_width == 0 || grid.grid_height == 0 ||
        grid.tile_size == 0) {
        return fail(error, "invalid grid dimensions or tile size");
    }
    if (grid.grid_x > 4096 || grid.grid_y > 4096) return fail(error, "sector count out of range");
    const std::uint64_t w_units = static_cast<std::uint64_t>(grid.grid_width) * 100ull;
    const std::uint64_t h_units = static_cast<std::uint64_t>(grid.grid_height) * 100ull;
    if (grid.tile_size > std::numeric_limits<std::uint32_t>::max()) return fail(error, "invalid tile size");
    const std::uint64_t tw = 1ull + w_units / grid.tile_size;
    const std::uint64_t th = 1ull + h_units / grid.tile_size;
    if (tw < 2 || th < 2) return fail(error, "grid has no terrain tiles");
    if (tw > 8192 || th > 8192 || tw * th > 8'000'000ull) return fail(error, "terrain grid too large");
    width_vertices = static_cast<int>(tw);
    height_vertices = static_cast<int>(th);
    return true;
}

bool parse_etworld_info(std::span<const std::uint8_t> bytes, EtWorldInfo& out, std::string* error) {
    out = EtWorldInfo{};
    if (bytes.size() != ETWORLD_INFO_SIZE) {
        return fail(error, "Infomation size is " + std::to_string(bytes.size()) + " (expected 36)");
    }
    out.magic = fixed_str(bytes.data(), 32);
    if (out.magic != "Eternity World Infomation File") {
        return fail(error, "bad Infomation magic: \"" + out.magic + "\"");
    }
    std::uint32_t ver = 0;
    Reader r(bytes);
    r.pos = 32;
    if (!r.u32(ver)) return fail(error, r.error);
    out.version = static_cast<std::int32_t>(ver);
    if (out.version != ETWORLD_VERSION) {
        return fail(error, "unsupported world version " + std::to_string(out.version));
    }
    return true;
}

bool parse_etgrid_info(std::span<const std::uint8_t> bytes, EtGridInfo& out, std::string* error) {
    out = EtGridInfo{};
    // The upstream reader reads sizeof(InfoFile_Header) == 84 bytes and ignores trailing bytes;
    // one shipped grid (89_bossa) has an extra trailing uint32 (88 bytes).
    if (bytes.size() < ETWORLD_GRID_INFO_SIZE) {
        return fail(error, "GridInfo.ini size is " + std::to_string(bytes.size()) + " (expected at least 84)");
    }
    out.parent_name = fixed_str(bytes.data(), 64);
    Reader r(bytes);
    r.pos = 64;
    if (!r.u32(out.grid_x) || !r.u32(out.grid_y) || !r.u32(out.grid_width) || !r.u32(out.grid_height) ||
        !r.u32(out.tile_size)) {
        return fail(error, r.error);
    }
    if (out.grid_x == 0 || out.grid_y == 0 || out.grid_width == 0 || out.grid_height == 0 || out.tile_size == 0) {
        return fail(error, "GridInfo.ini has zero dimensions/tile size");
    }
    return true;
}

bool parse_et_height(std::span<const std::uint8_t> bytes, std::size_t expected_count, EtTerrainHeights& out,
                     std::string* error) {
    out = EtTerrainHeights{};
    Reader r(bytes);
    std::int32_t count = 0;
    if (!r.f32(out.height_multiply) || !r.i32(count)) return fail(error, r.error);
    if (!std::isfinite(out.height_multiply)) return fail(error, "non-finite height multiply");
    if (count < 0) return fail(error, "negative height count");
    if (expected_count > 0 && static_cast<std::size_t>(count) != expected_count) {
        return fail(error, "height count " + std::to_string(count) + " != expected " + std::to_string(expected_count));
    }
    if (static_cast<std::size_t>(count) > 8'000'000u) return fail(error, "height array too large");
    const std::size_t n = static_cast<std::size_t>(count);
    if (r.remaining() < n * 2) return fail(error, "Height.ini height array truncated");
    out.heights.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!r.i16(out.heights[i])) return fail(error, r.error);
    }
    if (r.remaining() >= n * 2 && n > 0) {
        out.collisions.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            if (!r.i16(out.collisions[i])) return fail(error, r.error);
        }
        out.has_collisions = true;
    }
    return true;
}

bool parse_et_alpha_table(std::span<const std::uint8_t> bytes, std::size_t expected_count,
                          std::vector<std::uint32_t>& out, std::string* error) {
    out.clear();
    Reader r(bytes);
    std::int32_t count = 0;
    if (!r.i32(count)) return fail(error, r.error);
    if (count < 0) return fail(error, "negative alpha count");
    if (expected_count > 0 && static_cast<std::size_t>(count) != expected_count) {
        return fail(error, "alpha count " + std::to_string(count) + " != expected " + std::to_string(expected_count));
    }
    if (static_cast<std::size_t>(count) > 8'000'000u) return fail(error, "alpha array too large");
    const std::size_t n = static_cast<std::size_t>(count);
    if (r.remaining() != n * 4) return fail(error, "AlphaTable.ini size mismatch");
    out.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!r.u32(out[i])) return fail(error, r.error);
    }
    return true;
}

bool parse_et_tex_table(std::span<const std::uint8_t> bytes, int expected_blocks_x, int expected_blocks_y,
                        EtTexTable& out, std::string* error) {
    out = EtTexTable{};
    Reader r(bytes);
    if (!r.i32(out.block_count)) return fail(error, r.error);
    if (out.block_count < 0 || out.block_count > 100000) return fail(error, "invalid TexTable block count");
    if (expected_blocks_x > 0 && expected_blocks_y > 0 &&
        out.block_count != expected_blocks_x * expected_blocks_y) {
        return fail(error, "TexTable block count " + std::to_string(out.block_count) + " != expected " +
                               std::to_string(expected_blocks_x * expected_blocks_y));
    }
    const int bc = out.block_count;
    if (bc == 0) return true;
    out.blocks.resize(static_cast<std::size_t>(bc));
    for (int i = 0; i < bc; ++i) {
        if (!r.i32(out.blocks[static_cast<std::size_t>(i)].type)) return fail(error, r.error);
    }
    for (int i = 0; i < bc; ++i) {
        EtTexBlock& b = out.blocks[static_cast<std::size_t>(i)];
        std::int32_t layers = 0;
        if (!r.i32(layers)) return fail(error, r.error);
        if (layers < 0 || layers > 16) return fail(error, "invalid TexTable layer count");
        b.layers.resize(static_cast<std::size_t>(layers));
        for (int l = 0; l < layers; ++l) {
            if (!r.str(b.layers[static_cast<std::size_t>(l)])) return fail(error, "TexTable layer: " + r.error);
        }
    }
    for (int i = 0; i < bc; ++i) {
        EtTexBlock& b = out.blocks[static_cast<std::size_t>(i)];
        std::int32_t count = 0;
        if (!r.i32(count)) return fail(error, r.error);
        if (count < 0 || count > 16) return fail(error, "invalid TexTable distance count");
        b.distances.resize(static_cast<std::size_t>(count));
        for (int l = 0; l < count; ++l) {
            if (!r.f32(b.distances[static_cast<std::size_t>(l)])) return fail(error, r.error);
        }
    }
    if (r.remaining() > 0) {
        for (int i = 0; i < bc; ++i) {
            EtTexBlock& b = out.blocks[static_cast<std::size_t>(i)];
            std::int32_t count = 0;
            if (!r.i32(count)) return fail(error, "TexTable rotation: " + r.error);
            if (count < 0 || count > 16) return fail(error, "invalid TexTable rotation count");
            b.rotations.resize(static_cast<std::size_t>(count));
            for (int l = 0; l < count; ++l) {
                if (!r.f32(b.rotations[static_cast<std::size_t>(l)])) return fail(error, r.error);
            }
        }
    }
    if (r.remaining() != 0) return fail(error, "TexTable has trailing bytes");
    return true;
}

bool parse_et_height_attribute(std::span<const std::uint8_t> bytes, EtHeightAttribute& out, std::string* error) {
    out = EtHeightAttribute{};
    Reader r(bytes);
    std::int32_t size = 0;
    if (!r.i32(out.block_size) || !r.i32(size)) return fail(error, r.error);
    if (out.block_size <= 0 || size < 0) return fail(error, "invalid HeightAttribute header");
    if (static_cast<std::size_t>(size) > 8'000'000u) return fail(error, "HeightAttribute too large");
    if (!r.raw_bytes(out.data, static_cast<std::size_t>(size))) return fail(error, r.error);
    return true;
}

bool parse_et_sector_size(std::span<const std::uint8_t> bytes, EtSectorSize& out, std::string* error) {
    out = EtSectorSize{};
    Reader r(bytes);
    if (!r.f32(out.center_height) || !r.f32(out.radius)) return fail(error, "SectorSize.ini: " + r.error);
    return true;
}

bool parse_et_water(std::span<const std::uint8_t> bytes, EtWater& out, std::string* error) {
    out = EtWater{};
    out.present = true;
    Reader r(bytes);
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "WATE", 4) == 0) {
        out.new_format = true;
        r.pos = 4;
        std::int32_t version = 0;
        if (!r.i32(version)) return fail(error, "Water.ini: " + r.error);
        if (version != 1) return fail(error, "unsupported Water.ini version " + std::to_string(version));
    }
    std::uint8_t enable = 0;
    if (!r.u8(enable)) return fail(error, "Water.ini: " + r.error);
    out.enabled = enable != 0;
    if (!r.i32(out.alpha_width) || !r.i32(out.alpha_height) || !r.f32(out.grid_size) ||
        !r.f32(out.uv_ratio_x) || !r.f32(out.uv_ratio_y) || !r.f32(out.water_level)) {
        return fail(error, "Water.ini header: " + r.error);
    }
    if (out.alpha_width < 0 || out.alpha_height < 0) return fail(error, "Water.ini negative alpha size");
    const std::uint64_t cells = static_cast<std::uint64_t>(out.alpha_width) *
                                static_cast<std::uint64_t>(out.alpha_height);
    if (cells > 8'000'000ull) return fail(error, "Water.ini alpha table too large");
    if (!r.raw_bytes(out.alpha, static_cast<std::size_t>(cells))) return fail(error, "Water.ini alpha: " + r.error);
    if (out.new_format) {
        // "WATE" v1 carries two extra W*H byte maps after the alpha map (flow direction: (b-128)/128).
        if (!r.raw_bytes(out.extra_maps, static_cast<std::size_t>(cells) * 2u)) {
            return fail(error, "Water.ini extra maps: " + r.error);
        }
    }
    if (!r.i32(out.border_reduction) || !r.i32(out.gaussian_value) || !r.f32(out.gaussian_epsilon) ||
        !r.i32(out.min_alpha) || !r.i32(out.max_alpha) || !r.f32(out.revision_alpha) || !r.str(out.shader_name)) {
        return fail(error, "Water.ini tail: " + r.error);
    }
    std::int32_t custom_count = 0;
    if (!r.i32(custom_count)) return fail(error, "Water.ini custom params: " + r.error);
    std::string err;
    if (!parse_custom_params(r, custom_count, err)) return fail(error, "Water.ini: " + err);
    if (!r.i32(out.river_count)) return fail(error, "Water.ini river count: " + r.error);
    if (out.river_count < 0 || out.river_count > 10000) return fail(error, "Water.ini invalid river count");
    out.rivers.reserve(static_cast<std::size_t>(out.river_count));
    for (std::int32_t i = 0; i < out.river_count; ++i) {
        EtWaterRiver rv;
        std::int32_t points = 0, cpc = 0;
        if (!r.str(rv.name) || !r.i32(rv.interpolation) || !r.f32(rv.width) || !r.i32(rv.alpha_width) ||
            !r.i32(rv.alpha_height) || !r.f32(rv.uv_ratio_x) || !r.f32(rv.uv_ratio_y) || !r.i32(points)) {
            return fail(error, "Water.ini river header: " + r.error);
        }
        if (rv.alpha_width < 0 || rv.alpha_height < 0 || points < 0 || points > 1'000'000 ||
            static_cast<std::uint64_t>(rv.alpha_width) * static_cast<std::uint64_t>(rv.alpha_height) > 8'000'000ull) {
            return fail(error, "Water.ini invalid river dimensions");
        }
        rv.points.resize(static_cast<std::size_t>(points));
        for (std::size_t pi = 0; pi < rv.points.size(); ++pi) {
            if (!r.f32(rv.points[pi][0]) || !r.f32(rv.points[pi][1]) || !r.f32(rv.points[pi][2])) {
                return fail(error, "Water.ini river points: " + r.error);
            }
        }
        if (!r.raw_bytes(rv.alpha,
                         static_cast<std::size_t>(rv.alpha_width) * static_cast<std::size_t>(rv.alpha_height))) {
            return fail(error, "Water.ini river alpha: " + r.error);
        }
        if (!r.i32(rv.border_reduction) || !r.i32(rv.gaussian_value) || !r.f32(rv.gaussian_epsilon) ||
            !r.i32(rv.min_alpha) || !r.i32(rv.max_alpha) || !r.f32(rv.revision_alpha) || !r.str(rv.shader_name) ||
            !r.i32(cpc)) {
            return fail(error, "Water.ini river tail: " + r.error);
        }
        if (!parse_custom_params(r, cpc, err)) return fail(error, "Water.ini river: " + err);
        out.rivers.push_back(std::move(rv));
    }
    if (r.remaining() != 0) return fail(error, "Water.ini has trailing bytes");
    return true;
}

// Navigation.ini: 0xEFEFEFEF + int32 version + int32 cellCount, then per cell 3x3 float vertices,
// int32 flag, (v10) int32, (v11) 3 int32, (v12) int32, then 3 int32 neighbor indices per cell.
// Legacy files start directly with cellCount (version 0, no v10/v11/v12 fields).
bool parse_et_navmesh(std::span<const std::uint8_t> bytes, EtNavMesh& out, std::string* error) {
    out = EtNavMesh{};
    out.present = true;
    Reader r(bytes);
    std::int32_t sig = 0;
    std::int32_t count = 0;
    if (!r.i32(sig)) return fail(error, "Navigation.ini header: " + r.error);
    if (sig == static_cast<std::int32_t>(0xEFEFEFEFu)) {
        if (!r.i32(out.version) || !r.i32(count)) return fail(error, "Navigation.ini header: " + r.error);
        if (out.version < 0 || out.version > 100) return fail(error, "invalid Navigation.ini version");
    } else {
        out.version = 0;
        count = sig; // legacy header starts directly with cell count
    }
    if (count < 0 || count > 200000) return fail(error, "invalid Navigation.ini cell count");
    const std::size_t n = static_cast<std::size_t>(count);
    const std::size_t per_cell = 36u + 4u + (out.version >= 10 ? 4u : 0u) +
                                 (out.version >= 11 ? 12u : 0u) + (out.version >= 12 ? 4u : 0u) + 12u;
    if (n > 0 && per_cell > r.remaining() / n) return fail(error, "Navigation.ini cell data truncated");
    out.cells.resize(n);
    for (std::size_t ci = 0; ci < n; ++ci) {
        EtNavCell& c = out.cells[ci];
        for (int v = 0; v < 3; ++v) {
            if (!r.f32(c.vertex[v][0]) || !r.f32(c.vertex[v][1]) || !r.f32(c.vertex[v][2])) {
                return fail(error, "Navigation.ini vertex: " + r.error);
            }
        }
        if (!r.i32(c.flag)) return fail(error, "Navigation.ini cell flag: " + r.error);
        if (out.version >= 10) {
            std::int32_t v10 = 0;
            if (!r.i32(v10)) return fail(error, "Navigation.ini v10 field: " + r.error);
        }
        if (out.version >= 11) {
            std::int32_t v11[3] = {};
            if (!r.i32(v11[0]) || !r.i32(v11[1]) || !r.i32(v11[2])) {
                return fail(error, "Navigation.ini v11 fields: " + r.error);
            }
        }
        if (out.version >= 12) {
            std::int32_t v12 = 0;
            if (!r.i32(v12)) return fail(error, "Navigation.ini v12 field: " + r.error);
        }
    }
    for (std::size_t ci = 0; ci < n; ++ci) {
        for (int k = 0; k < 3; ++k) {
            if (!r.i32(out.cells[ci].neighbors[k])) return fail(error, "Navigation.ini links: " + r.error);
        }
    }
    // Some files append a link pair table.
    if (r.remaining() >= 4) {
        std::int32_t link_count = 0;
        if (!r.i32(link_count) || link_count < 0 || link_count > 1'000'000 ||
            static_cast<std::uint64_t>(link_count) * 8u > r.remaining()) {
            return fail(error, "Navigation.ini link table: " + r.error);
        }
        if (!r.skip(static_cast<std::size_t>(link_count) * 8u)) return fail(error, "Navigation.ini link table: " + r.error);
    }
    out.cell_count = count;
    return true;
}

bool parse_et_prop_info(std::span<const std::uint8_t> bytes, EtPropInfo& out, std::string* error) {
    out = EtPropInfo{};
    Reader r(bytes);
    if (bytes.size() >= 4 && std::memcmp(bytes.data(), "PROP", 4) == 0) {
        r.pos = 4;
        if (!r.i32(out.version)) return fail(error, "PropInfo.ini version: " + r.error);
        if (out.version < 1 || out.version > 100) return fail(error, "invalid PROP version " + std::to_string(out.version));
    } else {
        out.version = 0;
    }
    std::int32_t count = 0;
    if (!r.i32(out.unique_counter) || !r.i32(count)) return fail(error, "PropInfo.ini header: " + r.error);
    if (count < 0 || count > 1'000'000) return fail(error, "invalid PropInfo.ini prop count");
    const std::size_t struct_size = (out.version == 0) ? 616u : static_cast<std::size_t>(632 + 4 * out.version);
    out.props.reserve(static_cast<std::size_t>(count));
    for (std::int32_t pi = 0; pi < count; ++pi) {
        std::int32_t rec_size = 0;
        if (!r.i32(rec_size)) return fail(error, "PropInfo.ini record " + std::to_string(pi) + ": " + r.error);
        if (rec_size < 0 || static_cast<std::size_t>(rec_size) > r.remaining()) {
            return fail(error, "PropInfo.ini record " + std::to_string(pi) + ": invalid size " +
                                   std::to_string(rec_size));
        }
        const std::size_t rec_off = r.pos;
        r.pos += static_cast<std::size_t>(rec_size);
        Reader rec(bytes.subspan(rec_off, static_cast<std::size_t>(rec_size)));
        if (rec.data.size() < struct_size + 1024u) {
            return fail(error, "PropInfo.ini record " + std::to_string(pi) + ": truncated struct");
        }
        EtProp p;
        p.name = fixed_str(rec.data.data(), 64);
        // Trim trailing spaces/NULs from szPropName.
        while (!p.name.empty() && (p.name.back() == ' ' || p.name.back() == '\t')) p.name.pop_back();
        rec.pos = 64;
        if (!rec.f32(p.position[0]) || !rec.f32(p.position[1]) || !rec.f32(p.position[2]) ||
            !rec.f32(p.rotation[0]) || !rec.f32(p.rotation[1]) || !rec.f32(p.rotation[2]) ||
            !rec.f32(p.scale[0]) || !rec.f32(p.scale[1]) || !rec.f32(p.scale[2])) {
            return fail(error, "PropInfo.ini record " + std::to_string(pi) + ": " + rec.error);
        }
        std::uint8_t b = 0;
        if (!rec.u8(b)) return fail(error, "PropInfo.ini record: " + rec.error);
        p.cast_shadow = b != 0;
        if (!rec.u8(b)) return fail(error, "PropInfo.ini record: " + rec.error);
        p.receive_shadow = b != 0;
        if (!rec.skip(2) || !rec.i32(p.unique_id)) return fail(error, "PropInfo.ini record: " + rec.error);
        if (!rec.u8(b)) return fail(error, "PropInfo.ini record: " + rec.error);
        p.ignore_build_nav = b != 0;
        if (!rec.u8(b)) return fail(error, "PropInfo.ini record: " + rec.error);
        p.control_lock = b != 0;
        if (!rec.u8(b)) return fail(error, "PropInfo.ini record: " + rec.error);
        p.ignore_build_col = b != 0;
        if (!rec.skip(1) || !rec.i32(p.nav_type)) return fail(error, "PropInfo.ini record: " + rec.error);
        if (struct_size > 116u && !rec.skip(struct_size - 116u)) return fail(error, "PropInfo.ini record: " + rec.error);
        if (!rec.skip(1024u)) return fail(error, "PropInfo.ini record: " + rec.error);
        std::string terr;
        if (!skip_pointer_tables(rec, terr)) return fail(error, "PropInfo.ini record " + std::to_string(pi) + ": " + terr);
        if (rec.remaining() != 0) {
            return fail(error, "PropInfo.ini record " + std::to_string(pi) + ": trailing payload bytes");
        }
        out.props.push_back(std::move(p));
    }
    if (r.remaining() != 0) return fail(error, "PropInfo.ini has trailing bytes");
    return true;
}

bool parse_et_event_info(std::span<const std::uint8_t> bytes, EtEventInfo& out, std::string* error) {
    out = EtEventInfo{};
    Reader r(bytes);
    if (bytes.size() >= 5 && std::memcmp(bytes.data(), "EVENT", 5) == 0) {
        out.new_format = true;
        r.pos = 5;
        if (!r.i32(out.version)) return fail(error, "EventAreaInfo.ini version: " + r.error);
        if (out.version != 1) return fail(error, "unsupported EVENT version " + std::to_string(out.version));
    }
    std::int32_t control_count = 0;
    if (!r.i32(out.counter) || !r.i32(control_count)) return fail(error, "EventAreaInfo.ini header: " + r.error);
    if (control_count < 0 || control_count > 100000) return fail(error, "invalid EventArea control count");
    for (std::int32_t ci = 0; ci < control_count; ++ci) {
        std::int32_t control_id = 0, area_count = 0;
        if (!r.i32(control_id) || !r.i32(area_count)) return fail(error, "EventAreaInfo.ini control: " + r.error);
        if (area_count < 0 || area_count > 1000000) return fail(error, "invalid EventArea area count");
        for (std::int32_t ai = 0; ai < area_count; ++ai) {
            EtEventArea a;
            a.control_id = control_id;
            if (!r.str(a.name)) return fail(error, "EventAreaInfo.ini area name: " + r.error);
            if (!r.f32(a.min[0]) || !r.f32(a.min[1]) || !r.f32(a.min[2]) || !r.f32(a.max[0]) || !r.f32(a.max[1]) ||
                !r.f32(a.max[2]) || !r.f32(a.rotate) || !r.i32(a.unique_id)) {
                return fail(error, "EventAreaInfo.ini area fields: " + r.error);
            }
            if (out.new_format && !r.skip(8)) return fail(error, "EventAreaInfo.ini extra fields: " + r.error);
            if (!r.skip(508u + 1024u)) return fail(error, "EventAreaInfo.ini fixed tail: " + r.error);
            std::string terr;
            if (!skip_pointer_tables(r, terr)) return fail(error, "EventAreaInfo.ini area tables: " + terr);
            out.areas.push_back(std::move(a));
        }
    }
    if (r.remaining() != 0) return fail(error, "EventAreaInfo.ini has trailing bytes");
    return true;
}

bool parse_et_decal_info(std::span<const std::uint8_t> bytes, std::vector<EtDecal>& out, std::string* error) {
    out.clear();
    Reader r(bytes);
    std::int32_t count = 0;
    if (!r.i32(count)) return fail(error, "DecalInfo.ini: " + r.error);
    if (count < 0 || count > 100000) return fail(error, "invalid DecalInfo count");
    if (r.remaining() != static_cast<std::size_t>(count) * 228u) return fail(error, "DecalInfo.ini size mismatch");
    out.reserve(static_cast<std::size_t>(count));
    for (std::int32_t i = 0; i < count; ++i) {
        const std::size_t off = r.pos;
        const std::uint8_t* p = bytes.data() + off;
        EtDecal d;
        std::memcpy(&d.pos[0], p + 0, 4);
        std::memcpy(&d.pos[1], p + 4, 4);
        std::memcpy(&d.radius, p + 8, 4);
        std::memcpy(&d.rotate, p + 12, 4);
        std::memcpy(d.color.data(), p + 16, 16);
        std::memcpy(&d.alpha, p + 32, 4);
        d.texture = fixed_str(p + 36, 64);
        r.pos += 228;
        out.push_back(std::move(d));
    }
    return true;
}

bool parse_et_sound_info(std::span<const std::uint8_t> bytes, EtSoundInfo& out, std::string* error) {
    out = EtSoundInfo{};
    Reader r(bytes);
    if (!r.str(out.bgm) || !r.f32(out.volume)) return fail(error, "SoundInfo.ini: " + r.error);
    std::int32_t count = 0;
    if (!r.i32(count)) return fail(error, "SoundInfo.ini env count: " + r.error);
    if (count < 0 || count > 100000) return fail(error, "invalid SoundInfo env count");
    out.envs.reserve(static_cast<std::size_t>(count));
    for (std::int32_t i = 0; i < count; ++i) {
        EtSoundEnv e;
        std::uint8_t stream = 0;
        if (!r.str(e.name) || !r.str(e.file) || !r.f32(e.pos[0]) || !r.f32(e.pos[1]) || !r.f32(e.pos[2]) ||
            !r.f32(e.range) || !r.f32(e.rolloff) || !r.f32(e.volume) || !r.u8(stream)) {
            return fail(error, "SoundInfo.ini env " + std::to_string(i) + ": " + r.error);
        }
        e.stream = stream != 0;
        out.envs.push_back(std::move(e));
    }
    if (r.remaining() != 0) return fail(error, "SoundInfo.ini has trailing bytes");
    return true;
}

bool parse_et_trigger_define(std::span<const std::uint8_t> bytes, std::vector<EtTriggerDefine>& out,
                             std::string* error) {
    out.clear();
    Reader r(bytes);
    std::int32_t count = 0;
    if (!r.i32(count)) return fail(error, "TriggerDefine.ini: " + r.error);
    if (count < 0 || count > 100000) return fail(error, "invalid TriggerDefine count");
    out.reserve(static_cast<std::size_t>(count));
    for (std::int32_t i = 0; i < count; ++i) {
        EtTriggerDefine d;
        if (!r.i32(d.unique_id) || !r.str(d.name) || !r.i32(d.param_type)) {
            return fail(error, "TriggerDefine.ini entry " + std::to_string(i) + ": " + r.error);
        }
        switch (d.param_type) {
            case 0:
                if (!r.i32(d.int_value)) return fail(error, "TriggerDefine.ini int value: " + r.error);
                break;
            case 1:
                if (!r.f32(d.float_value)) return fail(error, "TriggerDefine.ini float value: " + r.error);
                break;
            case 2:
                if (!r.str(d.string_value)) return fail(error, "TriggerDefine.ini string value: " + r.error);
                break;
            default:
                break; // upstream loader reads no payload for other parameter types
        }
        out.push_back(std::move(d));
    }
    if (r.remaining() != 0) return fail(error, "TriggerDefine.ini has trailing bytes");
    return true;
}

bool parse_et_trigger_info(std::span<const std::uint8_t> bytes, std::vector<EtTriggerObject>& out,
                           std::string* error) {
    out.clear();
    Reader r(bytes);
    std::int32_t count = 0;
    if (!r.i32(count)) return fail(error, "Trigger.ini: " + r.error);
    if (count < 0 || count > 100000) return fail(error, "invalid Trigger count");
    out.reserve(static_cast<std::size_t>(count));
    for (std::int32_t ti = 0; ti < count; ++ti) {
        EtTriggerObject obj;
        std::uint8_t repeat = 0;
        if (!r.str(obj.category) || !r.str(obj.name) || !r.u8(repeat)) {
            return fail(error, "Trigger.ini object " + std::to_string(ti) + ": " + r.error);
        }
        obj.repeat = repeat != 0;
        if (!r.skip(512u)) return fail(error, "Trigger.ini dummy: " + r.error);
        int counts[3] = {0, 0, 0};
        for (int block = 0; block < 3; ++block) {
            std::int32_t n = 0;
            if (!r.i32(n)) return fail(error, "Trigger.ini element count: " + r.error);
            if (n < 0 || n > 100000) return fail(error, "Trigger.ini invalid element count");
            counts[block] = n;
            for (std::int32_t ei = 0; ei < n; ++ei) {
                std::int32_t type = 0, script_type = 0, op_type = 0, op_index = 0;
                if (!r.i32(type) || !r.i32(script_type) || !r.i32(op_type) || !r.i32(op_index) || !r.skip(16u)) {
                    return fail(error, "Trigger.ini element: " + r.error);
                }
                if (script_type == 0) {
                    std::string script;
                    std::int32_t param_count = 0;
                    if (!r.str(script) || !r.i32(param_count)) return fail(error, "Trigger.ini element script: " + r.error);
                    if (!script.empty()) obj.scripts.push_back(script);
                    if (param_count < 0 || param_count > 100000) return fail(error, "Trigger.ini invalid param count");
                    for (std::int32_t pi = 0; pi < param_count; ++pi) {
                        std::int32_t ptype = 0, psize = 0;
                        if (!r.i32(ptype) || !r.i32(psize)) return fail(error, "Trigger.ini param: " + r.error);
                        if (ptype == 6 && psize == 4) {
                            // ParamTypeEnum::EventArea = 6: int32 EtEventArea::unique_id.
                            std::int32_t areaUid = 0;
                            if (!r.i32(areaUid)) return fail(error, "Trigger.ini EventArea param: " + r.error);
                            obj.event_area_refs.push_back(areaUid);
                            continue;
                        }
                        if (psize < 0 || psize > 1'000'000 || !r.skip(static_cast<std::size_t>(psize))) {
                            return fail(error, "Trigger.ini param data: " + r.error);
                        }
                    }
                } else if (script_type == 1) {
                    std::string custom;
                    if (!r.str(custom)) return fail(error, "Trigger.ini custom script: " + r.error);
                    if (!custom.empty()) obj.scripts.push_back(custom);
                }
            }
        }
        obj.condition_count = counts[0];
        obj.action_count = counts[1];
        obj.event_count = counts[2];
        if (!r.str(obj.description)) return fail(error, "Trigger.ini description: " + r.error);
        out.push_back(std::move(obj));
    }
    if (r.remaining() != 0) return fail(error, "Trigger.ini has trailing bytes");
    return true;
}

bool load_etworld_grid(const std::string& world_folder_in, const std::string& grid_name_in,
                       const EtWorldProvider& provider, EtWorld& out, std::string* error) {
    out = EtWorld{};
    out.world_folder = etworld_normalize_folder(world_folder_in);
    out.grid_name = grid_name_in;
    if (!provider) return fail(error, "no file provider");
    if (out.world_folder.empty() || out.grid_name.empty()) return fail(error, "empty world folder or grid name");

    std::string info_path = out.world_folder + "\\Infomation";
    std::vector<std::uint8_t> info_bytes = provider(info_path);
    if (info_bytes.empty()) return fail(error, "missing " + info_path);
    std::string perr;
    if (!parse_etworld_info(info_bytes, out.info, &perr)) return fail(error, info_path + ": " + perr);

    std::string grid_path = etworld_grid_info_path(out.world_folder, out.grid_name);
    std::vector<std::uint8_t> grid_bytes = provider(grid_path);
    if (grid_bytes.empty()) return fail(error, "missing " + grid_path);
    if (!parse_etgrid_info(grid_bytes, out.grid, &perr)) return fail(error, grid_path + ": " + perr);

    int wv = 0, hv = 0;
    if (!etworld_tile_counts(out.grid, wv, hv, &perr)) return fail(error, grid_path + ": " + perr);
    const std::size_t sector_count = static_cast<std::size_t>(out.grid.grid_x) * out.grid.grid_y;
    if (sector_count > 4096) return fail(error, "too many sectors");
    const int tiles_x = wv - 1;
    const int tiles_y = hv - 1;
    const int blocks_x = (tiles_x + ETWORLD_TERRAIN_BLOCK_TILES - 1) / ETWORLD_TERRAIN_BLOCK_TILES;
    const int blocks_y = (tiles_y + ETWORLD_TERRAIN_BLOCK_TILES - 1) / ETWORLD_TERRAIN_BLOCK_TILES;
    const float sector_w = static_cast<float>(out.grid.grid_width) * 100.0f;
    const float sector_d = static_cast<float>(out.grid.grid_height) * 100.0f;

    out.sectors.resize(sector_count);
    for (std::uint32_t sx = 0; sx < out.grid.grid_x; ++sx) {
        for (std::uint32_t sy = 0; sy < out.grid.grid_y; ++sy) {
            EtSector& sec = out.sectors[static_cast<std::size_t>(sx) * out.grid.grid_y + sy];
            sec.x = sx;
            sec.y = sy;
            sec.center_x = (static_cast<float>(sx) + 0.5f - static_cast<float>(out.grid.grid_x) * 0.5f) * sector_w;
            sec.center_z = (static_cast<float>(sy) + 0.5f - static_cast<float>(out.grid.grid_y) * 0.5f) * sector_d;
            sec.origin_x = (static_cast<float>(sx) - static_cast<float>(out.grid.grid_x) * 0.5f) * sector_w;
            sec.origin_z = (static_cast<float>(sy) - static_cast<float>(out.grid.grid_y) * 0.5f) * sector_d;
            sec.tile_size = static_cast<float>(out.grid.tile_size);
            sec.terrain.width_vertices = wv;
            sec.terrain.height_vertices = hv;
            sec.terrain.tiles_x = tiles_x;
            sec.terrain.tiles_y = tiles_y;
            sec.terrain.blocks_x = blocks_x;
            sec.terrain.blocks_y = blocks_y;

            const std::string sec_path = etworld_sector_path(out.world_folder, out.grid_name, sx, sy);
            const std::size_t expected = static_cast<std::size_t>(wv) * static_cast<std::size_t>(hv);

            std::vector<std::uint8_t> hb = provider(sec_path + "\\Height.ini");
            if (hb.empty()) {
                ++out.missing_terrain_sectors;
            } else {
                EtTerrainHeights th;
                if (!parse_et_height(hb, expected, th, &perr)) {
                    return fail(error, sec_path + "\\Height.ini: " + perr);
                }
                sec.terrain.has_heights = true;
                sec.terrain.height_multiply = th.height_multiply;
                sec.terrain.heights = std::move(th.heights);
                sec.terrain.collisions = std::move(th.collisions);
                sec.terrain.has_collisions = th.has_collisions;
            }

            auto optional_warn = [&](const std::string& name, const std::string& why) {
                out.warnings.push_back(sec_path + "\\" + name + ": " + why);
            };

            std::vector<std::uint8_t> ab = provider(sec_path + "\\AlphaTable.ini");
            if (!ab.empty()) {
                if (parse_et_alpha_table(ab, expected, sec.terrain.alpha, &perr)) {
                    sec.terrain.has_alpha = true;
                } else {
                    optional_warn("AlphaTable.ini", perr);
                }
            }
            std::vector<std::uint8_t> tb = provider(sec_path + "\\TexTable.ini");
            if (!tb.empty()) {
                if (parse_et_tex_table(tb, blocks_x, blocks_y, sec.terrain.tex, &perr)) {
                    sec.terrain.has_tex = true;
                } else {
                    optional_warn("TexTable.ini", perr);
                }
            }
            std::vector<std::uint8_t> attb = provider(sec_path + "\\HeightAttribute.ini");
            if (!attb.empty()) {
                if (parse_et_height_attribute(attb, sec.terrain.attribute, &perr)) {
                    sec.terrain.has_attribute = true;
                } else {
                    optional_warn("HeightAttribute.ini", perr);
                }
            }
            std::vector<std::uint8_t> ssizeb = provider(sec_path + "\\SectorSize.ini");
            if (!ssizeb.empty()) {
                if (parse_et_sector_size(ssizeb, sec.terrain.sector_size, &perr)) {
                    sec.terrain.has_sector_size = true;
                } else {
                    optional_warn("SectorSize.ini", perr);
                }
            }
            std::vector<std::uint8_t> wb = provider(sec_path + "\\Water.ini");
            if (!wb.empty()) {
                if (parse_et_water(wb, sec.water, &perr)) {
                    // parsed
                } else {
                    sec.water = EtWater{};
                    optional_warn("Water.ini", perr);
                }
            }
            std::vector<std::uint8_t> pb = provider(sec_path + "\\PropInfo.ini");
            if (!pb.empty()) {
                if (parse_et_prop_info(pb, sec.prop_info, &perr)) {
                    sec.has_prop_info = true;
                } else {
                    optional_warn("PropInfo.ini", perr);
                }
            }
            std::vector<std::uint8_t> eb = provider(sec_path + "\\EventAreaInfo.ini");
            if (!eb.empty()) {
                if (parse_et_event_info(eb, sec.event_info, &perr)) {
                    sec.has_event_info = true;
                } else {
                    optional_warn("EventAreaInfo.ini", perr);
                }
            }
            std::vector<std::uint8_t> db = provider(sec_path + "\\DecalInfo.ini");
            if (!db.empty()) {
                if (parse_et_decal_info(db, sec.decals, &perr)) {
                    sec.has_decal_info = true;
                } else {
                    optional_warn("DecalInfo.ini", perr);
                }
            }
            std::vector<std::uint8_t> nb = provider(sec_path + "\\Navigation.ini");
            if (!nb.empty()) {
                if (parse_et_navmesh(nb, sec.navmesh, &perr)) {
                    sec.has_navmesh = true;
                } else {
                    optional_warn("Navigation.ini", perr);
                }
            }
            std::vector<std::uint8_t> sb = provider(sec_path + "\\SoundInfo.ini");
            if (!sb.empty()) {
                if (parse_et_sound_info(sb, sec.sound, &perr)) {
                    sec.has_sound_info = true;
                } else {
                    optional_warn("SoundInfo.ini", perr);
                }
            }
            std::vector<std::uint8_t> tdb = provider(sec_path + "\\TriggerDefine.ini");
            if (!tdb.empty()) {
                if (parse_et_trigger_define(tdb, sec.trigger_defines, &perr)) {
                    sec.has_trigger_define = true;
                } else {
                    optional_warn("TriggerDefine.ini", perr);
                }
            }
            std::vector<std::uint8_t> tgb = provider(sec_path + "\\Trigger.ini");
            if (!tgb.empty()) {
                if (parse_et_trigger_info(tgb, sec.triggers, &perr)) {
                    sec.has_trigger_info = true;
                } else {
                    optional_warn("Trigger.ini", perr);
                }
            }
        }
    }
    return true;
}

std::string build_etworld_text(const EtWorld& world, const std::string& display_name) {
    std::string text;
    char buf[512];
    std::snprintf(buf, sizeof(buf), "EtWorld: %s\nWorld folder: %s\nGrid: %s\nHeader: %s (version %d)\n\n", display_name.empty() ? "-" : display_name.c_str(),
                  world.world_folder.c_str(), world.grid_name.c_str(), world.info.magic.c_str(), world.info.version);
    text += buf;
    std::snprintf(buf, sizeof(buf), "GridInfo: sectors %u x %u | sector %u x %u (units*100) | tile size %u\n", world.grid.grid_x,
                  world.grid.grid_y, world.grid.grid_width, world.grid.grid_height, world.grid.tile_size);
    text += buf;
    std::snprintf(buf, sizeof(buf), "Sectors: %zu | missing terrain: %zu | warnings: %zu\n\n", world.sectors.size(),
                  world.missing_terrain_sectors, world.warnings.size());
    text += buf;
    for (const EtSector& sec : world.sectors) {
        const EtSectorTerrain& t = sec.terrain;
        std::snprintf(buf, sizeof(buf), "SECTOR [%u,%u] center (%.1f, 0, %.1f) origin (%.1f, 0, %.1f) tile %.0f\n", sec.x, sec.y,
                      static_cast<double>(sec.center_x), static_cast<double>(sec.center_z),
                      static_cast<double>(sec.origin_x), static_cast<double>(sec.origin_z),
                      static_cast<double>(sec.tile_size));
        text += buf;
        std::snprintf(buf, sizeof(buf), "  terrain: %s | vertices %d x %d (%d x %d tiles) | blocks %d x %d\n",
                      t.has_heights ? "yes" : "MISSING", t.width_vertices, t.height_vertices, t.tiles_x, t.tiles_y,
                      t.blocks_x, t.blocks_y);
        text += buf;
        if (t.has_heights) {
            double hmin = 0.0, hmax = 0.0;
            if (!t.heights.empty()) {
                std::int16_t mn = t.heights[0], mx = t.heights[0];
                for (std::int16_t h : t.heights) {
                    if (h < mn) mn = h;
                    if (h > mx) mx = h;
                }
                hmin = static_cast<double>(mn) * t.height_multiply;
                hmax = static_cast<double>(mx) * t.height_multiply;
            }
            std::snprintf(buf, sizeof(buf), "  heights: multiply %.4f | range %.2f .. %.2f | collisions %s\n",
                          static_cast<double>(t.height_multiply), hmin, hmax, t.has_collisions ? "yes" : "no");
            text += buf;
        }
        std::snprintf(buf, sizeof(buf), "  alpha table: %s | tex table: %s (%d blocks) | attribute: %s | sector size: %s\n",
                      t.has_alpha ? "yes" : "no", t.has_tex ? "yes" : "no", t.has_tex ? t.tex.block_count : 0,
                      t.has_attribute ? "yes" : "no", t.has_sector_size ? "yes" : "no");
        text += buf;
        if (t.has_tex) {
            int shown = 0;
            for (int bi = 0; bi < t.tex.block_count && shown < 4; ++bi, ++shown) {
                const EtTexBlock& b = t.tex.blocks[static_cast<std::size_t>(bi)];
                std::snprintf(buf, sizeof(buf), "    block %d: type %d layers %zu", bi, b.type, b.layers.size());
                text += buf;
                for (std::size_t li = 0; li < b.layers.size(); ++li) {
                    const float dist = li < b.distances.size() ? b.distances[li] : 0.0f;
                    std::snprintf(buf, sizeof(buf), " | %s (d=%.0f)", b.layers[li].c_str(), static_cast<double>(dist));
                    text += buf;
                }
                text += "\n";
            }
            if (t.tex.block_count > shown) {
                std::snprintf(buf, sizeof(buf), "    ... %d more blocks\n", t.tex.block_count - shown);
                text += buf;
            }
        }
        if (sec.water.present) {
            std::snprintf(buf, sizeof(buf), "  water: %s%s | level %.2f | alpha %d x %d | grid %.1f | revAlpha %.3f | rivers %d\n",
                          sec.water.enabled ? "enabled" : "disabled", sec.water.new_format ? " (WATE v1)" : "",
                          static_cast<double>(sec.water.water_level), sec.water.alpha_width, sec.water.alpha_height,
                          static_cast<double>(sec.water.grid_size), static_cast<double>(sec.water.revision_alpha),
                          sec.water.river_count);
            text += buf;
            for (std::size_t ri = 0; ri < sec.water.rivers.size() && ri < 32; ++ri) {
                const EtWaterRiver& rv = sec.water.rivers[ri];
                std::snprintf(buf, sizeof(buf), "    river [%zu] %s | width %.1f | points %zu | alpha %d x %d | revAlpha %.3f\n",
                              ri, rv.name.c_str(), static_cast<double>(rv.width), rv.points.size(), rv.alpha_width,
                              rv.alpha_height, static_cast<double>(rv.revision_alpha));
                text += buf;
            }
        }
        if (sec.has_navmesh) {
            std::snprintf(buf, sizeof(buf), "  navmesh: v%d | cells %d\n", sec.navmesh.version, sec.navmesh.cell_count);
            text += buf;
        }
        if (sec.has_prop_info) {
            std::snprintf(buf, sizeof(buf), "  props: %zu (PropInfo v%d, unique counter %d)\n",
                          sec.prop_info.props.size(), sec.prop_info.version, sec.prop_info.unique_counter);
            text += buf;
            const std::size_t shown_props = std::min<std::size_t>(sec.prop_info.props.size(), 5000);
            for (std::size_t i = 0; i < shown_props; ++i) {
                const EtProp& p = sec.prop_info.props[i];
                std::snprintf(buf, sizeof(buf), "    [%zu] %s | pos (%.1f, %.1f, %.1f) | rot (%.1f, %.1f, %.1f) | scale (%.2f, %.2f, %.2f) | id %d\n",
                              i, p.name.c_str(), static_cast<double>(p.position[0]), static_cast<double>(p.position[1]),
                              static_cast<double>(p.position[2]), static_cast<double>(p.rotation[0]),
                              static_cast<double>(p.rotation[1]), static_cast<double>(p.rotation[2]),
                              static_cast<double>(p.scale[0]), static_cast<double>(p.scale[1]),
                              static_cast<double>(p.scale[2]), p.unique_id);
                text += buf;
            }
            if (sec.prop_info.props.size() > shown_props) {
                std::snprintf(buf, sizeof(buf), "    ... %zu more props\n", sec.prop_info.props.size() - shown_props);
                text += buf;
            }
        }
        if (sec.has_event_info) {
            std::snprintf(buf, sizeof(buf), "  event areas: %zu (%s v%d, counter %d)\n", sec.event_info.areas.size(),
                          sec.event_info.new_format ? "EVENT" : "legacy", sec.event_info.version, sec.event_info.counter);
            text += buf;
            const std::size_t shown_areas = std::min<std::size_t>(sec.event_info.areas.size(), 1000);
            for (std::size_t i = 0; i < shown_areas; ++i) {
                const EtEventArea& a = sec.event_info.areas[i];
                std::snprintf(buf, sizeof(buf), "    [%zu] control %d | %s | min (%.1f, %.1f, %.1f) max (%.1f, %.1f, %.1f) | rot %.1f | id %d\n",
                              i, a.control_id, a.name.c_str(), static_cast<double>(a.min[0]),
                              static_cast<double>(a.min[1]), static_cast<double>(a.min[2]),
                              static_cast<double>(a.max[0]), static_cast<double>(a.max[1]),
                              static_cast<double>(a.max[2]), static_cast<double>(a.rotate), a.unique_id);
                text += buf;
            }
            if (sec.event_info.areas.size() > shown_areas) {
                std::snprintf(buf, sizeof(buf), "    ... %zu more event areas\n", sec.event_info.areas.size() - shown_areas);
                text += buf;
            }
        }
        if (sec.has_sound_info) {
            std::snprintf(buf, sizeof(buf), "  sound: bgm \"%s\" vol %.2f | envs %zu\n", sec.sound.bgm.c_str(),
                          static_cast<double>(sec.sound.volume), sec.sound.envs.size());
            text += buf;
            for (std::size_t i = 0; i < sec.sound.envs.size() && i < 128; ++i) {
                const EtSoundEnv& e = sec.sound.envs[i];
                std::snprintf(buf, sizeof(buf), "    [%zu] %s | %s | pos (%.1f, %.1f, %.1f) | range %.1f rolloff %.2f vol %.2f\n",
                              i, e.name.c_str(), e.file.c_str(), static_cast<double>(e.pos[0]),
                              static_cast<double>(e.pos[1]), static_cast<double>(e.pos[2]),
                              static_cast<double>(e.range), static_cast<double>(e.rolloff),
                              static_cast<double>(e.volume));
                text += buf;
            }
        }
        if (sec.has_decal_info && !sec.decals.empty()) {
            std::snprintf(buf, sizeof(buf), "  decals: %zu\n", sec.decals.size());
            text += buf;
            for (const EtDecal& d : sec.decals) {
                std::snprintf(buf, sizeof(buf), "    %s | pos (%.1f, %.1f) radius %.1f rot %.1f alpha %.2f\n",
                              d.texture.c_str(), static_cast<double>(d.pos[0]), static_cast<double>(d.pos[1]),
                              static_cast<double>(d.radius), static_cast<double>(d.rotate), static_cast<double>(d.alpha));
                text += buf;
            }
        }
        if (sec.has_trigger_define || sec.has_trigger_info) {
            std::snprintf(buf, sizeof(buf), "  triggers: %zu | defines: %zu\n", sec.triggers.size(),
                          sec.trigger_defines.size());
            text += buf;
            for (std::size_t i = 0; i < sec.triggers.size() && i < 500; ++i) {
                const EtTriggerObject& tg = sec.triggers[i];
                std::snprintf(buf, sizeof(buf), "    [%zu] %s / %s | cond %d action %d event %d | area refs %zu | scripts %zu%s%s%s\n",
                              i, tg.category.c_str(), tg.name.c_str(), tg.condition_count, tg.action_count,
                              tg.event_count, tg.event_area_refs.size(), tg.scripts.size(),
                              tg.repeat ? " | repeat" : "", tg.description.empty() ? "" : " | ",
                              tg.description.c_str());
                text += buf;
            }
            if (sec.triggers.size() > 500) {
                std::snprintf(buf, sizeof(buf), "    ... %zu more triggers\n", sec.triggers.size() - 500);
                text += buf;
            }
        }
        text += "\n";
    }
    if (!world.warnings.empty()) {
        text += "WARNINGS\n";
        for (const std::string& w : world.warnings) text += "  " + w + "\n";
    }
    return text;
}

} // namespace dnt::viewers
