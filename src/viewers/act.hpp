#ifndef DNT_VIEWERS_ACT_HPP
#define DNT_VIEWERS_ACT_HPP

// Dragon Nest ACT (Eternity Action File) parser.
//
// C++20 ACT structures ({Act, ActAction, ActSignal, ActSignalInfo}) and the
// ACT text summary builder (format verified against the client binary captures).
//
// Binary ACT (versions 1..6), little-endian:
//   Header: char[32] magic "Eternity Action File" (NUL padded), int32 version, int32 actionCount
//   Action: LP name, LP linkAniName, uint32 length, LP nextActionName, uint32 blendFrame,
//           uint32 nextActionFrame,
//           [v>=2] int32 act2, [v>=3] int32 act3, [v>=4] uint8 act4, [v>=5] int32 act5,
//           [v>=6] uint8 act6,
//           int32 signalCount, Signal[signalCount]
//   Signal: int32 signalIndex, int32 startFrame, int32 endFrame, int32 order,
//           uint8 data[256],
//           vec2 table (int32 count; count*int32 slots; count*2 floats),
//           vec3 table (int32 count; count*int32 slots; count*3 floats),
//           vec4 table (int32 count; count*int32 slots; count*4 floats),
//           string table (int32 count; count*int32 slots; count*LP strings),
//           [if action.act6 != 0] uint8 extraByte
//   LP string: int32 length (includes trailing NUL), raw bytes; trailing NULs are stripped.
//
// Table indirection: each table slot `s` is a data slot id; data[s] (the int32 value in the
// 256-byte data block) is the index into that table's value array. `ActSignal::resolve_slot`
// returns that value index and the `*_at_slot` helpers resolve table values the same way the
// client / ActViewer do.
//
// Text ACT (compound playlist): anything that does not start with the binary magic is a text
// file of child .act file names, one per line (LF or CRLF; leading UTF-8 BOM accepted; blank /
// whitespace-only lines are ignored by `compound_children()`). A zero-byte file is an empty
// compound playlist.
//
// Unlike the reference parser (which clamps negative counts to 0 and clamps over-long LP strings to
// the bytes remaining), this parser is strict: negative counts, over-long lengths, truncated
// fields/strings, unsupported versions (outside 1..6) and trailing bytes after the last action
// are reported as errors. Valid files parse identically to the implementation, and every
// byte of the input is consumed.

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace dnt::viewers {

inline constexpr std::string_view ACT_MAGIC = "Eternity Action File";
inline constexpr std::size_t ACT_MAGIC_FIELD_BYTES = 32;
inline constexpr std::size_t ACT_HEADER_BYTES = 40; // 32 magic + version + actionCount
inline constexpr std::size_t ACT_DATA_BYTES = 256;  // signal data block (64 int32 slots)
inline constexpr int ACT_MIN_VERSION = 1;
inline constexpr int ACT_MAX_VERSION = 6;

// Signal index -> display name ("SI_MUSIC", "SI_PARTICLE", ... or "SIG_<index>").
// Matches ActSignalInfo.name().
std::string act_signal_name(int signal_index);

// Number of meaningful int32 values in the 256-byte signal data block.
// Matches ActSignalInfo.intCount() (sub_140B48B40); default 64.
int act_signal_int_count(int signal_index) noexcept;

// Trims ASCII whitespace (bytes <= 0x20), like String.trim() for ASCII text.
std::string_view act_trim(std::string_view text) noexcept;

// ---------------------------------------------------------------------------------------
// ActSignal
// ---------------------------------------------------------------------------------------
struct ActSignal {
    std::int32_t signal_index = 0;
    std::int32_t start_frame = 0;
    std::int32_t end_frame = 0;
    std::int32_t order = 0;
    std::array<std::uint8_t, ACT_DATA_BYTES> raw_data{};
    // act_signal_int_count(signal_index) little-endian int32 values from raw_data; for signal 4
    // (72 ints) the last 8 entries are 0 (the client reads 32 bytes past the 256-byte block).
    std::vector<std::int32_t> data;
    std::vector<std::int32_t> vec2_index;
    std::vector<float> vec2_values;
    std::vector<std::int32_t> vec3_index;
    std::vector<float> vec3_values;
    std::vector<std::int32_t> vec4_index;
    std::vector<float> vec4_values;
    std::vector<std::int32_t> string_index;
    std::vector<std::string> strings;
    // v6: byte following the tables when action.act6 != 0; -1 when absent (reference convention).
    std::int32_t extra_byte = -1;

    std::string signal_name() const { return act_signal_name(signal_index); }

    // Table indirection: data[slot] (index into the table's value array), or -1 out of range.
    int resolve_slot(int slot) const noexcept;
    // Table lookups by raw ACT data slot id (return nullptr / nullopt when the slot is not in
    // that table, when data[slot] is out of range, or when no such value exists).
    const std::string* string_at_slot(int raw_slot) const noexcept;
    std::optional<std::array<float, 2>> vec2_at_slot(int raw_slot) const noexcept;
    std::optional<std::array<float, 3>> vec3_at_slot(int raw_slot) const noexcept;
    std::optional<std::array<float, 4>> vec4_at_slot(int raw_slot) const noexcept;
    // Raw data slot as int (out of range -> 0) / as IEEE-754 float bits.
    std::int32_t data_int(int slot) const noexcept;
    float data_float(int slot) const noexcept;
};

// ---------------------------------------------------------------------------------------
// ActAction
// ---------------------------------------------------------------------------------------
struct ActAction {
    std::string name;
    std::string link_ani_name;
    std::uint32_t length = 0;
    std::string next_action_name;
    std::uint32_t blend_frame = 0;
    std::uint32_t next_action_frame = 0;
    std::int32_t act2 = 0;
    std::int32_t act3 = 0;
    std::int32_t act4 = 0;
    std::int32_t act5 = 0;
    std::int32_t act6 = 0;
    std::vector<ActSignal> signals;
};

// ---------------------------------------------------------------------------------------
// Act
// ---------------------------------------------------------------------------------------
struct Act {
    bool compound = false;
    // Compound only: raw lines of the playlist (CR stripped, trailing empty lines dropped,
    // leading UTF-8 BOM removed). Use compound_children() for trimmed non-empty child names.
    std::vector<std::string> child_acts;
    // Binary only: first 32 header bytes up to the first NUL (magicString).
    std::string magic;
    std::int32_t version = 0;
    std::vector<ActAction> actions;

    bool is_compound() const noexcept { return compound; }
    // Trimmed, non-empty child .act names in file order.
    std::vector<std::string_view> compound_children() const;
};

struct ActParseResult {
    std::optional<Act> act;
    std::string error; // empty on success
    bool ok() const noexcept { return act.has_value(); }
    explicit operator bool() const noexcept { return ok(); }
};

// True when the bytes start with the 21-byte binary ACT magic ("Eternity Action File").
bool act_has_magic(std::span<const std::uint8_t> bytes) noexcept;

// Parses a binary ACT (v1..v6) or a text/empty compound playlist. On success every byte of
// `bytes` was consumed and `result.act` is set; on failure `result.error` describes the problem.
ActParseResult parse_act(std::span<const std::uint8_t> bytes);

// Convenience wrappers.
bool is_valid_act(std::span<const std::uint8_t> bytes) noexcept;

// ---------------------------------------------------------------------------------------
// Text rendering helpers (ActViewer equivalents; plain UTF-8, '\n' line endings)
// ---------------------------------------------------------------------------------------
// Compound playlists: ActViewer.showCompound() text.
std::string build_compound_text(const Act& act);
// Binary ACT: ActViewer.buildText() text (header, referenced assets, actions, signals, tables).
std::string build_binary_act_text(const Act& act);
// Dispatches: compound -> build_compound_text, binary -> build_binary_act_text.
std::string build_act_text(const Act& act);

// "%.4g" float formatting equivalent, used by the vector table dump.
std::string act_format_g4(float value);

} // namespace dnt::viewers

#endif // DNT_VIEWERS_ACT_HPP
