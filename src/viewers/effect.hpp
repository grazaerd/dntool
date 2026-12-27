#ifndef DNT_VIEWERS_EFFECT_HPP
#define DNT_VIEWERS_EFFECT_HPP

// Dragon Nest effect/particle binary parsers (.ptc / .eff) and track evaluation helpers.
//
// C++20 structures for .ptc / .eff parsing: PtcFile, PtcEmitter, EffFile,
// EffElement and EffectTrack.
//
// Layout (little-endian, no struct alignment padding):
//   .ptc  = 1024-byte header (banner[256], version, emitterCount, bbox[6], pad)
//           + emitterCount * (1024-byte emitter block + Color/Alpha/Scale tracks)
//   .eff  = 1024-byte header (banner[256], version, pad) [+ 528 legacy bytes if version < 12]
//           + resource refs (type + 64-byte name, or for version < 12 type + 32-byte name + 44 skip)
//           [+ 32 legacy bytes if version < 12] + totalFrame + elementCount + elements
//   track = int32 count; each key = uint32 valueType, float key, payload
//           (valueType 0/3/4 = vec3, everything else = 1 float in the parser).
//
// Every parse function is allocation-safe and bounds-checked on malformed input: sizes and
// counts are validated against the remaining input before any allocation, all reads are
// range-checked, and errors are returned through the result struct (no exceptions escape).
// Trailing bytes after the declared structures are allowed (matching the reference) and reported via
// `bytes_consumed` / `file_size` (`exact_size()`).

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

inline constexpr std::string_view PTC_BANNER = "Eternity Engine Particle File";
inline constexpr std::string_view EFF_BANNER = "Eternity Engine Effect File";

// Track value-type ids (EffectTrack.COLOR..ROTATION, also the key's `value_type` field).
enum class TrackType : std::uint32_t {
    Color = 0,    // vec3
    Alpha = 1,    // scalar
    Scale = 2,    // scalar
    Position = 3, // vec3
    Rotation = 4, // vec3, degrees (yaw, pitch, roll)
};

// One keyframe of an EffectTrack.
struct TrackKey {
    std::uint32_t value_type = 0; // raw wire value; 0/3/4 carry vec3, others carry one float
    float time = 0.0f;            // key time
    std::array<float, 3> value{0.0f, 0.0f, 0.0f};
    std::uint8_t components = 1; // 3 when value_type is 0/3/4, else 1
};

// Result of sampling an EffectTrack. `value[c]` is valid for c < `components`.
struct TrackValue {
    std::array<float, 3> value{0.0f, 0.0f, 0.0f};
    std::uint8_t components = 1;
};

// Keyframe container shared by .ptc emitters and .eff elements.
class EffectTrack {
public:
    TrackType expected_type = TrackType::Color; // slot the track was read for
    std::vector<TrackKey> keys;

    [[nodiscard]] bool empty() const noexcept { return keys.empty(); }
    [[nodiscard]] std::size_t size() const noexcept { return keys.size(); }

    // EffectTrack.sample: linear interpolation, clamped to first/last key.
    // Returns nullopt for an empty track.
    [[nodiscard]] std::optional<TrackValue> sample(float t) const noexcept;

    // Hold-previous-key sampling (auxiliary helper; not used by the parser).
    // Before the first key -> first key; after the last key -> last key.
    [[nodiscard]] std::optional<TrackValue> sample_step(float t) const noexcept;

    // EffectTrack.sampleCatmull: Catmull-Rom spline with duplicated endpoints
    // (used for EFF position tracks when the element's posInterp == 1).
    [[nodiscard]] std::optional<TrackValue> sample_catmull(float t) const noexcept;

    // EffectTrack.sampleScalar / EffectSystem.sample1: `def` when empty.
    [[nodiscard]] float sample_scalar(float t, float def = 0.0f) const noexcept;

    // EffectSystem.sample3: returns the 3-component value, or `def` when the track is
    // empty or the sampled key is scalar (components < 3).
    [[nodiscard]] std::array<float, 3> sample_vec3(float t, std::array<float, 3> def = {0.0f, 0.0f, 0.0f}) const noexcept;
    // Same as sample_vec3 but using Catmull-Rom interpolation.
    [[nodiscard]] std::array<float, 3> sample_vec3_catmull(float t, std::array<float, 3> def = {0.0f, 0.0f, 0.0f}) const noexcept;
};

// ---------------------------------------------------------------------------------------
// .ptc (Eternity Engine Particle File)
// ---------------------------------------------------------------------------------------
struct PtcEmitter {
    std::int32_t generate_count = 0;
    std::int32_t life_duration = 0;
    std::int32_t beginning_time = 0;
    float speed_min = 0.0f;
    float speed_max = 0.0f;
    std::array<float, 4> initiate_launch{0.0f, 0.0f, 0.0f, 0.0f}; // xyz launch vector, w = shooting angle (radians)
    float fall_speed = 0.0f;
    std::array<float, 3> fall_vector{0.0f, 0.0f, 0.0f};
    float rotate_start = 0.0f;
    float rotate_end = 0.0f;
    float oppose_time = 0.0f;
    float oppose_scale = 0.0f;
    float texture_repeat = 0.0f;
    std::uint32_t random_seed = 0;
    bool use_random_spin = false;
    std::int32_t blend_op = 0;
    std::int32_t src_blend = 0;
    std::int32_t dest_blend = 0;
    bool disregard_trace_pos = false;
    bool use_bump_effect_texture = false;
    std::string texture_name; // trimmed NUL-terminated string from the 260-byte field
    bool use_y_billboard = false;

    // version >= 11 (zero / false for older versions)
    bool use_time_random_seed = false;
    std::array<float, 3> start_inner_radius{0.0f, 0.0f, 0.0f};
    std::array<float, 3> start_outer_radius{0.0f, 0.0f, 0.0f};
    std::int32_t size_adjust_rate = 0;
    std::int32_t use_rotate_by_dir = 0;

    // version >= 12; for older versions both equal generate_count (fallback)
    std::int32_t option_count_mid = 0;
    std::int32_t option_count_low = 0;

    EffectTrack color_track; // expected_type Color
    EffectTrack alpha_track; // expected_type Alpha
    EffectTrack scale_track; // expected_type Scale

    // PtcEmitter.hasCompleteTracks: the runtime falls back to white / alpha 1 / scale 1
    // when any of the three tracks is empty.
    [[nodiscard]] bool has_complete_tracks() const noexcept {
        return !color_track.empty() && !alpha_track.empty() && !scale_track.empty();
    }
};

struct PtcFile {
    std::string magic;
    std::int32_t version = 0;
    std::int32_t emitter_count = 0; // raw header value (clamped to >= 0 for the array)
    std::array<float, 6> bounding_box{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    std::vector<PtcEmitter> emitters;

    std::size_t file_size = 0;
    std::size_t bytes_consumed = 0;
    [[nodiscard]] bool exact_size() const noexcept { return bytes_consumed == file_size; }
};

struct PtcParseResult {
    std::optional<PtcFile> file;
    std::string error; // empty on success
    [[nodiscard]] bool ok() const noexcept { return file.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return file.has_value(); }
};

// True when the 256-byte banner field (up to its first NUL) contains `banner`.
[[nodiscard]] bool banner_contains(std::span<const std::uint8_t> bytes, std::string_view banner) noexcept;

// Parses a .ptc file. Requires the PTC banner, a complete 1024-byte header and all declared
// emitters/tracks within `bytes`; trailing bytes are allowed and reported.
PtcParseResult parse_ptc(std::span<const std::uint8_t> bytes);

// ---------------------------------------------------------------------------------------
// .eff (Eternity Engine Effect File)
// ---------------------------------------------------------------------------------------
inline constexpr std::int32_t EFF_TYPE_MESH = 0;
inline constexpr std::int32_t EFF_TYPE_PARTICLE = 1;
inline constexpr std::int32_t EFF_TYPE_POINT_LIGHT = 2;

struct EffResource {
    std::int32_t type = 0; // 0 = .skn (skin), 1 = .ptc (particle); other values kept verbatim
    std::string file_name; // trimmed NUL-terminated name
};

// Legacy mesh slots (version < 11 only): 4 * { int32 index; if index != -1: int32 table_type, SCALE track }.
struct EffLegacyMeshSlot {
    std::int32_t index = -1;      // -1 = absent slot
    std::int32_t table_type = 0;  // read only when present
    EffectTrack track;            // expected_type Scale; valid only when present
    [[nodiscard]] bool present() const noexcept { return index != -1; }
};

struct EffElement {
    std::int32_t type = EFF_TYPE_MESH; // 0 mesh, 1 particle, 2 point light
    std::string comment_name;          // legacy display name block (skipped by the client, kept by the reference)
    std::string file_name;             // resource name (.skn / .ptc)
    std::int32_t start_frame = 0;      // inclusive
    std::int32_t end_frame = 0;        // exclusive
    std::int32_t y_order = 0;
    std::int32_t pos_interp = 0;       // 0 = linear, 1 = Catmull-Rom position spline

    EffectTrack color_track;    // Color
    EffectTrack alpha_track;    // Alpha
    EffectTrack scale_track;    // Scale
    EffectTrack position_track; // Position
    EffectTrack rotation_track; // Rotation (degrees)

    // TYPE_PARTICLE
    std::int32_t iterate = 0;
    std::int32_t loop = 0;
    std::int32_t stop = 0;

    // TYPE_MESH
    float loop_count_ratio = 0.0f; // version < 11 only
    std::int32_t view_axis = 0;
    std::int32_t fixed_axis = 0;
    std::int32_t blend_op = 0;   // raw 1-based D3D enum
    std::int32_t src_blend = 0;  // raw 1-based D3D enum
    std::int32_t dest_blend = 0; // raw 1-based D3D enum
    std::int32_t cull_mode = 0;   // version >= 13
    std::int32_t tiling_mode = 0; // version >= 14
    std::int32_t z_write_mode = 0; // version != 11
    std::array<EffectTrack, 3> scale_axis_tracks; // version != 11 (expected_type Scale)
    bool has_scale_axis_tracks = false;
    std::vector<EffLegacyMeshSlot> legacy_slots; // version < 11

    // TYPE_POINT_LIGHT
    std::int32_t default_range = 0; // version < 12 only (0 for version >= 12)

    [[nodiscard]] bool is_mesh() const noexcept { return type == EFF_TYPE_MESH; }
    [[nodiscard]] bool is_particle() const noexcept { return type == EFF_TYPE_PARTICLE; }
    [[nodiscard]] bool is_point_light() const noexcept { return type == EFF_TYPE_POINT_LIGHT; }
    // Runtime activity window [start_frame, end_frame).
    [[nodiscard]] bool active_at(std::int64_t frame) const noexcept {
        return frame >= start_frame && frame < end_frame;
    }
};

struct EffFile {
    std::string magic;
    std::int32_t version = 0;
    std::vector<EffResource> resources;
    std::int32_t total_frame = 0;
    std::vector<EffElement> elements;

    std::size_t file_size = 0;
    std::size_t bytes_consumed = 0;
    [[nodiscard]] bool exact_size() const noexcept { return bytes_consumed == file_size; }
};

struct EffParseResult {
    std::optional<EffFile> file;
    std::string error; // empty on success
    [[nodiscard]] bool ok() const noexcept { return file.has_value(); }
    [[nodiscard]] explicit operator bool() const noexcept { return file.has_value(); }
};

// Parses a .eff file (versions 10, 11, 12, 13, 14 and unknown versions following the same
// >= gates as the reference). Requires the EFF banner, a complete header (1552 bytes for version < 12),
// known element types (0/1/2) and all declared resources/elements/tracks within `bytes`;
// trailing bytes are allowed and reported.
EffParseResult parse_eff(std::span<const std::uint8_t> bytes);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_EFFECT_HPP
