#ifndef DNT_VIEWERS_ANI_HPP
#define DNT_VIEWERS_ANI_HPP

// Dragon Nest ANI (skeletal animation / playlist) parser.
//
// C++20 port of * (Ani, AniHeader,
// AniAnimation, AniBoneData, AniBoneDataAniData).
//
// Compound playlist: any file (>= 24 bytes) whose first 24 bytes are not
// "Eternity Engine Ani File" is a UTF-8 playlist of child .ani names, one per line
// (\r?\n separated).
//
// Normal file (little-endian):
//   magic            256 bytes (space/NUL padded)
//   AniHeader        768 bytes: int32 version, int32 numBones, int32 numAnimations, pad
//   animation names  numAnimations * 256 bytes
//   frame counts     numAnimations * int32
//   AniBoneData * numBones:
//     boneName       256 bytes
//     parentBone     768 bytes
//     AniBoneDataAniData * numAnimations:
//       initialPos   3 floats, initialRot 4 floats (xyzw), initialScale 3 floats
//                    (40 bytes total; reads them via asFloatBuffer(), then fskip(10))
//       v11: nT int32, { uint16 frame, 3 floats } * nT
//            nR int32, { uint16 frame, 4 int16 quaternion / 32767.0f } * nR
//            nS int32, { uint16 frame, 3 floats } * nS
//       v10: nT int32, { int32 frame, 3 floats } * nT
//            nR int32, { int32 frame, 4 floats } * nR
//            nS int32, { int32 frame, 3 floats } * nS
//   versions other than 10 and 11 are rejected.

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

inline constexpr std::string_view ANI_MAGIC_PREFIX = "Eternity Engine Ani File";
inline constexpr std::size_t ANI_MAGIC_SIZE = 256;
inline constexpr std::size_t ANI_HEADER_BLOCK_SIZE = 768;
inline constexpr std::size_t ANI_BONE_NAME_SIZE = 256;
inline constexpr std::size_t ANI_PARENT_NAME_SIZE = 768;

struct AniHeader {
    std::int32_t version = 0;
    std::int32_t numBones = 0;
    std::int32_t numAnimations = 0;
};

struct AniAnimation {
    std::string name;
    std::int32_t numFrames = 0;
};

// Per-bone per-animation initial pose + keyframes. Rotations are quaternions (x,y,z,w).
struct AniBoneDataAniData {
    std::array<float, 3> initialPosition{};
    std::array<float, 4> initialRotation{};
    std::array<float, 3> initialScaling{1.0f, 1.0f, 1.0f};
    std::vector<std::uint32_t> translationFrames;
    std::vector<std::array<float, 3>> translationTransformations;
    std::vector<std::uint32_t> rotationFrames;
    std::vector<std::array<float, 4>> rotationTransformations;
    std::vector<std::uint32_t> scalingFrames;
    std::vector<std::array<float, 3>> scalingTransformations;
};

struct AniBoneData {
    std::string boneName;
    std::string parentBone;
    std::vector<AniBoneDataAniData> aniData; // one per animation
};

struct Ani {
    bool compound = false;
    std::vector<std::string> childAnis; // only for compound playlists
    std::string magicString;            // only for normal files
    AniHeader header;
    std::vector<AniAnimation> animations;
    std::vector<AniBoneData> animationData; // getAnimationData()
    std::size_t consumed = 0;
};

// Parses a complete ANI file / compound playlist. On failure returns false, clears `out`,
// fills `error` when non-null. Never throws.
bool parse_ani(std::span<const std::uint8_t> bytes, Ani& out, std::string* error = nullptr);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_ANI_HPP
