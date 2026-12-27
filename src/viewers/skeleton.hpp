#ifndef DNT_VIEWERS_SKELETON_HPP
#define DNT_VIEWERS_SKELETON_HPP

// Skeletal skinning & animation math.
//
// C++20 port of the reference SkeletalAnimator,
// which mirrors the retail client:
//   local[b] = S * R * T   (D3DXMatrixTransformation, row-vector DirectX convention)
//   world[b] = local[b] * world[parent]           (p' = p * M, translation at 12..14)
//   skin[b]  = mshBoneMatrix[b] * world[b]        (MSH matrix used directly, inverse bind)
//   skinned  = sum_k weight_k * (p * skin[globalBone_k])
//
// Mesh-local bone indices (MeshData.boneIndex) index MeshData.boneNames, which are mapped
// by normalized name to the global Msh::bones index.
//
// Preview root-motion rule (matches the reference): a bone with no parent in the ANI (empty parent,
// self-parent, or parent not found) keeps the initial X/Z position; Y (vertical) motion is
// preserved from the sampled translation.
//
// ANI v11 rotation keys are signed shorts / 32767.0f; sampling uses shortest-path slerp with
// an nlerp fallback for dot > 0.9995, then the result is normalized before building TRS.

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "viewers/ani.hpp"
#include "viewers/msh.hpp"

namespace dnt::viewers {

using Mat4 = std::array<float, 16>; // row-major, row-vector D3D convention
using Vec3 = std::array<float, 3>;
using Quat = std::array<float, 4>; // (x, y, z, w)

inline constexpr float SKIN_WEIGHT_EPSILON = 1e-5f; // weight-sum threshold used by deformMesh/deformNormals

// Row-major identity matrix.
Mat4 mat_identity() noexcept;

// Row-vector matrix multiply: (p * a) * b == p * (a * b).
Mat4 mat_mul(const Mat4& a, const Mat4& b) noexcept;

// D3DXMatrixTransformation equivalent (S * R * T) matching XMMatrixRotationQuaternion.
Mat4 mat_trs(const Vec3& pos, const Quat& rot, const Vec3& scale) noexcept;

// Transform a point/direction by a row-vector matrix (p' = p * M, w = 1 / 0).
Vec3 mat_transform_point(const Mat4& m, const Vec3& p) noexcept;
Vec3 mat_transform_direction(const Mat4& m, const Vec3& v) noexcept;

float quat_dot(const Quat& a, const Quat& b) noexcept;
Quat quat_normalize(const Quat& q) noexcept;

// D3DXQuaternionSlerp equivalent: shortest path (flip q1 if dot < 0), linear (n)lerp fallback
// when dot > 0.9995. Does not normalize the result (callers normalize before TRS).
Quat quat_slerp(const Quat& a, const Quat& b, float t) noexcept;

// Rotate a vector by a unit quaternion (row-vector convention, q * v * q^-1).
Vec3 quat_rotate(const Quat& q, const Vec3& v) noexcept;

// SkeletalAnimator.norm: strip NUL bytes, trim chars <= 0x20, ASCII lowercase.
std::string normalize_bone_name(std::string_view name);

// --- Keyframe sampling ---------------------------------------------------------------------

// Piecewise-linear sampling with fractional frame. Before the first key t clamps to the first
// value; after the last key the last value is returned; empty key list returns `initial`.
Vec3 sample_vec3(const Vec3& initial, const std::vector<std::uint32_t>& frames,
                 const std::vector<Vec3>& values, float frame) noexcept;

// Same key search, using quat_slerp between the two surrounding keys.
Quat sample_quat_slerp(const Quat& initial, const std::vector<std::uint32_t>& frames,
                       const std::vector<Quat>& values, float frame) noexcept;

// --- SkeletalAnimator equivalents ----------------------------------------------------------

// World matrix per normalized ANI bone name for the given animation index at fractional frame.
// Empty for compound playlists / missing data.
std::unordered_map<std::string, Mat4> compute_world_matrices(const Ani& ani, int animIndex, float frame);

// Per-MSH-bone skin matrix: skin[i] = MSH.bones[i].transformMatrix * world[i].
// `ani` may be null (or compound / no data / animIndex < 0): returns identity matrices.
// Out-of-range animIndex (>= animations.size()) clamps to 0, as in the reference.
std::vector<Mat4> compute_skin_matrices(const Msh& msh, const Ani* ani, int animIndex, float frame);
inline std::vector<Mat4> compute_skin_matrices(const Msh& msh, const Ani& ani, int animIndex, float frame) {
    return compute_skin_matrices(msh, &ani, animIndex, frame);
}

// Deforms one mesh's vertex positions (xyz per vertex) with per-vertex 4-bone weights.
// Returns a copy of the rest positions when the mesh has no skin data.
std::vector<float> deform_mesh(const Msh& msh, const Mesh& mesh, const std::vector<Mat4>& skin);

// Deforms one mesh's vertex normals (xyz per vertex, rotation part only, renormalized).
std::vector<float> deform_normals(const Msh& msh, const Mesh& mesh, const std::vector<Mat4>& skin);

// Result of deforming a whole MSH, ready for GPU upload (triangle indices via build_faces()).
struct DeformedMesh {
    std::vector<float> positions; // vertexCount * 3, xyz
    std::vector<float> normals;   // vertexCount * 3, xyz (unit length where possible)
    std::vector<float> uvs;       // vertexCount * 2, uv (rest data, copied for convenience)
};

// Deforms every mesh (indexed like Msh::meshes) using the given skin matrices.
std::vector<DeformedMesh> deform_all(const Msh& msh, const std::vector<Mat4>& skin);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_SKELETON_HPP
