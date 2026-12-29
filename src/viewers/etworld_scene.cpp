#include "viewers/etworld_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

#include "viewers/dds.hpp"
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

// --- Generated RGBA8 DDS for per-pixel water transparency -----------------------------------
constexpr std::array<std::uint8_t, 3> kWaterTint{56u, 122u, 199u}; // 0.22, 0.48, 0.78

void put_u32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (int i = 0; i < 4; ++i) out.push_back(static_cast<std::uint8_t>((v >> (8 * i)) & 0xFFu));
}

// `rgba` is tightly packed R,G,B,A rows; DDS stores little-endian 32-bit BGRA words.
std::vector<std::uint8_t> make_rgba8_dds(std::uint32_t w, std::uint32_t h, const std::vector<std::uint8_t>& rgba) {
    std::vector<std::uint8_t> out;
    out.reserve(128u + rgba.size());
    put_u32(out, DDS_MAGIC);
    put_u32(out, DDS_HEADER_DW_SIZE);
    put_u32(out, DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT);
    put_u32(out, h);
    put_u32(out, w);
    put_u32(out, w * 4u); // dwPitchOrLinearSize
    put_u32(out, 0u);     // dwDepth
    put_u32(out, 0u);     // dwMipMapCount
    for (int i = 0; i < 11; ++i) put_u32(out, 0u); // dwReserved1
    put_u32(out, DDS_PIXELFORMAT_DW_SIZE);
    put_u32(out, DDPF_RGB | DDPF_ALPHAPIXELS);
    put_u32(out, 0u); // dwFourCC
    put_u32(out, 32u);
    put_u32(out, 0x00FF0000u); // R
    put_u32(out, 0x0000FF00u); // G
    put_u32(out, 0x000000FFu); // B
    put_u32(out, 0xFF000000u); // A
    put_u32(out, DDSCAPS_TEXTURE);
    put_u32(out, 0u); // dwCaps2
    put_u32(out, 0u); // dwCaps3
    put_u32(out, 0u); // dwCaps4
    put_u32(out, 0u); // dwReserved2
    const std::uint64_t pixels = static_cast<std::uint64_t>(w) * h;
    if (rgba.size() >= pixels * 4u) {
        for (std::uint64_t i = 0; i < pixels; ++i) {
            out.push_back(rgba[static_cast<std::size_t>(i) * 4u + 2u]);
            out.push_back(rgba[static_cast<std::size_t>(i) * 4u + 1u]);
            out.push_back(rgba[static_cast<std::size_t>(i) * 4u + 0u]);
            out.push_back(rgba[static_cast<std::size_t>(i) * 4u + 3u]);
        }
    }
    return out;
}

// Builds a 32-bit RGBA8 DDS whose alpha comes from the Water.ini alpha map (scaled by revisionAlpha).
// An empty/invalid alpha map yields a 1x1 opaque tinted fallback texture.
std::vector<std::uint8_t> make_water_alpha_dds(int aw, int ah, const std::vector<std::uint8_t>& alpha,
                                               float revision_alpha,
                                               std::array<std::uint8_t, 3> tint = kWaterTint) {
    std::uint32_t w = 1, h = 1;
    const std::uint64_t cells = static_cast<std::uint64_t>(aw) * static_cast<std::uint64_t>(ah);
    if (aw > 0 && ah > 0 && aw <= 2048 && ah <= 2048 && cells <= 4'000'000ull &&
        (!alpha.empty() || cells == 1)) {
        w = static_cast<std::uint32_t>(aw);
        h = static_cast<std::uint32_t>(ah);
    }
    const float rev = std::isfinite(revision_alpha) ? std::clamp(revision_alpha, 0.0f, 4.0f) : 1.0f;
    const std::uint64_t n = static_cast<std::uint64_t>(w) * h;
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(n) * 4u);
    for (std::uint64_t i = 0; i < n; ++i) {
        const float a = alpha.empty() ? 255.0f
                                      : static_cast<float>(alpha[static_cast<std::size_t>(i) % alpha.size()]) * rev;
        rgba[static_cast<std::size_t>(i) * 4u + 0u] = tint[0];
        rgba[static_cast<std::size_t>(i) * 4u + 1u] = tint[1];
        rgba[static_cast<std::size_t>(i) * 4u + 2u] = tint[2];
        rgba[static_cast<std::size_t>(i) * 4u + 3u] = static_cast<std::uint8_t>(std::clamp(a, 0.0f, 255.0f));
    }
    return make_rgba8_dds(w, h, rgba);
}

std::pair<float, float> sector_offset(const EtSector& sec) {
    const float tile = sec.tile_size > 0.0f ? sec.tile_size : 50.0f;
    const float tw = static_cast<float>(std::max(0, sec.terrain.width_vertices));
    const float th = static_cast<float>(std::max(0, sec.terrain.height_vertices));
    return {sec.center_x - (tw * tile) * 0.5f, sec.center_z - (th * tile) * 0.5f};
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
    const std::string key = "__world_water_alpha_" + std::to_string(sec.x) + "_" + std::to_string(sec.y) + ".dds";
    scene.textures.emplace(key, make_water_alpha_dds(sec.water.alpha_width, sec.water.alpha_height, sec.water.alpha,
                                                     sec.water.revision_alpha));
    ++st.water_alpha_textures;
    add_synthetic_mesh(scene.msh, "water", std::move(pos), std::move(nrm), std::move(uv), std::move(faces));
    // Flat.fx: rgb = texel.rgb * ambient.rgb, alpha = ambient.a * texel.a (client kMeshPS parity).
    add_synthetic_material(scene.skn, "water", "Flat.fx", {1.0f, 1.0f, 1.0f, 0.75f}, {1.0f, 1.0f, 1.0f, 0.75f},
                           true, 0.75f, key);
    update_bounds(st, x0, y, z0);
    update_bounds(st, x1, y, z0);
    update_bounds(st, x0, y, z1);
    update_bounds(st, x1, y, z1);
    ++st.water_planes;
}

void add_rivers(EtWorldScene& scene, const EtSector& sec, EtWorldSceneStats& st) {
    if (sec.water.rivers.empty()) return;
    const auto [off_x, off_z] = sector_offset(sec);
    constexpr std::array<std::uint8_t, 3> kRiverTint{70u, 148u, 220u};
    for (std::size_t ri = 0; ri < sec.water.rivers.size(); ++ri) {
        const EtWaterRiver& rv = sec.water.rivers[ri];
        if (rv.points.size() < 2 || !std::isfinite(rv.width) || rv.width <= 0.0f) continue;
        const std::size_t n = std::min<std::size_t>(rv.points.size(), 4000);
        std::string tex_key;
        if (rv.alpha_width > 0 && rv.alpha_height > 0 && !rv.alpha.empty()) {
            tex_key = "__world_river_alpha_" + std::to_string(sec.x) + "_" + std::to_string(sec.y) + "_" +
                      std::to_string(ri) + ".dds";
            scene.textures.emplace(tex_key, make_water_alpha_dds(rv.alpha_width, rv.alpha_height, rv.alpha,
                                                                 rv.revision_alpha, kRiverTint));
            ++st.water_alpha_textures;
        }
        std::vector<float> pos, nrm, uv;
        std::vector<std::uint32_t> faces;
        pos.reserve(n * 6);
        nrm.reserve(n * 6);
        uv.reserve(n * 4);
        faces.reserve((n - 1) * 6);
        for (std::size_t pi = 0; pi < n; ++pi) {
            const std::array<float, 3>& a = rv.points[std::max<std::size_t>(pi, 1) - 1];
            const std::array<float, 3>& b = rv.points[std::min(n - 1, pi + 1)];
            float dx = b[0] - a[0], dz = b[2] - a[2];
            const float dl = std::sqrt(dx * dx + dz * dz);
            if (dl > 1e-4f) {
                dx /= dl;
                dz /= dl;
            } else {
                dx = 1.0f;
                dz = 0.0f;
            }
            // side = normalize(dir) x (0,1,0) = (-dz, 0, dx)
            const float side_x = -dz, side_z = dx;
            const float hw = rv.width * 0.5f;
            const float px = rv.points[pi][0] + off_x;
            const float py = rv.points[pi][1];
            const float pz = rv.points[pi][2] + off_z;
            pos.push_back(px - side_x * hw); pos.push_back(py); pos.push_back(pz - side_z * hw);
            pos.push_back(px + side_x * hw); pos.push_back(py); pos.push_back(pz + side_z * hw);
            nrm.insert(nrm.end(), {0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f});
            const float v = static_cast<float>(pi) / static_cast<float>(n - 1);
            uv.insert(uv.end(), {0.0f, v, 1.0f, v});
            if (pi + 1 < n) {
                const std::uint32_t o = static_cast<std::uint32_t>(pi * 2);
                faces.insert(faces.end(), {o, o + 2, o + 1, o + 1, o + 2, o + 3});
            }
            update_bounds(st, px - side_x * hw, py, pz - side_z * hw);
            update_bounds(st, px + side_x * hw, py, pz + side_z * hw);
        }
        const std::string name = "river_" + std::to_string(sec.x) + "_" + std::to_string(sec.y) + "_" +
                                 std::to_string(ri);
        add_synthetic_mesh(scene.msh, name, std::move(pos), std::move(nrm), std::move(uv), std::move(faces));
        const std::array<float, 4> rgb = tex_key.empty() ? std::array<float, 4>{0.27f, 0.58f, 0.86f, 1.0f}
                                                         : std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f};
        add_synthetic_material(scene.skn, name, "Flat.fx", rgb, std::array<float, 4>{rgb[0], rgb[1], rgb[2], 0.60f},
                               true, 0.60f, tex_key);
        ++st.river_count;
        st.river_quads += static_cast<int>(n - 1);
    }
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

// --- Optional spatial overlays (event areas, decals, navigation) -----------------------------
std::array<float, 4> event_area_color(int control_id) {
    switch (control_id) {
        case 0: return {0.20f, 0.90f, 0.35f, 0.22f}; // spawn
        case 1: return {0.25f, 0.60f, 1.00f, 0.22f}; // event / gate
        case 2: return {0.75f, 0.75f, 0.85f, 0.20f}; // fog
        case 5: return {0.95f, 0.30f, 0.25f, 0.22f}; // monster
        default: return {0.95f, 0.75f, 0.20f, 0.20f};
    }
}

void build_event_areas(const EtWorld& world, const EtWorldSceneOptions& options, EtWorldScene& scene,
                       EtWorldSceneStats& st) {
    if (!options.show_event_areas || options.max_event_areas <= 0) return;
    struct Group {
        std::array<float, 4> color{};
        std::vector<float> pos, nrm, uv;
        std::vector<std::uint32_t> faces;
        int areas = 0;
    };
    std::map<int, Group> groups;
    int drawn = 0;
    bool capped = false;
    constexpr float d2r = 3.14159265358979323846f / 180.0f;
    for (const EtSector& sec : world.sectors) {
        if (capped) break;
        if (!sec.has_event_info) continue;
        const auto [off_x, off_z] = sector_offset(sec);
        for (const EtEventArea& a : sec.event_info.areas) {
            if (drawn >= options.max_event_areas) {
                if (st.warnings.size() < 32) st.warnings.push_back("event area overlays limited");
                capped = true;
                break;
            }
            Group& g = groups[a.control_id];
            g.color = event_area_color(a.control_id);
            const float ang = -a.rotate * d2r; // row-vector Y rotation, same convention as props
            const float c = std::cos(ang), s = std::sin(ang);
            const float cx = (a.min[0] + a.max[0]) * 0.5f + off_x;
            const float cz = (a.min[2] + a.max[2]) * 0.5f + off_z;
            auto rot = [&](float wx, float wz) -> std::pair<float, float> {
                const float dx = wx - cx, dz = wz - cz;
                return {cx + dx * c - dz * s, cz + dx * s + dz * c};
            };
            const float y0 = std::min(a.min[1], a.max[1]);
            float y1 = std::max(a.min[1], a.max[1]);
            if (y1 - y0 < 10.0f) y1 = y0 + 100.0f;
            const auto [x0, z0] = rot(a.min[0] + off_x, a.min[2] + off_z);
            const auto [x1, z1] = rot(a.max[0] + off_x, a.min[2] + off_z);
            const auto [x2, z2] = rot(a.max[0] + off_x, a.max[2] + off_z);
            const auto [x3, z3] = rot(a.min[0] + off_x, a.max[2] + off_z);
            const std::uint32_t base = static_cast<std::uint32_t>(g.pos.size() / 3);
            g.pos.insert(g.pos.end(),
                         {x0, y0, z0, x1, y0, z1, x2, y0, z2, x3, y0, z3,
                          x0, y1, z0, x1, y1, z1, x2, y1, z2, x3, y1, z3});
            for (int i = 0; i < 8; ++i) g.nrm.insert(g.nrm.end(), {0.0f, 1.0f, 0.0f});
            for (int i = 0; i < 8; ++i) g.uv.insert(g.uv.end(), {0.0f, 0.0f});
            g.faces.insert(g.faces.end(),
                           {base + 4, base + 5, base + 6, base + 4, base + 6, base + 7, // top
                            base + 0, base + 2, base + 1, base + 0, base + 3, base + 2, // bottom
                            base + 0, base + 1, base + 5, base + 0, base + 5, base + 4, // front
                            base + 1, base + 2, base + 6, base + 1, base + 6, base + 5, // right
                            base + 2, base + 3, base + 7, base + 2, base + 7, base + 6, // back
                            base + 3, base + 0, base + 4, base + 3, base + 4, base + 7}); // left
            ++g.areas;
            ++drawn;
            update_bounds(st, x0, y0, z0);
            update_bounds(st, x2, y1, z2);
        }
    }
    for (auto& kv : groups) {
        Group& g = kv.second;
        const std::string name = "event_area_" + std::to_string(kv.first);
        add_synthetic_mesh(scene.msh, name, std::move(g.pos), std::move(g.nrm), std::move(g.uv), std::move(g.faces));
        add_synthetic_material(scene.skn, name, "Flat.fx", g.color, g.color, true, g.color[3]);
    }
    st.event_area_overlays = drawn;
}

float sample_terrain_height(const EtWorld& world, float x, float z) {
    for (const EtSector& sec : world.sectors) {
        const EtSectorTerrain& t = sec.terrain;
        if (!t.has_heights || t.width_vertices < 2 || t.height_vertices < 2 || sec.tile_size <= 0.0f) continue;
        const float w = static_cast<float>(t.width_vertices - 1) * sec.tile_size;
        const float h = static_cast<float>(t.height_vertices - 1) * sec.tile_size;
        if (x < sec.origin_x || x > sec.origin_x + w || z < sec.origin_z || z > sec.origin_z + h) continue;
        const int gx = std::clamp(static_cast<int>((x - sec.origin_x) / sec.tile_size), 0, t.width_vertices - 1);
        const int gy = std::clamp(static_cast<int>((z - sec.origin_z) / sec.tile_size), 0, t.height_vertices - 1);
        return t.heights[static_cast<std::size_t>(gy) * t.width_vertices + gx] * t.height_multiply;
    }
    return 0.0f;
}

void build_decals(const EtWorld& world, const EtWorldSceneOptions& options, const EtWorldReadFn& read_path,
                  const EtWorldResolveFn& resolve_asset, EtWorldScene& scene, EtWorldSceneStats& st) {
    if (!options.show_decals || options.max_decals <= 0) return;
    std::unordered_map<std::string, bool> seen_textures;
    const std::string decal_dir = world.world_folder + "\\Resource\\Decal";
    int drawn = 0;
    bool capped = false;
    constexpr float d2r = 3.14159265358979323846f / 180.0f;
    for (const EtSector& sec : world.sectors) {
        if (capped) break;
        if (!sec.has_decal_info) continue;
        for (const EtDecal& d : sec.decals) {
            if (drawn >= options.max_decals) {
                if (st.warnings.size() < 32) st.warnings.push_back("decal overlays limited");
                capped = true;
                break;
            }
            const std::string dds = trim_nul_space(d.texture);
            std::string tex_key;
            if (!dds.empty()) {
                tex_key = lower_ascii(dds);
                ensure_texture(dds, "", decal_dir, read_path, resolve_asset, scene, st, seen_textures);
                if (scene.textures.find(tex_key) == scene.textures.end()) tex_key.clear();
            }
            const float radius = std::isfinite(d.radius) && d.radius > 0.0f ? std::min(d.radius, 20000.0f) : 100.0f;
            const float a = -d.rotate * d2r;
            const float c = std::cos(a), s = std::sin(a);
            const float y = sample_terrain_height(world, d.pos[0], d.pos[1]) + 5.0f;
            auto rot = [&](float dx, float dz) -> std::pair<float, float> {
                return {d.pos[0] + dx * c - dz * s, d.pos[1] + dx * s + dz * c};
            };
            const auto [x0, z0] = rot(-radius, -radius);
            const auto [x1, z1] = rot(radius, -radius);
            const auto [x2, z2] = rot(radius, radius);
            const auto [x3, z3] = rot(-radius, radius);
            std::vector<float> pos = {x0, y, z0, x0, y, z1, x1, y, z1, x1, y, z0};
            std::vector<float> nrm = {0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, 0};
            std::vector<float> uv = {0, 0, 0, 1, 1, 1, 1, 0};
            std::vector<std::uint32_t> faces = {0, 1, 2, 0, 2, 3};
            const std::string name = "decal_" + std::to_string(drawn);
            add_synthetic_mesh(scene.msh, name, std::move(pos), std::move(nrm), std::move(uv), std::move(faces));
            const float alpha = std::isfinite(d.alpha) ? std::clamp(d.alpha, 0.0f, 1.0f) : 1.0f;
            const std::array<float, 4> col{d.color[0], d.color[1], d.color[2], alpha};
            const std::array<float, 4> rgb = tex_key.empty() ? col : std::array<float, 4>{1.0f, 1.0f, 1.0f, 1.0f};
            add_synthetic_material(scene.skn, name, "Flat.fx", rgb, std::array<float, 4>{rgb[0], rgb[1], rgb[2], alpha},
                                   true, alpha, tex_key);
            ++drawn;
            update_bounds(st, x0, y, z0);
            update_bounds(st, x2, y, z2);
        }
    }
    st.decal_overlays = drawn;
}

void build_navmesh(const EtWorld& world, const EtWorldSceneOptions& options, EtWorldScene& scene,
                   EtWorldSceneStats& st) {
    if (!options.show_navmesh) return;
    constexpr int kChunkCells = 20000; // 3 verts/cell and 3 uint16 indices/cell stay within 65535
    constexpr std::array<float, 4> col{0.15f, 0.85f, 0.95f, 0.18f};
    std::vector<float> pos, nrm, uv;
    std::vector<std::uint32_t> faces;
    int cells = 0;
    int chunk = 0;
    const auto flush = [&]() {
        if (faces.empty()) return;
        const std::string name = "navmesh_" + std::to_string(chunk++);
        add_synthetic_mesh(scene.msh, name, std::move(pos), std::move(nrm), std::move(uv), std::move(faces));
        add_synthetic_material(scene.skn, name, "Flat.fx", col, col, true, col[3]);
        pos.clear(); nrm.clear(); uv.clear(); faces.clear();
    };
    for (const EtSector& sec : world.sectors) {
        if (!sec.has_navmesh) continue;
        for (const EtNavCell& c : sec.navmesh.cells) {
            if (cells % kChunkCells == 0 && cells > 0) flush();
            const std::uint32_t base = static_cast<std::uint32_t>(pos.size() / 3);
            for (int v = 0; v < 3; ++v) {
                const float wx = c.vertex[v][0] + sec.center_x;
                const float wy = c.vertex[v][1];
                const float wz = c.vertex[v][2] + sec.center_z;
                pos.push_back(wx); pos.push_back(wy); pos.push_back(wz);
                nrm.insert(nrm.end(), {0.0f, 1.0f, 0.0f});
                uv.insert(uv.end(), {0.0f, 0.0f});
                update_bounds(st, wx, wy, wz);
            }
            faces.insert(faces.end(), {base, base + 1, base + 2});
            ++cells;
            ++st.navmesh_triangles;
        }
    }
    flush();
    st.navmesh_cells = cells;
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
            if (!sec.water.present) continue;
            if (sec.water.enabled) add_water_plane(out, sec, world.grid, out.stats);
            if (options.show_rivers) add_rivers(out, sec, out.stats);
        }
    }
    if (options.props) build_props(world, options, out, out.stats, read_path, resolve_asset);
    build_event_areas(world, options, out, out.stats);
    build_decals(world, options, read_path, resolve_asset, out, out.stats);
    build_navmesh(world, options, out, out.stats);
    return true;
}

} // namespace dnt::viewers
