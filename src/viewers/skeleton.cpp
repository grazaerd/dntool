#include "viewers/skeleton.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace dnt::viewers {
namespace {

inline std::string trim_ascii(std::string_view s) {
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && static_cast<unsigned char>(s[b]) <= 0x20u) ++b;
    while (e > b && static_cast<unsigned char>(s[e - 1]) <= 0x20u) --e;
    return std::string(s.substr(b, e - b));
}

inline char lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

Mat4 compute_world_impl(const AniBoneData& bone, int anim_index, float frame,
                        const std::unordered_map<std::string, const AniBoneData*>& ani_bones,
                        std::unordered_map<std::string, Mat4>& cache, int depth) {
    const std::string name = normalize_bone_name(bone.boneName);
    if (auto it = cache.find(name); it != cache.end()) return it->second;

    if (anim_index < 0 || static_cast<std::size_t>(anim_index) >= bone.aniData.size()) {
        const Mat4 id = mat_identity();
        cache[name] = id;
        return id;
    }
    const AniBoneDataAniData& d = bone.aniData[static_cast<std::size_t>(anim_index)];

    Vec3 pos = sample_vec3(d.initialPosition, d.translationFrames, d.translationTransformations, frame);
    Quat rot = sample_quat_slerp(d.initialRotation, d.rotationFrames, d.rotationTransformations, frame);
    Vec3 scl = sample_vec3(d.initialScaling, d.scalingFrames, d.scalingTransformations, frame);

    const float rl = std::sqrt(rot[0] * rot[0] + rot[1] * rot[1] + rot[2] * rot[2] + rot[3] * rot[3]);
    if (rl > 1e-6f) {
        rot[0] /= rl;
        rot[1] /= rl;
        rot[2] /= rl;
        rot[3] /= rl;
    } else {
        rot = {0.0f, 0.0f, 0.0f, 1.0f};
    }

    const std::string parent = normalize_bone_name(bone.parentBone);
    const AniBoneData* pb = nullptr;
    if (!parent.empty() && parent != name) {
        if (auto it = ani_bones.find(parent); it != ani_bones.end()) pb = it->second;
    }

    // Preview root motion in place: root keeps base X/Z; vertical (Y) motion is preserved.
    if (pb == nullptr) {
        pos[0] = d.initialPosition[0];
        pos[2] = d.initialPosition[2];
    }

    Mat4 world = mat_trs(pos, rot, scl);
    if (depth < 64 && pb != nullptr) {
        world = mat_mul(world, compute_world_impl(*pb, anim_index, frame, ani_bones, cache, depth + 1));
    }
    cache[name] = world;
    return world;
}

std::unordered_map<std::string, const AniBoneData*> index_ani_bones(const Ani& ani) {
    std::unordered_map<std::string, const AniBoneData*> map;
    map.reserve(ani.animationData.size());
    for (const AniBoneData& b : ani.animationData) map[normalize_bone_name(b.boneName)] = &b;
    return map;
}

std::unordered_map<std::string, std::size_t> index_msh_bones(const Msh& msh) {
    std::unordered_map<std::string, std::size_t> map;
    map.reserve(msh.bones.size());
    for (std::size_t i = 0; i < msh.bones.size(); ++i) map[normalize_bone_name(msh.bones[i].name)] = i;
    return map;
}

} // namespace

Mat4 mat_identity() noexcept {
    return Mat4{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
}

Mat4 mat_mul(const Mat4& a, const Mat4& b) noexcept {
    Mat4 c{};
    for (int r = 0; r < 4; ++r) {
        for (int col = 0; col < 4; ++col) {
            c[r * 4 + col] = a[r * 4] * b[col] + a[r * 4 + 1] * b[4 + col] +
                             a[r * 4 + 2] * b[8 + col] + a[r * 4 + 3] * b[12 + col];
        }
    }
    return c;
}

Mat4 mat_trs(const Vec3& pos, const Quat& q, const Vec3& scl) noexcept {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float x2 = x + x, y2 = y + y, z2 = z + z;
    const float xx = x * x2, xy = x * y2, xz = x * z2;
    const float yy = y * y2, yz = y * z2, zz = z * z2;
    const float wx = w * x2, wy = w * y2, wz = w * z2;
    const float r00 = 1 - (yy + zz), r01 = xy + wz, r02 = xz - wy;
    const float r10 = xy - wz, r11 = 1 - (xx + zz), r12 = yz + wx;
    const float r20 = xz + wy, r21 = yz - wx, r22 = 1 - (xx + yy);
    Mat4 m{};
    m[0] = r00 * scl[0]; m[1] = r01 * scl[0]; m[2] = r02 * scl[0]; m[3] = 0.0f;
    m[4] = r10 * scl[1]; m[5] = r11 * scl[1]; m[6] = r12 * scl[1]; m[7] = 0.0f;
    m[8] = r20 * scl[2]; m[9] = r21 * scl[2]; m[10] = r22 * scl[2]; m[11] = 0.0f;
    m[12] = pos[0]; m[13] = pos[1]; m[14] = pos[2]; m[15] = 1.0f;
    return m;
}

Vec3 mat_transform_point(const Mat4& m, const Vec3& p) noexcept {
    return Vec3{
        p[0] * m[0] + p[1] * m[4] + p[2] * m[8] + m[12],
        p[0] * m[1] + p[1] * m[5] + p[2] * m[9] + m[13],
        p[0] * m[2] + p[1] * m[6] + p[2] * m[10] + m[14],
    };
}

Vec3 mat_transform_direction(const Mat4& m, const Vec3& v) noexcept {
    return Vec3{
        v[0] * m[0] + v[1] * m[4] + v[2] * m[8],
        v[0] * m[1] + v[1] * m[5] + v[2] * m[9],
        v[0] * m[2] + v[1] * m[6] + v[2] * m[10],
    };
}

float quat_dot(const Quat& a, const Quat& b) noexcept {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
}

Quat quat_normalize(const Quat& q) noexcept {
    const float len = std::sqrt(quat_dot(q, q));
    if (len > 1e-6f) return Quat{q[0] / len, q[1] / len, q[2] / len, q[3] / len};
    return Quat{0.0f, 0.0f, 0.0f, 1.0f};
}

Quat quat_slerp(const Quat& a, const Quat& b_in, float t) noexcept {
    Quat b = b_in;
    float dot = quat_dot(a, b);
    if (dot < 0.0f) {
        dot = -dot;
        b[0] = -b[0];
        b[1] = -b[1];
        b[2] = -b[2];
        b[3] = -b[3];
    }
    float s0 = 0.0f, s1 = 0.0f;
    if (dot > 0.9995f) {
        s0 = 1.0f - t;
        s1 = t; // nlerp fallback for nearly parallel quaternions
    } else {
        const double theta = std::acos(std::min(1.0, static_cast<double>(dot)));
        const double sin_theta = std::sin(theta);
        s0 = static_cast<float>(std::sin((1.0 - static_cast<double>(t)) * theta) / sin_theta);
        s1 = static_cast<float>(std::sin(static_cast<double>(t) * theta) / sin_theta);
    }
    return Quat{
        a[0] * s0 + b[0] * s1,
        a[1] * s0 + b[1] * s1,
        a[2] * s0 + b[2] * s1,
        a[3] * s0 + b[3] * s1,
    };
}

Vec3 quat_rotate(const Quat& q_in, const Vec3& v) noexcept {
    const Quat q = quat_normalize(q_in);
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    // t = 2 * cross(q.xyz, v); v' = v + w*t + cross(q.xyz, t)
    const float tx = 2.0f * (y * v[2] - z * v[1]);
    const float ty = 2.0f * (z * v[0] - x * v[2]);
    const float tz = 2.0f * (x * v[1] - y * v[0]);
    return Vec3{
        v[0] + w * tx + (y * tz - z * ty),
        v[1] + w * ty + (z * tx - x * tz),
        v[2] + w * tz + (x * ty - y * tx),
    };
}

std::string normalize_bone_name(std::string_view name) {
    std::string s;
    s.reserve(name.size());
    for (char c : name)
        if (c != '\0') s.push_back(lower_ascii(c));
    return trim_ascii(s);
}

Vec3 sample_vec3(const Vec3& initial, const std::vector<std::uint32_t>& frames,
                 const std::vector<Vec3>& values, float frame) noexcept {
    if (frames.empty() || values.empty()) return initial;
    const std::size_t n = std::min(frames.size(), values.size());
    std::size_t idx = 0;
    while (idx + 1 < n && frames[idx + 1] <= frame) ++idx;
    if (idx + 1 >= n) return values[idx];
    const std::uint32_t f0 = frames[idx];
    const std::uint32_t f1 = frames[idx + 1];
    float t = f1 == f0 ? 0.0f : (frame - static_cast<float>(f0)) / static_cast<float>(f1 - f0);
    t = std::max(0.0f, std::min(1.0f, t));
    Vec3 out{};
    for (int i = 0; i < 3; ++i) out[i] = values[idx][i] * (1 - t) + values[idx + 1][i] * t;
    return out;
}

Quat sample_quat_slerp(const Quat& initial, const std::vector<std::uint32_t>& frames,
                       const std::vector<Quat>& values, float frame) noexcept {
    if (frames.empty() || values.empty()) return initial;
    const std::size_t n = std::min(frames.size(), values.size());
    std::size_t idx = 0;
    while (idx + 1 < n && frames[idx + 1] <= frame) ++idx;
    if (idx + 1 >= n) return values[idx];
    const std::uint32_t f0 = frames[idx];
    const std::uint32_t f1 = frames[idx + 1];
    float t = f1 == f0 ? 0.0f : (frame - static_cast<float>(f0)) / static_cast<float>(f1 - f0);
    t = std::max(0.0f, std::min(1.0f, t));
    return quat_slerp(values[idx], values[idx + 1], t);
}

std::unordered_map<std::string, Mat4> compute_world_matrices(const Ani& ani, int animIndex, float frame) {
    std::unordered_map<std::string, Mat4> out;
    if (ani.compound || ani.animationData.empty()) return out;
    if (animIndex < 0) return out;
    const int n_anims = static_cast<int>(ani.animations.size());
    if (n_anims > 0 && animIndex >= n_anims) animIndex = 0;

    const auto ani_bones = index_ani_bones(ani);
    std::unordered_map<std::string, Mat4> cache;
    out.reserve(ani_bones.size());
    for (const auto& [name, bone] : ani_bones) {
        (void)name;
        out[name] = compute_world_impl(*bone, animIndex, frame, ani_bones, cache, 0);
    }
    return out;
}

std::vector<Mat4> compute_skin_matrices(const Msh& msh, const Ani* ani, int animIndex, float frame) {
    std::vector<Mat4> skin(msh.bones.size(), mat_identity());
    if (ani == nullptr || ani->compound || ani->animationData.empty() || animIndex < 0) return skin;
    const int n_anims = static_cast<int>(ani->animations.size());
    if (n_anims > 0 && animIndex >= n_anims) animIndex = 0;

    const auto ani_bones = index_ani_bones(*ani);
    std::unordered_map<std::string, Mat4> frame_cache;
    for (std::size_t i = 0; i < msh.bones.size(); ++i) {
        const auto it = ani_bones.find(normalize_bone_name(msh.bones[i].name));
        if (it == ani_bones.end()) continue;
        const Mat4 world = compute_world_impl(*it->second, animIndex, frame, ani_bones, frame_cache, 0);
        skin[i] = mat_mul(msh.bones[i].transformMatrix, world);
    }
    return skin;
}

std::vector<float> deform_mesh(const Msh& msh, const Mesh& mesh, const std::vector<Mat4>& skin) {
    const MeshData& data = mesh.data;
    const std::vector<float>& verts = data.vertexData;
    const std::vector<std::int16_t>& bone_idx = data.boneIndex;
    const std::vector<float>& weights = data.boneWeight;
    const std::size_t num_verts = verts.size() / 3;
    if (bone_idx.size() < num_verts * 4 || weights.size() < num_verts * 4 || skin.empty())
        return verts;

    const auto global_by_name = index_msh_bones(msh);
    const std::vector<std::string>& local_names = data.boneNames;
    std::vector<float> out(verts.size());
    for (std::size_t v = 0; v < num_verts; ++v) {
        const float x = verts[v * 3], y = verts[v * 3 + 1], z = verts[v * 3 + 2];
        float sx = 0.0f, sy = 0.0f, sz = 0.0f, wsum = 0.0f;
        for (std::size_t k = 0; k < 4; ++k) {
            const float w = weights[v * 4 + k];
            if (w == 0.0f) continue;
            const std::size_t local = static_cast<std::uint16_t>(bone_idx[v * 4 + k]);
            if (local >= local_names.size()) continue;
            const auto bi = global_by_name.find(normalize_bone_name(local_names[local]));
            if (bi == global_by_name.end() || bi->second >= skin.size()) continue;
            const Mat4& m = skin[bi->second];
            sx += w * (x * m[0] + y * m[4] + z * m[8] + m[12]);
            sy += w * (x * m[1] + y * m[5] + z * m[9] + m[13]);
            sz += w * (x * m[2] + y * m[6] + z * m[10] + m[14]);
            wsum += w;
        }
        if (wsum > SKIN_WEIGHT_EPSILON) {
            out[v * 3] = sx / wsum;
            out[v * 3 + 1] = sy / wsum;
            out[v * 3 + 2] = sz / wsum;
        } else {
            out[v * 3] = x;
            out[v * 3 + 1] = y;
            out[v * 3 + 2] = z;
        }
    }
    return out;
}

std::vector<float> deform_normals(const Msh& msh, const Mesh& mesh, const std::vector<Mat4>& skin) {
    const MeshData& data = mesh.data;
    const std::vector<float>& normals = data.normalData;
    const std::vector<std::int16_t>& bone_idx = data.boneIndex;
    const std::vector<float>& weights = data.boneWeight;
    const std::size_t num_verts = normals.size() / 3;
    if (normals.empty() || skin.empty() || bone_idx.size() < num_verts * 4 ||
        weights.size() < num_verts * 4)
        return normals;

    const auto global_by_name = index_msh_bones(msh);
    const std::vector<std::string>& local_names = data.boneNames;
    std::vector<float> out(normals.size());
    for (std::size_t v = 0; v < num_verts; ++v) {
        const float x = normals[v * 3], y = normals[v * 3 + 1], z = normals[v * 3 + 2];
        float nx = 0.0f, ny = 0.0f, nz = 0.0f, wsum = 0.0f;
        for (std::size_t k = 0; k < 4; ++k) {
            const float w = weights[v * 4 + k];
            if (w == 0.0f) continue;
            const std::size_t local = static_cast<std::uint16_t>(bone_idx[v * 4 + k]);
            if (local >= local_names.size()) continue;
            const auto bi = global_by_name.find(normalize_bone_name(local_names[local]));
            if (bi == global_by_name.end() || bi->second >= skin.size()) continue;
            const Mat4& m = skin[bi->second];
            nx += w * (x * m[0] + y * m[4] + z * m[8]);
            ny += w * (x * m[1] + y * m[5] + z * m[9]);
            nz += w * (x * m[2] + y * m[6] + z * m[10]);
            wsum += w;
        }
        if (wsum > SKIN_WEIGHT_EPSILON) {
            nx /= wsum;
            ny /= wsum;
            nz /= wsum;
        } else {
            nx = x;
            ny = y;
            nz = z;
        }
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len > 1e-6f) {
            out[v * 3] = nx / len;
            out[v * 3 + 1] = ny / len;
            out[v * 3 + 2] = nz / len;
        } else {
            out[v * 3] = x;
            out[v * 3 + 1] = y;
            out[v * 3 + 2] = z;
        }
    }
    return out;
}

std::vector<DeformedMesh> deform_all(const Msh& msh, const std::vector<Mat4>& skin) {
    std::vector<DeformedMesh> out;
    out.reserve(msh.meshes.size());
    for (const Mesh& mesh : msh.meshes) {
        DeformedMesh dm;
        dm.positions = deform_mesh(msh, mesh, skin);
        dm.normals = deform_normals(msh, mesh, skin);
        dm.uvs = mesh.data.uvData;
        out.push_back(std::move(dm));
    }
    return out;
}

} // namespace dnt::viewers
