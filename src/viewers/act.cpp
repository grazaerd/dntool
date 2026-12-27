#include "viewers/act.hpp"

#include "viewers/act_library.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <set>
#include <utility>

namespace dnt::viewers {

namespace {

// ---------------------------------------------------------------------------------------
// Signal metadata fields (ActSignalInfo layout).
// ---------------------------------------------------------------------------------------
struct SignalNameEntry {
    int index;
    const char* name;
};

constexpr SignalNameEntry kSignalNames[] = {
    {0, "UNKNOWN_0"},      {1, "UNKNOWN_1"},          {2, "UNKNOWN_2"},
    {3, "UNKNOWN_3"},      {4, "SI_DAMAGE"},          {9, "UNKNOWN_9"},
    {10, "UNKNOWN_10"},    {11, "SI_MUSIC"},          {12, "SI_PARTICLE"},
    {15, "EFFECT"},        {19, "UNKNOWN_19"},        {31, "UNKNOWN_31"},
    {33, "SI_EFFECT"},     {43, "UNKNOWN_43"},        {45, "UNKNOWN_45"},
    {46, "SI_DEATH"},      {48, "SI_SPAWN_MONSTER"},  {70, "UNKNOWN_70"},
    {78, "UNKNOWN_78"},    {92, "SI_SKIN"},           {999, "SI_TEXTURE"},
};

struct SignalIntCountEntry {
    int index;
    int count;
};

constexpr SignalIntCountEntry kSignalIntCounts[] = {
    {0, 0},     {1, 33},   {2, 6},    {3, 6},    {4, 72},   {5, 4},    {6, 6},    {9, 3},
    {10, 2},    {11, 16},  {12, 28},  {14, 4},   {15, 58},  {16, 10},  {17, 3},   {18, 0},
    {19, 3},    {20, 3},   {21, 8},   {23, 8},   {25, 4},   {27, 3},   {29, 30},  {31, 8},
    {32, 3},    {33, 24},  {34, 1},   {35, 1},   {36, 1},   {37, 33},  {38, 1},   {39, 0},
    {43, 13},   {44, 19},  {45, 7},   {46, 8},   {48, 29},  {49, 7},   {50, 3},   {51, 16},
    {52, 7},    {55, 2},   {56, 16},  {57, 3},   {58, 3},   {59, 6},   {60, 0},   {61, 2},
    {62, 1},    {63, 1},   {64, 0},   {65, 3},   {66, 2},   {67, 0},   {69, 2},   {70, 6},
    {71, 10},   {72, 12},  {73, 13},  {74, 13},  {75, 12},  {76, 14},  {77, 1},   {78, 7},
    {79, 4},    {80, 4},   {81, 7},   {82, 0},   {83, 2},   {84, 1},   {85, 8},   {87, 9},
    {88, 4},    {89, 1},   {90, 2},   {91, 14},  {92, 15},  {93, 18},  {94, 6},   {95, 7},
    {96, 0},    {97, 1},   {98, 0},   {99, 4},   {100, 3},  {101, 3},  {102, 0},  {103, 2},
    {104, 18},  {105, 0},  {106, 6},  {107, 3},  {109, 2},  {111, 2},  {118, 5},  {119, 4},
    {120, 20},  {121, 0},  {122, 5},  {123, 3},  {124, 19}, {125, 0},  {126, 1},  {127, 1},
    {128, 5},   {129, 2},  {130, 0},  {131, 3},  {132, 5},  {133, 2},  {134, 0},  {135, 4},
    {136, 1},   {137, 5},  {138, 15}, {139, 1},  {140, 4},  {141, 0},  {142, 5},  {143, 10},
    {145, 8},   {146, 5},  {147, 6},  {148, 3},  {149, 0},  {151, 8},  {152, 3},  {153, 41},
    {154, 0},   {155, 16}, {156, 2},  {157, 3},  {158, 10}, {159, 6},  {160, 3},  {161, 3},
    {162, 4},
};

// ---------------------------------------------------------------------------------------
// Byte reader / parser
// ---------------------------------------------------------------------------------------
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) noexcept
        : data_(bytes.data()), size_(bytes.size())
    {
    }

    std::size_t pos() const noexcept { return pos_; }
    std::size_t size() const noexcept { return size_; }
    std::size_t remaining() const noexcept { return size_ - pos_; }
    const std::uint8_t* cur() const noexcept { return data_ + pos_; }
    void advance(std::size_t n) noexcept { pos_ += n; }

private:
    const std::uint8_t* data_;
    std::size_t size_;
    std::size_t pos_ = 0;
};

inline std::uint32_t read_le32(const std::uint8_t* p) noexcept
{
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

struct Parser {
    Reader r;
    std::string err;

    explicit Parser(std::span<const std::uint8_t> bytes) noexcept : r(bytes) {}

    bool fail(std::string message)
    {
        if (err.empty()) {
            err = std::move(message);
        }
        return false;
    }

    bool truncated(std::size_t needed, const char* what)
    {
        return fail(std::string("truncated ") + what + " at offset " + std::to_string(r.pos()) + " (need " +
                    std::to_string(needed) + " byte(s), " + std::to_string(r.remaining()) + " remaining)");
    }

    bool read_u8(std::uint8_t& out)
    {
        if (r.remaining() < 1) {
            return truncated(1, "uint8");
        }
        out = *r.cur();
        r.advance(1);
        return true;
    }

    bool read_u32(std::uint32_t& out)
    {
        if (r.remaining() < 4) {
            return truncated(4, "int32");
        }
        out = read_le32(r.cur());
        r.advance(4);
        return true;
    }

    bool read_i32(std::int32_t& out)
    {
        std::uint32_t raw = 0;
        if (!read_u32(raw)) {
            return false;
        }
        out = static_cast<std::int32_t>(raw);
        return true;
    }

    bool read_f32(float& out)
    {
        std::uint32_t raw = 0;
        if (!read_u32(raw)) {
            return false;
        }
        std::memcpy(&out, &raw, sizeof(out));
        return true;
    }

    // LP string: int32 length (including trailing NUL), then raw bytes. Trailing NUL bytes are
    // stripped; len == 0 yields "". Negative lengths and lengths past the end are errors.
    bool lp_string(std::string& out)
    {
        const std::size_t len_pos = r.pos();
        std::int32_t len = 0;
        if (!read_i32(len)) {
            return false;
        }
        if (len < 0) {
            return fail("negative LP string length " + std::to_string(len) + " at offset " + std::to_string(len_pos));
        }
        if (len == 0) {
            out.clear();
            return true;
        }
        if (static_cast<std::size_t>(len) > r.remaining()) {
            return fail("LP string length " + std::to_string(len) + " at offset " + std::to_string(len_pos) +
                        " exceeds remaining " + std::to_string(r.remaining()) + " byte(s)");
        }
        const std::uint8_t* p = r.cur();
        r.advance(static_cast<std::size_t>(len));
        std::size_t end = static_cast<std::size_t>(len);
        while (end > 0 && p[end - 1] == 0) {
            --end;
        }
        out.assign(reinterpret_cast<const char*>(p), end);
        return true;
    }
};

bool read_vec_table(Parser& p, int comps, std::vector<std::int32_t>& indices, std::vector<float>& values)
{
    std::int32_t n = 0;
    if (!p.read_i32(n)) {
        return false;
    }
    if (n < 0) {
        return p.fail("negative vec" + std::to_string(comps) + " table count " + std::to_string(n) + " at offset " +
                      std::to_string(p.r.pos() - 4));
    }
    if (n == 0) {
        return true;
    }
    // Per entry: 4-byte slot id + comps * 4-byte float.
    const std::uint64_t per_entry = 4ull + 4ull * static_cast<std::uint64_t>(comps);
    if (static_cast<std::uint64_t>(n) > p.r.remaining() / per_entry) {
        return p.fail("vec" + std::to_string(comps) + " table count " + std::to_string(n) + " at offset " +
                      std::to_string(p.r.pos() - 4) + " exceeds remaining " + std::to_string(p.r.remaining()) +
                      " byte(s)");
    }
    indices.resize(static_cast<std::size_t>(n));
    values.resize(static_cast<std::size_t>(n) * static_cast<std::size_t>(comps));
    for (std::int32_t& v : indices) {
        if (!p.read_i32(v)) {
            return false;
        }
    }
    for (float& v : values) {
        if (!p.read_f32(v)) {
            return false;
        }
    }
    return true;
}

bool parse_signal(Parser& p, std::int32_t act6, ActSignal& s)
{
    if (!p.read_i32(s.signal_index) || !p.read_i32(s.start_frame) || !p.read_i32(s.end_frame) ||
        !p.read_i32(s.order)) {
        return false;
    }
    if (p.r.remaining() < ACT_DATA_BYTES) {
        return p.truncated(ACT_DATA_BYTES, "signal data block");
    }
    std::memcpy(s.raw_data.data(), p.r.cur(), ACT_DATA_BYTES);
    p.r.advance(ACT_DATA_BYTES);

    const int count = act_signal_int_count(s.signal_index);
    s.data.assign(static_cast<std::size_t>(count), 0);
    const int avail = std::min(count, 64);
    for (int i = 0; i < avail; ++i) {
        const std::uint32_t raw = read_le32(s.raw_data.data() + static_cast<std::size_t>(i) * 4);
        s.data[static_cast<std::size_t>(i)] = static_cast<std::int32_t>(raw);
    }

    if (!read_vec_table(p, 2, s.vec2_index, s.vec2_values)) {
        return false;
    }
    if (!read_vec_table(p, 3, s.vec3_index, s.vec3_values)) {
        return false;
    }
    if (!read_vec_table(p, 4, s.vec4_index, s.vec4_values)) {
        return false;
    }

    std::int32_t ns = 0;
    if (!p.read_i32(ns)) {
        return false;
    }
    if (ns < 0) {
        return p.fail("negative string table count " + std::to_string(ns) + " at offset " +
                      std::to_string(p.r.pos() - 4));
    }
    if (ns > 0) {
        const std::uint64_t n = static_cast<std::uint64_t>(ns);
        if (n > p.r.remaining() / 4) {
            return p.fail("string table count " + std::to_string(ns) + " at offset " +
                          std::to_string(p.r.pos() - 4) + " exceeds remaining " + std::to_string(p.r.remaining()) +
                          " byte(s)");
        }
        s.string_index.resize(static_cast<std::size_t>(ns));
        for (std::int32_t& v : s.string_index) {
            if (!p.read_i32(v)) {
                return false;
            }
        }
        // Every LP string needs at least its 4-byte length field.
        if (n > p.r.remaining() / 4) {
            return p.fail("string table count " + std::to_string(ns) + " exceeds remaining " +
                          std::to_string(p.r.remaining()) + " byte(s) for LP strings");
        }
        s.strings.resize(static_cast<std::size_t>(ns));
        for (std::string& str : s.strings) {
            if (!p.lp_string(str)) {
                return false;
            }
        }
    }

    if (act6 != 0) {
        std::uint8_t b = 0;
        if (!p.read_u8(b)) {
            if (p.err.empty()) {
                p.err = "truncated v6 signal extra byte at offset " + std::to_string(p.r.pos());
            }
            return false;
        }
        s.extra_byte = b;
    } else {
        s.extra_byte = -1;
    }
    return true;
}

bool parse_action(Parser& p, int version, ActAction& a)
{
    if (!p.lp_string(a.name) || !p.lp_string(a.link_ani_name) || !p.read_u32(a.length) ||
        !p.lp_string(a.next_action_name) || !p.read_u32(a.blend_frame) || !p.read_u32(a.next_action_frame)) {
        return false;
    }
    if (version >= 2 && !p.read_i32(a.act2)) {
        return false;
    }
    if (version >= 3 && !p.read_i32(a.act3)) {
        return false;
    }
    if (version >= 4) {
        std::uint8_t b = 0;
        if (!p.read_u8(b)) {
            return false;
        }
        a.act4 = b;
    }
    if (version >= 5 && !p.read_i32(a.act5)) {
        return false;
    }
    if (version >= 6) {
        std::uint8_t b = 0;
        if (!p.read_u8(b)) {
            return false;
        }
        a.act6 = b;
    }

    std::int32_t n = 0;
    if (!p.read_i32(n)) {
        return false;
    }
    if (n < 0) {
        return p.fail("negative signal count " + std::to_string(n) + " in action \"" + a.name + "\"");
    }
    // Minimum on-disk signal: 4 ints header + 256 data + 4 table counts (+ extra byte if act6 != 0).
    const std::size_t min_signal = 288 + (a.act6 != 0 ? 1 : 0);
    // Reserve only what the remaining bytes could possibly hold (a corrupt huge count fails on
    // the first truncated signal instead of allocating gigabytes).
    a.signals.reserve(std::min<std::size_t>(static_cast<std::size_t>(n), p.r.remaining() / min_signal));
    for (std::int32_t i = 0; i < n; ++i) {
        ActSignal s;
        if (!parse_signal(p, a.act6, s)) {
            if (p.err.empty()) {
                p.err = "failed to parse signal " + std::to_string(i) + " of action \"" + a.name + "\"";
            }
            return false;
        }
        a.signals.push_back(std::move(s));
    }
    return true;
}

// Minimum on-disk size of one action for a given version (all LP strings empty, 0 signals).
std::size_t min_action_bytes(int version)
{
    std::size_t n = 24; // 6 fixed 4-byte fields (name/link len + length + next len + blend + nextFrame)
    if (version >= 2) n += 4;
    if (version >= 3) n += 4;
    if (version >= 4) n += 1;
    if (version >= 5) n += 4;
    if (version >= 6) n += 1;
    n += 4; // signal count
    return n;
}

// Splits a text ACT playlist into lines. Handles LF / CRLF, strips a leading UTF-8 BOM and
// drops trailing empty lines (like String.split("\\r?\\n")).
std::vector<std::string> split_playlist(std::span<const std::uint8_t> bytes)
{
    std::vector<std::string> lines;
    std::size_t i = 0;
    if (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) {
        i = 3;
    }
    std::string cur;
    for (; i < bytes.size(); ++i) {
        const std::uint8_t c = bytes[i];
        if (c == '\n') {
            if (!cur.empty() && cur.back() == '\r') {
                cur.pop_back();
            }
            lines.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(static_cast<char>(c));
        }
    }
    if (!cur.empty()) {
        lines.push_back(std::move(cur));
    }
    while (!lines.empty() && lines.back().empty()) {
        lines.pop_back();
    }
    return lines;
}

// ---------------------------------------------------------------------------------------
// Text formatting helpers
// ---------------------------------------------------------------------------------------
void append_int(std::string& out, std::int64_t v)
{
    char buf[32];
    const int n = std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(v));
    if (n > 0) {
        out.append(buf, static_cast<std::size_t>(n));
    }
}

void append_uint(std::string& out, std::uint64_t v)
{
    char buf[32];
    const int n = std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(v));
    if (n > 0) {
        out.append(buf, static_cast<std::size_t>(n));
    }
}

void append_join(std::string& out, const std::set<std::string>& items)
{
    bool first = true;
    for (const std::string& s : items) {
        if (!first) {
            out += ", ";
        }
        first = false;
        out += s;
    }
}

void append_vec(std::string& b, const char* name, const ActSignal& s, const std::vector<std::int32_t>& idx,
                const std::vector<float>& vals, int comps)
{
    if (idx.empty()) {
        return;
    }
    b += "             ";
    b += name;
    b += ":\n";
    for (std::size_t i = 0; i < idx.size(); ++i) {
        const int vi = s.resolve_slot(idx[i]);
        b += "               slot ";
        append_int(b, idx[i]);
        b += " -> [";
        append_int(b, vi);
        b += "] (";
        if (vi >= 0 && static_cast<std::size_t>(vi + 1) * static_cast<std::size_t>(comps) <= vals.size()) {
            for (int c = 0; c < comps; ++c) {
                if (c > 0) {
                    b += ", ";
                }
                b += act_format_g4(vals[static_cast<std::size_t>(vi) * static_cast<std::size_t>(comps) +
                                       static_cast<std::size_t>(c)]);
            }
        }
        b += ")\n";
    }
}

std::string shortest_float(float value)
{
    char buf[64];
    for (int prec = 1; prec <= 9; ++prec) {
        std::snprintf(buf, sizeof(buf), "%.*g", prec, static_cast<double>(value));
        if (std::strtof(buf, nullptr) == value) {
            break;
        }
    }
    return std::string(buf);
}

} // namespace

// ---------------------------------------------------------------------------------------
// Signal metadata functions
// ---------------------------------------------------------------------------------------
std::string act_signal_name(int signal_index)
{
    for (const SignalNameEntry& e : kSignalNames) {
        if (e.index == signal_index) {
            return e.name;
        }
    }
    return "SIG_" + std::to_string(signal_index);
}

int act_signal_int_count(int signal_index) noexcept
{
    for (const SignalIntCountEntry& e : kSignalIntCounts) {
        if (e.index == signal_index) {
            return e.count;
        }
    }
    return 64;
}

std::string_view act_trim(std::string_view text) noexcept
{
    while (!text.empty() && static_cast<unsigned char>(text.front()) <= ' ') {
        text.remove_prefix(1);
    }
    while (!text.empty() && static_cast<unsigned char>(text.back()) <= ' ') {
        text.remove_suffix(1);
    }
    return text;
}

// ---------------------------------------------------------------------------------------
// ActSignal helpers
// ---------------------------------------------------------------------------------------
int ActSignal::resolve_slot(int slot) const noexcept
{
    if (slot < 0 || static_cast<std::size_t>(slot) >= data.size()) {
        return -1;
    }
    return data[static_cast<std::size_t>(slot)];
}

namespace {

bool contains_slot(const std::vector<std::int32_t>& slots, int raw_slot) noexcept
{
    return std::find(slots.begin(), slots.end(), raw_slot) != slots.end();
}

} // namespace

const std::string* ActSignal::string_at_slot(int raw_slot) const noexcept
{
    if (!contains_slot(string_index, raw_slot)) {
        return nullptr;
    }
    const int vi = resolve_slot(raw_slot);
    if (vi < 0 || static_cast<std::size_t>(vi) >= strings.size()) {
        return nullptr;
    }
    return &strings[static_cast<std::size_t>(vi)];
}

std::optional<std::array<float, 2>> ActSignal::vec2_at_slot(int raw_slot) const noexcept
{
    if (!contains_slot(vec2_index, raw_slot)) {
        return std::nullopt;
    }
    const int vi = resolve_slot(raw_slot);
    if (vi < 0 || static_cast<std::size_t>(vi + 1) * 2 > vec2_values.size()) {
        return std::nullopt;
    }
    const std::size_t o = static_cast<std::size_t>(vi) * 2;
    return std::array<float, 2>{vec2_values[o], vec2_values[o + 1]};
}

std::optional<std::array<float, 3>> ActSignal::vec3_at_slot(int raw_slot) const noexcept
{
    if (!contains_slot(vec3_index, raw_slot)) {
        return std::nullopt;
    }
    const int vi = resolve_slot(raw_slot);
    if (vi < 0 || static_cast<std::size_t>(vi + 1) * 3 > vec3_values.size()) {
        return std::nullopt;
    }
    const std::size_t o = static_cast<std::size_t>(vi) * 3;
    return std::array<float, 3>{vec3_values[o], vec3_values[o + 1], vec3_values[o + 2]};
}

std::optional<std::array<float, 4>> ActSignal::vec4_at_slot(int raw_slot) const noexcept
{
    if (!contains_slot(vec4_index, raw_slot)) {
        return std::nullopt;
    }
    const int vi = resolve_slot(raw_slot);
    if (vi < 0 || static_cast<std::size_t>(vi + 1) * 4 > vec4_values.size()) {
        return std::nullopt;
    }
    const std::size_t o = static_cast<std::size_t>(vi) * 4;
    return std::array<float, 4>{vec4_values[o], vec4_values[o + 1], vec4_values[o + 2], vec4_values[o + 3]};
}

std::int32_t ActSignal::data_int(int slot) const noexcept
{
    if (slot < 0 || static_cast<std::size_t>(slot) >= data.size()) {
        return 0;
    }
    return data[static_cast<std::size_t>(slot)];
}

float ActSignal::data_float(int slot) const noexcept
{
    const std::int32_t bits = data_int(slot);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

// ---------------------------------------------------------------------------------------
// Act
// ---------------------------------------------------------------------------------------
std::vector<std::string_view> Act::compound_children() const
{
    std::vector<std::string_view> out;
    out.reserve(child_acts.size());
    for (const std::string& line : child_acts) {
        const std::string_view t = act_trim(line);
        if (!t.empty()) {
            out.push_back(t);
        }
    }
    return out;
}

bool act_has_magic(std::span<const std::uint8_t> bytes) noexcept
{
    return bytes.size() >= ACT_MAGIC.size() && std::memcmp(bytes.data(), ACT_MAGIC.data(), ACT_MAGIC.size()) == 0;
}

ActParseResult parse_act(std::span<const std::uint8_t> bytes)
{
    ActParseResult result;
    if (!act_has_magic(bytes)) {
        Act act;
        act.compound = true;
        act.child_acts = split_playlist(bytes);
        result.act = std::move(act);
        return result;
    }

    if (bytes.size() < ACT_HEADER_BYTES) {
        result.error = "truncated ACT header: " + std::to_string(bytes.size()) + " of " +
                       std::to_string(ACT_HEADER_BYTES) + " bytes";
        return result;
    }

    Parser p(bytes);

    Act act;
    {
        const std::uint8_t* m = bytes.data();
        std::size_t len = 0;
        while (len < ACT_MAGIC_FIELD_BYTES && m[len] != 0) {
            ++len;
        }
        act.magic.assign(reinterpret_cast<const char*>(m), len);
    }
    p.r.advance(ACT_MAGIC_FIELD_BYTES);

    if (!p.read_i32(act.version)) {
        result.error = p.err;
        return result;
    }
    if (act.version < ACT_MIN_VERSION || act.version > ACT_MAX_VERSION) {
        result.error = "unsupported ACT version " + std::to_string(act.version) + " (expected 1..6)";
        return result;
    }

    std::int32_t count = 0;
    if (!p.read_i32(count)) {
        result.error = p.err;
        return result;
    }
    if (count < 0) {
        result.error = "negative action count " + std::to_string(count);
        return result;
    }
    const std::size_t min_action = min_action_bytes(act.version);
    // Reserve only what the remaining bytes could possibly hold (a corrupt huge count fails on
    // the first truncated action instead of allocating gigabytes).
    act.actions.reserve(std::min<std::size_t>(static_cast<std::size_t>(count), p.r.remaining() / min_action));
    for (std::int32_t i = 0; i < count; ++i) {
        ActAction a;
        if (!parse_action(p, act.version, a)) {
            result.error = "action " + std::to_string(i) + " at offset " + std::to_string(p.r.pos()) + ": " +
                           (p.err.empty() ? std::string("parse error") : p.err);
            return result;
        }
        act.actions.push_back(std::move(a));
    }

    if (p.r.remaining() != 0) {
        result.error = std::to_string(p.r.remaining()) + " trailing byte(s) after the last action at offset " +
                       std::to_string(p.r.pos());
        return result;
    }

    result.act = std::move(act);
    return result;
}

bool is_valid_act(std::span<const std::uint8_t> bytes) noexcept
{
    try {
        return parse_act(bytes).ok();
    } catch (...) {
        return false;
    }
}

// ---------------------------------------------------------------------------------------
// ActViewer text equivalents
// ---------------------------------------------------------------------------------------
std::string build_compound_text(const Act& act)
{
    std::string b;
    b += "Compound ACT playlist\n";
    b += "Select a child .act file on the right to view its actions and music/ptc/eff references.\n\n";
    for (const std::string_view child : act.compound_children()) {
        b += child;
        b.push_back('\n');
    }
    return b;
}

std::string build_binary_act_text(const Act& act)
{
    ActAssetRefs all;
    for (const ActAction& a : act.actions) {
        merge_asset_refs(all, ActLibrary::refs(a));
    }

    std::string b;
    b.reserve(4096);
    b += "======================================================\n";
    b += "HEADER\n";
    b += "magic: ";
    b += act.magic;
    b += '\n';
    b += "version: ";
    append_int(b, act.version);
    b += '\n';
    b += "actions: ";
    append_int(b, static_cast<std::int64_t>(act.actions.size()));
    b += '\n';
    b += "======================================================\n";
    b += "REFERENCED ASSETS\n";

    b += "all with extension (";
    append_int(b, static_cast<std::int64_t>(all.assets.size()));
    b += "): ";
    append_join(b, all.assets);
    b += '\n';

    b += "music (";
    append_int(b, static_cast<std::int64_t>(all.music.size()));
    b += "): ";
    append_join(b, all.music);
    b += '\n';

    b += "particles (";
    append_int(b, static_cast<std::int64_t>(all.particles.size()));
    b += "): ";
    append_join(b, all.particles);
    b += '\n';

    b += "effects (";
    append_int(b, static_cast<std::int64_t>(all.effects.size()));
    b += "): ";
    append_join(b, all.effects);
    b += '\n';

    b += "dds/decals (";
    append_int(b, static_cast<std::int64_t>(all.decals.size()));
    b += "): ";
    append_join(b, all.decals);
    b += '\n';

    b += "act/actions (";
    append_int(b, static_cast<std::int64_t>(all.actions.size()));
    b += "): ";
    append_join(b, all.actions);
    b += '\n';

    b += "mesh/ani/cam (";
    append_int(b, static_cast<std::int64_t>(all.meshes.size()));
    b += "): ";
    append_join(b, all.meshes);
    b += '\n';

    b += "other assets (";
    append_int(b, static_cast<std::int64_t>(all.other_assets.size()));
    b += "): ";
    append_join(b, all.other_assets);
    b += '\n';

    b += "======================================================\n";
    b += "ACTIONS (";
    append_int(b, static_cast<std::int64_t>(act.actions.size()));
    b += ")\n";

    for (std::size_t i = 0; i < act.actions.size(); ++i) {
        const ActAction& a = act.actions[i];
        char idx_buf[32];
        std::snprintf(idx_buf, sizeof(idx_buf), "[%3d] \"", static_cast<int>(i));
        b += idx_buf;
        b += a.name;
        b += "\"\n";
        b += "      linkAni: \"";
        b += a.link_ani_name;
        b += "\"\n";
        b += "      length: ";
        append_uint(b, a.length);
        b += "  nextAction: \"";
        b += a.next_action_name;
        b += "\"  blendFrame: ";
        append_uint(b, a.blend_frame);
        b += "  nextActionFrame: ";
        append_uint(b, a.next_action_frame);
        b += '\n';
        b += "      settings: act2=";
        append_int(b, a.act2);
        b += " act3=";
        append_int(b, a.act3);
        b += " act4=";
        append_int(b, a.act4);
        b += " act5=";
        append_int(b, a.act5);
        b += " act6=";
        append_int(b, a.act6);
        b += '\n';
        b += "      signals: ";
        append_int(b, static_cast<std::int64_t>(a.signals.size()));
        b += '\n';

        for (std::size_t j = 0; j < a.signals.size(); ++j) {
            const ActSignal& s = a.signals[j];
            char sig_buf[160];
            std::snprintf(sig_buf, sizeof(sig_buf), "        [%2d] SIG %d (%s) frames %d..%d order %d\n",
                          static_cast<int>(j), s.signal_index, act_signal_name(s.signal_index).c_str(),
                          s.start_frame, s.end_frame, s.order);
            b += sig_buf;

            if (!s.data.empty()) {
                b += "             data[";
                append_int(b, static_cast<std::int64_t>(s.data.size()));
                b += "]: ";
                const std::size_t show = std::min<std::size_t>(s.data.size(), 16);
                for (std::size_t k = 0; k < show; ++k) {
                    if (k > 0) {
                        b += ", ";
                    }
                    append_int(b, s.data[k]);
                }
                if (s.data.size() > show) {
                    b += ", ...";
                }
                b += '\n';
            }

            append_vec(b, "vec2", s, s.vec2_index, s.vec2_values, 2);
            append_vec(b, "vec3", s, s.vec3_index, s.vec3_values, 3);
            append_vec(b, "vec4", s, s.vec4_index, s.vec4_values, 4);

            if (!s.string_index.empty()) {
                b += "             strings:\n";
                for (std::size_t k = 0; k < s.string_index.size(); ++k) {
                    const int vi = s.resolve_slot(s.string_index[k]);
                    const char* val = (vi >= 0 && static_cast<std::size_t>(vi) < s.strings.size())
                                          ? s.strings[static_cast<std::size_t>(vi)].c_str()
                                          : "";
                    b += "               slot ";
                    append_int(b, s.string_index[k]);
                    b += " -> [";
                    append_int(b, vi);
                    b += "] \"";
                    b += val;
                    b += "\"\n";
                }
            }
            if (s.extra_byte >= 0) {
                b += "             extraByte: ";
                append_int(b, s.extra_byte);
                b += '\n';
            }
        }
    }
    return b;
}

std::string build_act_text(const Act& act)
{
    return act.is_compound() ? build_compound_text(act) : build_binary_act_text(act);
}

std::string act_format_g4(float value)
{
    // "%.4g" formatting: 4 significant digits, trailing zeros kept (1.0 -> "1.000",
    // 0.375 -> "0.3750", 1234.5 -> "1235"), scientific notation when decimal exponent < -4 or
    // >= precision ("1.000e-05", "1.235e+04"), zero -> "0.000" ("-0.000" for -0.0).
    if (std::isnan(value)) {
        return "NaN";
    }
    if (std::isinf(value)) {
        return value < 0.0f ? "-Infinity" : "Infinity";
    }
    const bool negative = std::signbit(value);
    const float abs_value = std::fabs(value);
    constexpr int precision = 4;
    if (abs_value == 0.0f) {
        return negative ? "-0.000" : "0.000";
    }

    // Shortest round-tripping decimal representation of the float (like Float.toString).
    const std::string s = shortest_float(abs_value);

    int exp10 = 0;
    std::string mantissa = s;
    const std::size_t epos = mantissa.find_first_of("eE");
    if (epos != std::string::npos) {
        exp10 = std::atoi(mantissa.c_str() + epos + 1);
        mantissa.resize(epos);
    }

    std::string digits;
    int int_len = 0;
    bool after_dot = false;
    for (char c : mantissa) {
        if (c == '.') {
            after_dot = true;
        } else if (c >= '0' && c <= '9') {
            digits.push_back(c);
            if (!after_dot) {
                ++int_len;
            }
        }
    }

    int dec_exp = int_len - 1 + exp10;
    std::size_t lead = 0;
    while (lead < digits.size() && digits[lead] == '0') {
        ++lead;
        --dec_exp;
    }
    digits.erase(0, lead);
    while (!digits.empty() && digits.back() == '0') {
        digits.pop_back();
    }

    // Round to `precision` significant digits, half-up on the **exact binary float value**
    // (reference formatting semantics; e.g. 128.45f = 128.4499969... -> "128.4", 1234.5f -> "1235").
    // reference `%g` rounding is half-up too.
    if (static_cast<int>(digits.size()) > precision) {
        bool round_up = digits[static_cast<std::size_t>(precision)] >= '5';
        // The shortest representation ends exactly on the halfway digit "5": the exact binary
        // value decides the direction (trailing zeros were stripped, so size == precision + 1).
        if (round_up && static_cast<int>(digits.size()) == precision + 1 &&
            digits[static_cast<std::size_t>(precision)] == '5') {
            const double prefix = std::strtod(digits.substr(0, static_cast<std::size_t>(precision)).c_str(), nullptr);
            const double tie = (prefix + 0.5) * std::pow(10.0, dec_exp - (precision - 1));
            round_up = static_cast<double>(abs_value) >= tie;
        }
        digits.resize(static_cast<std::size_t>(precision));
        if (round_up) {
            int i = precision - 1;
            while (i >= 0) {
                if (digits[static_cast<std::size_t>(i)] == '9') {
                    digits[static_cast<std::size_t>(i)] = '0';
                    --i;
                } else {
                    ++digits[static_cast<std::size_t>(i)];
                    break;
                }
            }
            if (i < 0) {
                digits.insert(digits.begin(), '1');
                digits.resize(static_cast<std::size_t>(precision));
                ++dec_exp;
            }
        }
    } else {
        digits.append(static_cast<std::size_t>(precision) - digits.size(), '0');
    }

    std::string out;
    if (negative) {
        out.push_back('-');
    }
    if (dec_exp < -4 || dec_exp >= precision) {
        out.push_back(digits[0]);
        out.push_back('.');
        out.append(digits, 1, std::string::npos);
        out.push_back('e');
        out.push_back(dec_exp < 0 ? '-' : '+');
        const int e = dec_exp < 0 ? -dec_exp : dec_exp;
        char ebuf[16];
        std::snprintf(ebuf, sizeof(ebuf), "%02d", e);
        out += ebuf;
    } else if (dec_exp < 0) {
        out += "0.";
        out.append(static_cast<std::size_t>(-dec_exp - 1), '0');
        out += digits;
    } else {
        const int int_digits = dec_exp + 1;
        if (int_digits >= precision) {
            out += digits;
            out.append(static_cast<std::size_t>(int_digits - precision), '0');
        } else {
            out.append(digits, 0, static_cast<std::size_t>(int_digits));
            out.push_back('.');
            out.append(digits, static_cast<std::size_t>(int_digits), std::string::npos);
        }
    }
    return out;
}

} // namespace dnt::viewers
