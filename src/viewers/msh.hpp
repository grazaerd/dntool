#ifndef DNT_VIEWERS_MSH_HPP
#define DNT_VIEWERS_MSH_HPP

// Dragon Nest MSH (mesh) parser.
//
// C++20 MSH parser structures (Msh, MshHeader, Bone, Mesh, MeshData, RenderMode)
// and MeshTableLayout.
//
// Binary layout (little-endian):
//   MshHeader   1024 bytes: name[256] (NUL-terminated), version, numMesh, unknownA,
//                           unknownB, float bbox[6], numBones, unknownC, numOther, pad
//   Bone * numBones:        name[256] (NUL-terminated), float transformMatrix[16] (row-major)
//   Mesh * numMesh:
//     Mesh header 1024:     sceneName[256], meshName[256], numVertex, numIndex,
//                           unknownA, renderMode, pad
//     MeshData:             int16 faceIndex[numIndex]
//                           float vertexData[numVertex*3]
//                           float normalData[numVertex*3]
//                           float uvData[numVertex*2]
//                           mode 65536/65537: int32 unknownA[numVertex]
//                           else if bones && 256 <= renderMode < 65536:
//                               int16  boneIndex[numVertex*4]
//                               float  boneWeight[numVertex*4]
//                               int32  boneCount, char boneNames[boneCount][256]
//
// All parsing is bounds-checked; malformed input returns false and fills *error.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

inline constexpr std::size_t MSH_HEADER_SIZE = 1024;
inline constexpr std::size_t MSH_BONE_NAME_SIZE = 256;
inline constexpr std::size_t MSH_MESH_NAME_SIZE = 256;
inline constexpr std::size_t MSH_MESH_HEADER_SIZE = 1024;
inline constexpr std::size_t MSH_BONE_STRIDE = 256 + 16 * 4; // 320

enum class RenderMode : std::int32_t {
    Triangles = 0,
    TriangleStrip = 1,
    TrianglesAnim = 256,
    TriangleStripAnim = 257,
    TrianglesUnk = 65536,
    TriangleStripUnk = 65537,
    Unknown = -1,
};

// RenderMode.fromId (matches only the exact ids above, else Unknown).
RenderMode render_mode_from_id(std::int32_t id) noexcept;
std::string_view to_string(RenderMode mode) noexcept;

// True for TRIANGLE_STRIP, TRIANGLE_STRIP_ANIM, TRIANGLE_STRIP_UNK.
bool is_triangle_strip(RenderMode mode) noexcept;

// RenderMode.getFaceCountConverter(): i/3 for triangle lists, i-2 for strips.
int face_count(std::size_t numIndices, RenderMode mode) noexcept;

struct Bone {
    std::string name;
    // Raw 16-float MSH bone matrix, row-major, row-vector D3D convention
    // (inverse bind: model space -> bone space). Used directly as skin = mshBone * world.
    std::array<float, 16> transformMatrix{};
};

struct MeshData {
    std::vector<std::int16_t> faceIndex; // numIndex raw 16-bit indices (0xFFFF = strip break)
    std::vector<float> vertexData;       // numVertex * 3 (xyz)
    std::vector<float> normalData;       // numVertex * 3 (xyz)
    std::vector<float> uvData;           // numVertex * 2 (u,v; DirectX convention, v=0 top)
    // Only populated for TRIANGLES_UNK (65536) / TRIANGLE_STRIP_UNK (65537): numVertex ints.
    std::vector<std::int32_t> unknownA;
    // Only populated for anim render modes when the MSH has bones; otherwise empty.
    std::vector<std::int16_t> boneIndex; // numVertex * 4: mesh-local index into boneNames
    std::vector<float> boneWeight;       // numVertex * 4
    std::int32_t boneCount = -1;         // -1 when no bone block was read
    std::vector<std::string> boneNames;  // mesh-local bone names
    bool hasBones = false;               // MeshData.hasBones
};

struct Mesh {
    std::string sceneName;
    std::string meshName;
    std::int32_t numVertex = 0;
    std::int32_t numIndex = 0;
    std::int32_t unknownA = 0; // Mesh header field (not the per-vertex unknownA array)
    std::int32_t renderModeRaw = 0;
    RenderMode renderMode = RenderMode::Unknown;
    MeshData data;
};

struct MshHeader {
    std::string name;
    std::int32_t version = 0;
    std::int32_t numMesh = 0;
    std::int32_t unknownA = 0;
    std::int32_t unknownB = 0;
    std::array<float, 6> boundingBox{};
    std::int32_t numBones = 0;
    std::int32_t unknownC = 0;
    std::int32_t numOther = 0;
};

struct Msh {
    MshHeader header;
    std::vector<Bone> bones;
    std::vector<Mesh> meshes;
    std::size_t consumed = 0; // bytes consumed by parse_msh (== input size on well-formed files)
};

// Parses a complete MSH file. On failure returns false, clears `out`, and fills `error`
// (when non-null) with a description. Never throws.
bool parse_msh(std::span<const std::uint8_t> bytes, Msh& out, std::string* error = nullptr);

// MshRenderer.buildFaces equivalent: expands faceIndex into a flat triangle list (a,b,c triples).
//  - Triangle lists: sequential triples, degenerate/out-of-range triples skipped.
//  - Strips: 0xFFFF acts as a degenerate break (does not restart global parity); winding follows
//    the global index parity (i & 1), matching CEtMeshStream::Assign.
std::vector<std::uint32_t> build_faces(const Mesh& mesh);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_MSH_HPP
