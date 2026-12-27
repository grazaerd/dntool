#ifndef DNT_VIEWERS_SKN_HPP
#define DNT_VIEWERS_SKN_HPP

// Dragon Nest SKN (skin/material) parser.
//
// C++20 SKN parser structures (Skn, SknEntry, Parameter/FloatParameter/
// Vec4FParameter/StringParameter).
//
// Binary layout (little-endian):
//   header       256 bytes NUL-terminated ("Eternity Engine Skin File 0.1")
//   mshFileName  256 bytes NUL-terminated
//   unknownA     int32 (version, currently 10)
//   numEntries   int32
//   unknownB     504 bytes
//   SknEntry * numEntries:
//     entryName  256 bytes NUL-terminated
//     fxFileName 256 bytes NUL-terminated
//     unknownA   float (alpha; <= 1e-5 -> submesh skipped by the client)
//     unknownB   508 bytes (byte 0 = alpha-blend enable flag)
//     numParams  int32
//     params:
//       name     LP string (int32 length incl. trailing NUL, bytes)
//       type     int32 (1 = FLOAT, 2 = VEC4F, 3 = STRING)
//       value    float | 4 floats | LP string

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

inline constexpr std::size_t SKN_HEADER_SIZE = 1024; // 256 + 256 + 4 + 4 + 504
inline constexpr std::size_t SKN_ENTRY_FIXED_SIZE = 256 + 256 + 4 + 508 + 4; // 1028
inline constexpr std::size_t SKN_ENTRY_UNKNOWN_B_SIZE = 508;
inline constexpr std::size_t SKN_HEADER_UNKNOWN_B_SIZE = 504;

enum class SknParamType : std::int32_t {
    Float = 1,
    Vec4 = 2,
    String = 3,
};

struct SknParameter {
    std::string name;
    SknParamType type = SknParamType::Float;
    float floatVal = 0.0f;
    std::array<float, 4> vec4{};
    std::string stringVal;
};

struct SknEntry {
    std::string entryName;
    std::string fxFileName;
    float unknownA = 0.0f;
    std::array<std::uint8_t, SKN_ENTRY_UNKNOWN_B_SIZE> unknownB{};
    std::int32_t numParams = 0;
    // Reference keeps a map keyed by parameter name (duplicate keys overwrite); we keep a vector
    // in file order with the same overwrite semantics on duplicate names.
    std::vector<SknParameter> parameters;

    const SknParameter* findParam(std::string_view name) const;
};

struct Skn {
    std::string header;
    std::string mshFileName;
    std::int32_t unknownA = 0; // version
    std::int32_t numEntries = 0;
    std::array<std::uint8_t, SKN_HEADER_UNKNOWN_B_SIZE> unknownB{};
    std::vector<SknEntry> entries;
    std::size_t consumed = 0;
};

// Parses a complete SKN file. On failure returns false, clears `out`, fills `error`. Never throws.
bool parse_skn(std::span<const std::uint8_t> bytes, Skn& out, std::string* error = nullptr);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_SKN_HPP
