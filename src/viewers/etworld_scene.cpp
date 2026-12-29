#include "viewers/etworld_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "viewers/material.hpp"
#include "viewers/skeleton.hpp"

namespace dnt::viewers {
namespace {

std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string trim_nul_space(std::string_view s) {
    std::size_t n = s.find('\0');
    if (n == std::string_view::npos) n = s.size();
    while (n > 0 && static_cast<unsigned char>(s[n - 1]) <= 0x20u) --n;
    std::size_t b = 0;
    while (b < n && static_cast<unsigned char>(s[b]) <= 0x20u) ++b;
    return std::string(s.substr(b, n - b));
}

void update_bounds(EtWorldSceneStats& st, float x, float y, float z) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
    if (!st.has_bounds) {
        st.bounds_min = {x, y, z};
        st.bounds_max = {x, y, z};
        st.has_bounds = true;
        return;
    }
    st.bounds_min[0] = std::min(st.bounds_min[0], x);
    st.bounds_min[1] = std::min(st.bounds_min[1], y);
    st.bounds_min[2] = std::min(st.bounds_min[2], z);
    st.bounds_max[0] = std::max(st.bounds_max[0], x);
    st.bounds_max[1] = std::max(st.bounds_max[1], y);
    st.bounds_max[2] = std::max(st.bounds_max[2], z);
}

void add_synthetic_material(Skn& skn, const std::string& name, const std::string& fx_name,
                            const std::array<float, 4>& diffuse, const std::array<float, 4>& ambient,
                            bool alpha_blend, float alpha = 1.0f, const std::string& texture = {}) {
    SknEntry e;
    e.entryName = name;
    e.fxFileName = fx_name;
    e.unknownA = std::max(alpha, 1.0e-4f);
    e.unknownB[0] = alpha_blend ? 1u : 0u;
    if (!texture.empty()) {
        SknParameter p;
        p.name = "g_DiffuseTex";
        p.type = SknParamType::String;
        p.stringVal = texture;
        e.parameters.push_back(std::move(p));
    }
    {
        SknParameter p;
        p.name = "g_MaterialDiffuse";
        p.type = SknParamType::Vec4;
        p.vec4 = diffuse;
        e.parameters.push_back(std::move(p));
    }
    {
        SknParameter p;
        p.name = "g_MaterialAmbient";
        p.type = SknParamType::Vec4;
        p.vec4 = ambient;
        e.parameters.push_back(std::move(p));
    }
    skn.entries.push_back(std::move(e));
}

void add_synthetic_mesh(Msh& msh, const std::string& name, std::vector<float> positions, std::vector<float> normals,
                        std::vector<float> uvs, std::vector<std::uint32_t> faces) {
    if (positions.empty() || faces.empty()) return;
    Mesh mesh;
    mesh.sceneName = "EtWorld";
    mesh.meshName = name;
    mesh.numVertex = static_cast<std::int32_t>(positions.size() / 3);
    mesh.numIndex = static_cast<std::int32_t>(faces.size());
    mesh.renderModeRaw = 0;
    mesh.renderMode = RenderMode::Triangles;
    mesh.data.vertexData = std::move(positions);
    mesh.data.normalData = std::move(normals);
    mesh.data.uvData = std::move(uvs);
    mesh.data.faceIndex.resize(faces.size());
    for (std::size_t i = 0; i < faces.size(); ++i) {
        mesh.data.faceIndex[i] = static_cast<std::int16_t>(static_cast<std::uint16_t>(faces[i] & 0xFFFFu));
    }
    msh.meshes.push_back(std::move(mesh));
    ++msh.header.numMesh;
}

void add_water_plane(EtWorldScene& scene, const EtSector& sec, const EtGridInfo& grid, EtWorldSceneStats& st) {
    const float x0 = sec.origin_x;
    const float z0 = sec.origin_z;
    const float x1 = sec.origin_x + static_cast<float>(grid.grid_width) * 100.0f;
    const float z1 = sec.origin_z + static_cast<float>(grid.grid_height) * 100.0f;
    const float y = sec.water.water_level;
    std::vector<float> pos = {x0, y, z0, x0, y, z1, x1, y, z1, x1, y, z0};
    std::vector<float> nrm = {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0};
    std::vector<float> uv = {0, 0, 0, 1, 1, 1, 1, 0};
    std::vector<std::uint32_t> faces = {0, 1, 2, 0, 2, 3};
    add_synthetic_mesh(scene.msh, "water", std::move(pos), std::move(nrm), std::move(uv), std::move(faces));
    add_synthetic_material(scene.skn, "water", "Flat.fx", {0.22f, 0.48f, 0.78f, 0.45f}, {0.22f, 0.48f, 0.78f, 0.45f},
                           true, 0.45f);
    update_bounds(st, x0, y, z0);
    update_bounds(st, x1, y, z0);
    update_bounds(st, x0, y, z1);
    update_bounds(st, x1, y, z1);
    ++st.water_planes;
}

void ensure_texture(const std::string& dds_name, const std::string& exact_path, const std::string& prefer_dir,
                    const EtWorldReadFn& read_path, const EtWorldResolveFn& resolve_asset, EtWorldScene& scene,
                    EtWorldSceneStats& st, std::unordered_map<std::string, bool>& seen) {
    const std::string cleaned = trim_nul_space(dds_name);
    if (cleaned.empty()) return;
    const std::string key = lower_ascii(cleaned);
    if (seen.find(key) != seen.end()) return;
    seen.emplace(key, true);
    std::vector<std::uint8_t> bytes;
    if (!exact_path.empty()) bytes = read_path(exact_path);
    if (bytes.empty() && resolve_asset) {
        const std::string resolved = resolve_asset(cleaned, prefer_dir);
        if (!resolved.empty()) bytes = read_path(resolved);
    }
    if (bytes.empty()) {
        ++st.textures_missing;
        return;
    }
    ++st.textures_resolved;
    scene.textures.emplace(key, std::move(bytes));
}

std::array<float, 4> normalize_weights(std::uint32_t packed) {
    const float w0 = static_cast<float>((packed >> 24) & 0xFFu);
    const float w1 = static_cast<float>((packed >> 16) & 0xFFu);
    const float w2 = static_cast<float>((packed >> 8) & 0xFFu);
    const float w3 = static_cast<float>(packed & 0xFFu);
    const float sum = w0 + w1 + w2 + w3;
    if (sum <= 0.0f) return {1.0f, 0.0f, 0.0f, 0.0f};
    return {w0 / sum, w1 / sum, w2 / sum, w3 / sum};
}

void build_terrain(const EtWorld& world, EtWorldScene& scene, EtWorldSceneStats& st,
                   const EtWorldReadFn& read_path, const EtWorldResolveFn& resolve_asset) {
    std::unordered_map<std::string, bool> seen_textures;
    const std::string tile_dir = world.world_folder + "\\Resource\\Tile";
    for (const EtSector& sec : world.sectors) {
        const EtSectorTerrain& t = sec.terrain;
        if (!t.has_heights || t.width_vertices < 2 || t.height_vertices < 2) continue;
        ++st.sectors_with_terrain;
        const int wv = t.width_vertices;
        const int hv = t.height_vertices;
        const float tile = sec.tile_size > 0.0f ? sec.tile_size : static_cast<float>(world.grid.tile_size);
        const float hmul = std::isfinite(t.height_multiply) ? t.height_multiply : 1.0f;
        const auto height_at = [&](int x, int y) -> float {
            if (x < 0) x = 0;
            if (y < 0) y = 0;
            if (x >= wv) x = wv - 1;
            if (y >= hv) y = hv - 1;
            return static_cast<float>(t.heights[static_cast<std::size_t>(y) * wv + x]) * hmul;
        };
        const int blocks_x = std::max(1, (t.tiles_x + ETWORLD_TERRAIN_BLOCK_TILES - 1) / ETWORLD_TERRAIN_BLOCK_TILES);
        const int blocks_y = std::max(1, (t.tiles_y + ETWORLD_TERRAIN_BLOCK_TILES - 1) / ETWORLD_TERRAIN_BLOCK_TILES);
        if (scene.terrain.capacity() < st.terrain_blocks + static_cast<int>(blocks_x) * blocks_y) {
            scene.terrain.reserve(st.terrain_blocks + static_cast<std::size_t>(blocks_x) * blocks_y);
        }
        for (int by = 0; by < blocks_y; ++by) {
            for (int bx = 0; bx < blocks_x; ++bx) {
                const int x0 = bx * ETWORLD_TERRAIN_BLOCK_TILES;
                const int y0 = by * ETWORLD_TERRAIN_BLOCK_TILES;
                const int bw = std::min(ETWORLD_TERRAIN_BLOCK_TILES, t.tiles_x - x0);
                const int bh = std::min(ETWORLD_TERRAIN_BLOCK_TILES, t.tiles_y - y0);
                if (bw <= 0 || bh <= 0) continue;
                TerrainBatch batch;
                const int block_index = by * blocks_x + bx;
                if (t.has_tex && block_index >= 0 && block_index < static_cast<int>(t.tex.blocks.size())) {
                    const EtTexBlock& tb = t.tex.blocks[static_cast<std::size_t>(block_index)];
                    for (std::size_t i = 0; i < 4; ++i) {
                        if (i < tb.layers.size()) batch.textures[i] = trim_nul_space(tb.layers[i]);
                        if (i < tb.distances.size() && std::isfinite(tb.distances[i]) && tb.distances[i] > 0.0f) {
                            batch.distances[i] = tb.distances[i];
                        }
                        if (i < tb.rotations.size() && std::isfinite(tb.rotations[i])) batch.rotations[i] = tb.rotations[i];
                    }
                }
                for (std::size_t i = 0; i < 4; ++i) batch.distances[i] = std::max(1.0f, batch.distances[i]);
                for (std::size_t i = 0; i < 4; ++i) {
                    if (batch.textures[i].empty()) continue;
                    const std::string rel = tile_dir + "\\" + batch.textures[i];
                    ensure_texture(batch.textures[i], rel, tile_dir, read_path, resolve_asset, scene, st, seen_textures);
                }
                const int vx = bw + 1;
                const int vy = bh + 1;
                batch.vertices.resize(static_cast<std::size_t>(vx) * vy);
                for (int ly = 0; ly < vy; ++ly) {
                    for (int lx = 0; lx < vx; ++lx) {
                        const int gx = x0 + lx;
                        const int gy = y0 + ly;
                        const std::size_t gi = static_cast<std::size_t>(gy) * wv + gx;
                        const float wx = sec.origin_x + static_cast<float>(gx) * tile;
                        const float wz = sec.origin_z + static_cast<float>(gy) * tile;
                        const float wy = height_at(gx, gy);
                        const float hl = height_at(gx - 1, gy);
                        const float hr = height_at(gx + 1, gy);
                        const float hu = height_at(gx, gy - 1);
                        const float hd = height_at(gx, gy + 1);
                        float nx = (hl - hr) / (2.0f * tile);
                        float ny = 1.0f;
                        float nz = (hu - hd) / (2.0f * tile);
                        const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
                        if (nl > 1e-6f) {
                            nx /= nl;
                            ny /= nl;
                            nz /= nl;
                        } else {
                            nx = nz = 0.0f;
                            ny = 1.0f;
                        }
                        TerrainVertex& v = batch.vertices[static_cast<std::size_t>(ly) * vx + lx];
                        v.pos[0] = wx;
                        v.pos[1] = wy;
                        v.pos[2] = wz;
                        v.nrm[0] = nx;
                        v.nrm[1] = ny;
                        v.nrm[2] = nz;
                        if (t.has_alpha && gi < t.alpha.size()) {
                            const std::array<float, 4> w = normalize_weights(t.alpha[gi]);
                            for (int k = 0; k < 4; ++k) v.weights[k] = w[k];
                        } else {
                            v.weights[0] = 1.0f;
                            v.weights[1] = v.weights[2] = v.weights[3] = 0.0f;
                        }
                        update_bounds(st, wx, wy, wz);
                    }
                }
                batch.indices.reserve(static_cast<std::size_t>(bw) * bh * 6);
                for (int ly = 0; ly < bh; ++ly) {
                    for (int lx = 0; lx < bw; ++lx) {
                        const std::uint32_t a = static_cast<std::uint32_t>(ly * vx + lx);
                        const std::uint32_t b = a + 1;
                        const std::uint32_t c = a + static_cast<std::uint32_t>(vx);
                        const std::uint32_t d = c + 1;
                        // Same diagonal split as CEtTerrain: A,C,D then A,D,B.
                        batch.indices.push_back(a);
                        batch.indices.push_back(c);
                        batch.indices.push_back(d);
                        batch.indices.push_back(a);
                        batch.indices.push_back(d);
                        batch.indices.push_back(b);
                    }
                }
                ++st.terrain_blocks;
                st.terrain_vertices += vx * vy;
                st.terrain_triangles += bw * bh * 2;
                scene.terrain.push_back(std::move(batch));
            }
        }
    }
}

// --- Prop transform (DnWorldProp::UpdateMatrix + MatrixEx row-vector conventions) -------------
Mat4 prop_world_matrix(const EtSector& sec, const EtProp& p) {
    const float tile = sec.tile_size > 0.0f ? sec.tile_size : 50.0f;
    const float tw = static_cast<float>(std::max(0, sec.terrain.width_vertices));
    const float th = static_cast<float>(std::max(0, sec.terrain.height_vertices));
    const float off_x = sec.center_x - (tw * tile) * 0.5f;
    const float off_z = sec.center_z - (th * tile) * 0.5f;

    auto rotate_axis = [](const Vec3& v, const Vec3& axis, float angle) -> Vec3 {
        const float c = std::cos(angle);
        const float s = std::sin(angle);
        const float t = 1.0f - c;
        const float x = axis[0], y = axis[1], z = axis[2];
        // D3DXMatrixRotationAxis (row-vector): out = v * R.
        const float m00 = t * x * x + c, m01 = t * x * y - s * z, m02 = t * x * z + s * y;
        const float m10 = t * x * y + s * z, m11 = t * y * y + c, m12 = t * y * z + s * x;
        const float m20 = t * x * z - s * y, m21 = t * y * z - s * x, m22 = t * z * z + c;
        return Vec3{v[0] * m00 + v[1] * m10 + v[2] * m20,
                    v[0] * m01 + v[1] * m11 + v[2] * m21,
                    v[0] * m02 + v[1] * m12 + v[2] * m22};
    };
    auto normalize = [](const Vec3& v) -> Vec3 {
        const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        return l > 1e-8f ? Vec3{v[0] / l, v[1] / l, v[2] / l} : Vec3{0, 1, 0};
    };
    const float d2r = 3.14159265358979323846f / 180.0f;
    Vec3 ax{1, 0, 0}, ay{0, 1, 0}, az{0, 0, 1};
    // RotatePitch (x, +angle), RotateRoll (z, -angle), RotateYaw (y, -angle).
    if (p.rotation[0] != 0.0f) {
        const float a = p.rotation[0] * d2r;
        ay = normalize(rotate_axis(ay, ax, a));
        az = normalize(rotate_axis(az, ax, a));
    }
    if (p.rotation[2] != 0.0f) {
        const float a = -p.rotation[2] * d2r;
        ax = normalize(rotate_axis(ax, az, a));
        ay = normalize(rotate_axis(ay, az, a));
    }
    if (p.rotation[1] != 0.0f) {
        const float a = -p.rotation[1] * d2r;
        ax = normalize(rotate_axis(ax, ay, a));
        az = normalize(rotate_axis(az, ay, a));
    }
    Mat4 rot{};
    rot[0] = ax[0]; rot[1] = ax[1]; rot[2] = ax[2]; rot[3] = 0.0f;
    rot[4] = ay[0]; rot[5] = ay[1]; rot[6] = ay[2]; rot[7] = 0.0f;
    rot[8] = az[0]; rot[9] = az[1]; rot[10] = az[2]; rot[11] = 0.0f;
    rot[12] = p.position[0] + off_x;
    rot[13] = p.position[1];
    rot[14] = p.position[2] + off_z;
    rot[15] = 1.0f;
    Mat4 scale = mat_identity();
    scale[0] = p.scale[0];
    scale[5] = p.scale[1];
    scale[10] = p.scale[2];
    return mat_mul(scale, rot);
}

std::string dir_of_path(std::string_view path) {
    const std::size_t slash = path.rfind('\\');
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash));
}

struct PropAssetCacheEntry {
    bool ok = false;
    Msh msh;
    Skn skn;
    std::vector<MeshMaterial> materials;
    std::string skn_path;
    std::string msh_path;
};

constexpr std::uint32_t kWorldPalette[] = {0x4E9A9Au, 0xB86B4Bu, 0x7C9C5Au, 0x9A6B9Au,
                                           0xC2A34Eu, 0x5A7FB8u, 0xB85A6Bu, 0x7A8A9Au};

void add_prop_mesh(EtWorldScene& scene, EtWorldSceneStats& st, const Msh& msh, const Skn& skn,
                   const std::vector<MeshMaterial>& mats, const Mat4& world, std::size_t mesh_index,
                   std::size_t prop_index, const std::string& prop_dir, const EtWorldReadFn& read_path,
                   const EtWorldResolveFn& resolve_asset, std::unordered_map<std::string, bool>& seen_textures) {
    if (mesh_index >= msh.meshes.size()) return;
    const Mesh& mesh = msh.meshes[mesh_index];
    const MeshMaterial* mat = mesh_index < mats.size() ? &mats[mesh_index] : nullptr;
    if (mat && mat->valid && mat->skipSubmesh) return;
    const std::size_t vertex_count = mesh.data.vertexData.size() / 3;
    if (vertex_count == 0 || vertex_count > 60000) return;
    std::vector<std::uint32_t> faces = build_faces(mesh);
    if (faces.empty()) return;
    std::size_t w = 0;
    for (std::size_t i = 0; i + 2 < faces.size(); i += 3) {
        const std::uint32_t a = faces[i], b = faces[i + 1], c = faces[i + 2];
        if (a < vertex_count && b < vertex_count && c < vertex_count) {
            faces[w++] = a;
            faces[w++] = b;
            faces[w++] = c;
        }
    }
    faces.resize(w);
    if (faces.empty()) return;

    std::vector<float> pos(vertex_count * 3), nrm(vertex_count * 3), uv(vertex_count * 2, 0.0f);
    for (std::size_t i = 0; i < vertex_count; ++i) {
        const Vec3 lp{mesh.data.vertexData[i * 3 + 0], mesh.data.vertexData[i * 3 + 1], mesh.data.vertexData[i * 3 + 2]};
        const Vec3 ln = i * 3 + 2 < mesh.data.normalData.size()
                            ? Vec3{mesh.data.normalData[i * 3 + 0], mesh.data.normalData[i * 3 + 1],
                                   mesh.data.normalData[i * 3 + 2]}
                            : Vec3{0, 1, 0};
        const Vec3 wp = mat_transform_point(world, lp);
        Vec3 wn = mat_transform_direction(world, ln);
        const float nl = std::sqrt(wn[0] * wn[0] + wn[1] * wn[1] + wn[2] * wn[2]);
        if (nl > 1e-8f) {
            wn[0] /= nl;
            wn[1] /= nl;
            wn[2] /= nl;
        } else {
            wn = {0, 1, 0};
        }
        pos[i * 3 + 0] = wp[0];
        pos[i * 3 + 1] = wp[1];
        pos[i * 3 + 2] = wp[2];
        nrm[i * 3 + 0] = wn[0];
        nrm[i * 3 + 1] = wn[1];
        nrm[i * 3 + 2] = wn[2];
        if (i * 2 + 1 < mesh.data.uvData.size()) {
            uv[i * 2 + 0] = mesh.data.uvData[i * 2 + 0];
            uv[i * 2 + 1] = mesh.data.uvData[i * 2 + 1];
        }
        update_bounds(st, wp[0], wp[1], wp[2]);
    }
    std::string mat_name = mesh.meshName.empty() ? ("prop_" + std::to_string(prop_index) + "_" + std::to_string(mesh_index)) : mesh.meshName;
    if (mat && mat->valid) {
        const std::string dds = trim_nul_space(mat->diffuseTexName);
        if (!dds.empty()) {
            ensure_texture(dds, "", prop_dir, read_path, resolve_asset, scene, st, seen_textures);
        }
        const float alpha = mat->hasAmbientParam ? mat->alpha : mat->ambient[3];
        add_synthetic_material(scene.skn, mat_name, mat->fxName.empty() ? "Diffuse.fx" : mat->fxName, mat->diffuse,
                               mat->ambient, mat->alphaBlend || mat->alpha < 1.0f, alpha, dds);
    } else {
        const std::uint32_t rgb = kWorldPalette[(prop_index + mesh_index) % (sizeof(kWorldPalette) / sizeof(kWorldPalette[0]))];
        const std::array<float, 4> col{static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
                                       static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
                                       static_cast<float>(rgb & 0xFF) / 255.0f, 1.0f};
        add_synthetic_material(scene.skn, mat_name, "Flat.fx", col, col, false);
    }
    const int tri_count = static_cast<int>(faces.size() / 3);
    add_synthetic_mesh(scene.msh, mat_name, std::move(pos), std::move(nrm), std::move(uv), std::move(faces));
    ++st.prop_meshes;
    st.prop_vertices += static_cast<int>(vertex_count);
    st.prop_triangles += tri_count;
}

void build_props(const EtWorld& world, const EtWorldSceneOptions& options, EtWorldScene& scene,
                 EtWorldSceneStats& st, const EtWorldReadFn& read_path, const EtWorldResolveFn& resolve_asset) {
    std::unordered_map<std::string, PropAssetCacheEntry> cache;
    std::unordered_map<std::string, bool> seen_textures;
    const std::string prop_root = world.world_folder + "\\Resource\\Prop";
    for (const EtSector& sec : world.sectors) {
        if (!sec.has_prop_info) continue;
        st.props_total += static_cast<int>(sec.prop_info.props.size());
        for (std::size_t pi = 0; pi < sec.prop_info.props.size(); ++pi) {
            if (options.max_props > 0 && (st.props_loaded + st.props_missing_asset + st.props_failed) >= options.max_props) {
                if (st.warnings.size() < 32) st.warnings.push_back("prop preview limited to " + std::to_string(options.max_props));
                break;
            }
            const EtProp& prop = sec.prop_info.props[pi];
            if (prop.name.empty()) { ++st.props_skipped; continue; }
            if (lower_ascii(prop.name) == "camera.skn") { ++st.props_skipped; continue; }
            const std::string key = lower_ascii(prop.name);
            auto cit = cache.find(key);
            if (cit == cache.end()) {
                PropAssetCacheEntry entry;
                const std::string skn_path = resolve_asset ? resolve_asset(prop.name, prop_root) : std::string();
                if (!skn_path.empty()) {
                    entry.skn_path = skn_path;
                    std::vector<std::uint8_t> sb = read_path(skn_path);
                    std::string perr;
                    if (!sb.empty() && parse_skn(sb, entry.skn, &perr)) {
                        const std::string msh_name = trim_nul_space(entry.skn.mshFileName);
                        const std::string skn_dir = dir_of_path(skn_path);
                        std::string msh_path;
                        if (!msh_name.empty()) msh_path = resolve_asset(msh_name, skn_dir.empty() ? prop_root : skn_dir);
                        if (msh_path.empty()) {
                            // fall back to same stem + .msh next to the SKN
                            std::string stem = trim_nul_space(prop.name);
                            if (stem.size() >= 4 && lower_ascii(stem.substr(stem.size() - 4)) == ".skn") stem.resize(stem.size() - 4);
                            msh_path = resolve_asset(stem + ".msh", skn_dir.empty() ? prop_root : skn_dir);
                        }
                        if (!msh_path.empty()) {
                            entry.msh_path = msh_path;
                            std::vector<std::uint8_t> mb = read_path(msh_path);
                            if (!mb.empty() && parse_msh(mb, entry.msh, &perr)) {
                                entry.materials = resolve_materials(entry.msh, &entry.skn);
                                entry.ok = true;
                            }
                        }
                    }
                }
                cit = cache.emplace(key, std::move(entry)).first;
            }
            const PropAssetCacheEntry& asset = cit->second;
            if (!asset.ok) {
                ++st.props_missing_asset;
                if (st.warnings.size() < 32) st.warnings.push_back("prop asset missing/failed: " + prop.name);
                continue;
            }
            const Mat4 world_m = prop_world_matrix(sec, prop);
            const std::string prop_dir = dir_of_path(asset.msh_path.empty() ? asset.skn_path : asset.msh_path);
            for (std::size_t mi = 0; mi < asset.msh.meshes.size(); ++mi) {
                add_prop_mesh(scene, st, asset.msh, asset.skn, asset.materials, world_m, mi, pi, prop_dir, read_path,
                              resolve_asset, seen_textures);
            }
            ++st.props_loaded;
        }
        if (options.max_props > 0 && (st.props_loaded + st.props_missing_asset + st.props_failed) >= options.max_props) break;
    }
}

} // namespace

bool build_etworld_scene(const EtWorld& world, const EtWorldSceneOptions& options, const EtWorldReadFn& read_path,
                         const EtWorldResolveFn& resolve_asset, EtWorldScene& out, std::string* error) {
    out = EtWorldScene{};
    if (!read_path) {
        if (error) *error = "no read callback";
        return false;
    }
    if (options.terrain) build_terrain(world, out, out.stats, read_path, resolve_asset);
    if (options.water) {
        for (const EtSector& sec : world.sectors) {
            if (sec.water.present && sec.water.enabled) {
                add_water_plane(out, sec, world.grid, out.stats);
            }
        }
    }
    if (options.props) build_props(world, options, out, out.stats, read_path, resolve_asset);
    return true;
}

} // namespace dnt::viewers
