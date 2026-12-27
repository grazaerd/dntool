// Standalone tests for the ACT (Eternity Action File) subsystem:
//   src/viewers/act.{hpp,cpp}          binary v1..v6 / compound playlist parser + ActViewer text helpers
//   src/viewers/act_library.{hpp,cpp}  compound playlist resolution, action matching, asset references
//
// Build (also needs the PAK reader sources + vendored libdeflate for the PAK tests):
//   & "J:\clang\bin\clang++.exe" -std=c++20 -O2 -I J:\dntool\src -I J:\dntool\lib\libdeflate ^
//       "J:\dntool\test\act_test.cpp" "J:\dntool\src\viewers\act.cpp" "J:\dntool\src\viewers\act_library.cpp" ^
//       "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
//       "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\libdeflate\libdeflate.a" ^
//       -o "J:\dntool\test\act_test.exe"
//
// Sections:
//   1. Signal metadata / extension / formatting unit checks.
//   2. Synthetic binary ACT v1..v6, LP strings, table indirection, extra byte, strict EOF.
//   3. Compound text playlists (CRLF, BOM, whitespace, zero-byte) and ActViewer text output.
//   4. Malformed / truncated inputs (all must be rejected without crashing).
//   5. ActLibrary with an in-memory provider (compound recursion, cycle, depth limit, errors).
//   6. Every .act in J:\Temp\opencode\dn_fixtures\acts (18,232 client binary ACTs; corpus totals).
//   7. Client PAKs (L:\DragonNest\Resource*.pak): scan .act entries of selected PAKs, then resolve
//      compound playlists (archer.act, warrior.act, ...) and asset refs across all 32 PAK indexes.

#include "viewers/act.hpp"
#include "viewers/act_library.hpp"
#include "pak/pak_core.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace dnt::viewers;
namespace fs = std::filesystem;

namespace {

int g_checks = 0;
int g_failures = 0;

void check_impl(bool ok, const char* expr, int line)
{
    ++g_checks;
    if (!ok) {
        ++g_failures;
        std::printf("FAIL line %d: %s\n", line, expr);
    }
}

#define CHECK(cond) check_impl(static_cast<bool>(cond), #cond, __LINE__)

void section(const char* title)
{
    std::printf("\n=== %s ===\n", title);
}

std::string to_lower(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
    }
    return out;
}

std::string_view trim_view(std::string_view s)
{
    while (!s.empty() && static_cast<unsigned char>(s.front()) <= ' ') {
        s.remove_prefix(1);
    }
    while (!s.empty() && static_cast<unsigned char>(s.back()) <= ' ') {
        s.remove_suffix(1);
    }
    return s;
}

bool ends_with(std::string_view s, std::string_view suffix)
{
    return s.size() >= suffix.size() && s.substr(s.size() - suffix.size()) == suffix;
}

std::vector<std::uint8_t> to_bytes(std::string_view s)
{
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

bool read_file(const fs::path& p, std::vector<std::uint8_t>& out)
{
    std::ifstream f(p, std::ios::binary);
    if (!f) {
        return false;
    }
    f.seekg(0, std::ios::end);
    const std::streamoff size = f.tellg();
    f.seekg(0, std::ios::beg);
    if (size < 0) {
        return false;
    }
    out.resize(static_cast<std::size_t>(size));
    if (size > 0) {
        f.read(reinterpret_cast<char*>(out.data()), size);
    }
    return static_cast<bool>(f) || (size == 0 && f.eof());
}

// ---------------------------------------------------------------------------------------
// Synthetic ACT builders
// ---------------------------------------------------------------------------------------
void put_i32(std::vector<std::uint8_t>& v, std::int32_t x)
{
    const std::uint32_t u = static_cast<std::uint32_t>(x);
    v.push_back(static_cast<std::uint8_t>(u & 0xFFu));
    v.push_back(static_cast<std::uint8_t>((u >> 8) & 0xFFu));
    v.push_back(static_cast<std::uint8_t>((u >> 16) & 0xFFu));
    v.push_back(static_cast<std::uint8_t>((u >> 24) & 0xFFu));
}

void put_u32(std::vector<std::uint8_t>& v, std::uint32_t u) { put_i32(v, static_cast<std::int32_t>(u)); }

std::uint32_t fbits(float f)
{
    std::uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    return u;
}

void put_f32(std::vector<std::uint8_t>& v, float f) { put_u32(v, fbits(f)); }

void put_lp(std::vector<std::uint8_t>& v, std::string_view s)
{
    put_i32(v, static_cast<std::int32_t>(s.size() + 1));
    v.insert(v.end(), s.begin(), s.end());
    v.push_back(0);
}

void put_magic(std::vector<std::uint8_t>& out)
{
    for (std::size_t i = 0; i < ACT_MAGIC_FIELD_BYTES; ++i) {
        out.push_back(i < ACT_MAGIC.size() ? static_cast<std::uint8_t>(ACT_MAGIC[i]) : 0);
    }
}

struct SignalSpec {
    std::int32_t index = 12;
    std::int32_t start = 0;
    std::int32_t end = 1;
    std::int32_t order = 0;
    std::vector<std::pair<std::int32_t, std::uint32_t>> data; // slot -> raw bits
    std::vector<std::int32_t> vec2_slots;
    std::vector<float> vec2_vals;
    std::vector<std::int32_t> vec3_slots;
    std::vector<float> vec3_vals;
    std::vector<std::int32_t> vec4_slots;
    std::vector<float> vec4_vals;
    std::vector<std::int32_t> str_slots;
    std::vector<std::string> strs;
    std::uint8_t extra = 0;

    void set_int(std::int32_t slot, std::int32_t value) { data.push_back({slot, static_cast<std::uint32_t>(value)}); }
    void set_float(std::int32_t slot, float value) { data.push_back({slot, fbits(value)}); }
};

struct ActionSpec {
    std::string name;
    std::string link;
    std::uint32_t length = 0;
    std::string next;
    std::uint32_t blend = 0;
    std::uint32_t next_frame = 0;
    std::int32_t act2 = 0;
    std::int32_t act3 = 0;
    std::int32_t act4 = 0;
    std::int32_t act5 = 0;
    std::int32_t act6 = 0;
    std::vector<SignalSpec> signals;
};

void put_signal(std::vector<std::uint8_t>& out, const SignalSpec& s, bool with_extra)
{
    put_i32(out, s.index);
    put_i32(out, s.start);
    put_i32(out, s.end);
    put_i32(out, s.order);
    std::array<std::uint8_t, ACT_DATA_BYTES> raw{};
    for (const auto& kv : s.data) {
        if (kv.first >= 0 && kv.first < 64) {
            std::memcpy(raw.data() + static_cast<std::size_t>(kv.first) * 4, &kv.second, 4);
        }
    }
    out.insert(out.end(), raw.begin(), raw.end());
    const auto put_table = [&out](const std::vector<std::int32_t>& slots, const std::vector<float>& vals) {
        put_i32(out, static_cast<std::int32_t>(slots.size()));
        for (std::int32_t x : slots) {
            put_i32(out, x);
        }
        for (float f : vals) {
            put_f32(out, f);
        }
    };
    put_table(s.vec2_slots, s.vec2_vals);
    put_table(s.vec3_slots, s.vec3_vals);
    put_table(s.vec4_slots, s.vec4_vals);
    put_i32(out, static_cast<std::int32_t>(s.str_slots.size()));
    for (std::int32_t x : s.str_slots) {
        put_i32(out, x);
    }
    for (const std::string& str : s.strs) {
        put_lp(out, str);
    }
    if (with_extra) {
        out.push_back(s.extra);
    }
}

void put_action(std::vector<std::uint8_t>& out, int version, const ActionSpec& a)
{
    put_lp(out, a.name);
    put_lp(out, a.link);
    put_u32(out, a.length);
    put_lp(out, a.next);
    put_u32(out, a.blend);
    put_u32(out, a.next_frame);
    if (version >= 2) put_i32(out, a.act2);
    if (version >= 3) put_i32(out, a.act3);
    if (version >= 4) out.push_back(static_cast<std::uint8_t>(a.act4 & 0xFF));
    if (version >= 5) put_i32(out, a.act5);
    if (version >= 6) out.push_back(static_cast<std::uint8_t>(a.act6 & 0xFF));
    put_i32(out, static_cast<std::int32_t>(a.signals.size()));
    const bool with_extra = (version >= 6) && ((a.act6 & 0xFF) != 0);
    for (const SignalSpec& s : a.signals) {
        put_signal(out, s, with_extra);
    }
}

std::vector<std::uint8_t> build_act(int version, const std::vector<ActionSpec>& actions)
{
    std::vector<std::uint8_t> out;
    put_magic(out);
    put_i32(out, version);
    put_i32(out, static_cast<std::int32_t>(actions.size()));
    for (const ActionSpec& a : actions) {
        put_action(out, version, a);
    }
    return out;
}

// Header + 1 action + custom signal body. When sig_count == 1 a signal header + data_block +
// after_data (+ extra byte if version>=6 and act6!=0 and write_extra) is appended. When
// sig_count != 1 no signal body is appended (used for count validation tests).
std::vector<std::uint8_t> build_raw_signal_act(int version, int act6, std::int32_t sig_count, std::int32_t sig_index,
                                               const std::vector<std::uint8_t>& data_block,
                                               const std::vector<std::uint8_t>& after_data,
                                               bool write_extra = true, std::int32_t action_count = 1)
{
    std::vector<std::uint8_t> out;
    put_magic(out);
    put_i32(out, version);
    put_i32(out, action_count);
    if (action_count == 0) {
        return out;
    }
    put_lp(out, "Act");
    put_lp(out, "Link");
    put_u32(out, 10);
    put_lp(out, "Next");
    put_u32(out, 0);
    put_u32(out, 0);
    if (version >= 2) put_i32(out, 0);
    if (version >= 3) put_i32(out, 0);
    if (version >= 4) out.push_back(0);
    if (version >= 5) put_i32(out, 0);
    if (version >= 6) out.push_back(static_cast<std::uint8_t>(act6 & 0xFF));
    put_i32(out, sig_count);
    if (sig_count == 1) {
        put_i32(out, sig_index);
        put_i32(out, 0);
        put_i32(out, 1);
        put_i32(out, 0);
        out.insert(out.end(), data_block.begin(), data_block.end());
        out.insert(out.end(), after_data.begin(), after_data.end());
        if (version >= 6 && (act6 & 0xFF) != 0) {
            out.push_back(0x5A);
        }
    }
    if (!write_extra && version >= 6 && (act6 & 0xFF) != 0) {
        // Caller-supplied after_data is used verbatim (no extra byte appended) when write_extra
        // is false; rebuild without the byte for the missing-extra-byte test.
        if (sig_count == 1) {
            out.pop_back();
        }
    }
    return out;
}

std::vector<std::uint8_t> empty_signal_tail() { return std::vector<std::uint8_t>(16, 0); }

std::vector<std::uint8_t> i32s(std::initializer_list<std::int32_t> values)
{
    std::vector<std::uint8_t> v;
    for (const std::int32_t x : values) {
        put_i32(v, x);
    }
    return v;
}

std::vector<std::uint8_t> append_bytes(std::vector<std::uint8_t> v, std::string_view more)
{
    v.insert(v.end(), more.begin(), more.end());
    return v;
}

// ---------------------------------------------------------------------------------------
// 1. Metadata / extension / format unit checks
// ---------------------------------------------------------------------------------------
void test_metadata()
{
    section("1. signal metadata, extension parsing, %.4g formatting");

    CHECK(ACT_MAGIC == "Eternity Action File");
    CHECK(act_signal_name(0) == "UNKNOWN_0");
    CHECK(act_signal_name(4) == "SI_DAMAGE");
    CHECK(act_signal_name(11) == "SI_MUSIC");
    CHECK(act_signal_name(12) == "SI_PARTICLE");
    CHECK(act_signal_name(15) == "EFFECT");
    CHECK(act_signal_name(19) == "UNKNOWN_19");
    CHECK(act_signal_name(31) == "UNKNOWN_31");
    CHECK(act_signal_name(33) == "SI_EFFECT");
    CHECK(act_signal_name(43) == "UNKNOWN_43");
    CHECK(act_signal_name(45) == "UNKNOWN_45");
    CHECK(act_signal_name(46) == "SI_DEATH");
    CHECK(act_signal_name(48) == "SI_SPAWN_MONSTER");
    CHECK(act_signal_name(70) == "UNKNOWN_70");
    CHECK(act_signal_name(78) == "UNKNOWN_78");
    CHECK(act_signal_name(92) == "SI_SKIN");
    CHECK(act_signal_name(999) == "SI_TEXTURE");
    CHECK(act_signal_name(5) == "SIG_5");
    CHECK(act_signal_name(7) == "SIG_7");
    CHECK(act_signal_name(-3) == "SIG_-3");

    // ActSignalInfo.intCount spot values (sub_140B48B40) + defaults.
    CHECK(act_signal_int_count(0) == 0);
    CHECK(act_signal_int_count(4) == 72);
    CHECK(act_signal_int_count(11) == 16);
    CHECK(act_signal_int_count(12) == 28);
    CHECK(act_signal_int_count(15) == 58);
    CHECK(act_signal_int_count(29) == 30);
    CHECK(act_signal_int_count(33) == 24);
    CHECK(act_signal_int_count(37) == 33);
    CHECK(act_signal_int_count(44) == 19);
    CHECK(act_signal_int_count(46) == 8);
    CHECK(act_signal_int_count(48) == 29);
    CHECK(act_signal_int_count(51) == 16);
    CHECK(act_signal_int_count(60) == 0);
    CHECK(act_signal_int_count(87) == 9);
    CHECK(act_signal_int_count(92) == 15);
    CHECK(act_signal_int_count(120) == 20);
    CHECK(act_signal_int_count(124) == 19);
    CHECK(act_signal_int_count(153) == 41);
    CHECK(act_signal_int_count(162) == 4);
    CHECK(act_signal_int_count(7) == 64);
    CHECK(act_signal_int_count(8) == 64);
    CHECK(act_signal_int_count(13) == 64);
    CHECK(act_signal_int_count(1000) == 64);
    CHECK(act_signal_int_count(-1) == 64);

    // Every entry in the zero-int list.
    for (int s : {0, 18, 39, 60, 64, 67, 82, 96, 98, 102, 105, 121, 125, 130, 134, 141, 149, 154}) {
        CHECK(act_signal_int_count(s) == 0);
    }
    // A few 1/3/6/8/16-count lists.
    for (int s : {34, 35, 36, 38, 62, 63, 77, 84, 89, 97, 126, 127, 136, 139}) {
        CHECK(act_signal_int_count(s) == 1);
    }
    for (int s : {9, 17, 19, 20, 27, 32, 50, 57, 58, 65, 100, 101, 107, 123, 131, 148, 152, 157, 160, 161}) {
        CHECK(act_signal_int_count(s) == 3);
    }
    for (int s : {2, 6, 59, 70, 94, 106, 147, 159}) {
        CHECK(act_signal_int_count(s) == 6);
    }
    for (int s : {11, 51, 56, 155}) {
        CHECK(act_signal_int_count(s) == 16);
    }

    // extension_of (ViewerUtils.extensionOf port)
    CHECK(act_extension_of("Dust_big02.ptc") == "ptc");
    CHECK(act_extension_of("FILE.OGG") == "ogg");
    CHECK(act_extension_of("bar.ptc.") == "ptc");
    CHECK(act_extension_of("bar.ptc...") == "ptc");
    CHECK(act_extension_of("foo.ptc;") == "ptc");
    CHECK(act_extension_of("foo.ptc;;;") == "ptc");
    CHECK(act_extension_of("<x.dds>") == "dds");
    CHECK(act_extension_of("123.456") == "");
    CHECK(act_extension_of("dir.with.dot/file") == "");
    CHECK(act_extension_of("dir.with.dot\\file.ptc") == "ptc");
    CHECK(act_extension_of("C:\\x\\y.wav") == "wav");
    CHECK(act_extension_of("noext") == "");
    CHECK(act_extension_of(" . ") == "");
    CHECK(act_extension_of("a.b-c") == "");
    CHECK(act_extension_of("a.") == "");
    CHECK(act_extension_of("  Skill.ptc  ") == "ptc");
    CHECK(act_extension_of("a.b_c") == "b_c");
    CHECK(act_extension_of("a.b2") == "b2");
    CHECK(act_extension_of("a.2b") == "2b");
    CHECK(act_extension_of("a.22") == "");
    CHECK(act_extension_of("") == "");

    // act_norm_key = ActLibrary.norm
    CHECK(act_norm_key("  Hero_Idle\t") == "hero_idle");
    CHECK(act_norm_key(std::string_view("He\0ro_Idle", 10)) == "hero_idle");
    CHECK(act_norm_key("") == "");
    CHECK(act_norm_key(" \r\n ") == "");

    // %.4g formatting equivalence (expected strings produced by reference formatting).
    CHECK(act_format_g4(0.0f) == "0.000");
    CHECK(act_format_g4(-0.0f) == "-0.000");
    CHECK(act_format_g4(0.375f) == "0.3750");
    CHECK(act_format_g4(1.0f) == "1.000");
    CHECK(act_format_g4(21.065239f) == "21.07");
    CHECK(act_format_g4(1.0e-4f) == "0.0001000");
    CHECK(act_format_g4(1.0e-5f) == "1.000e-05");
    CHECK(act_format_g4(12345.0f) == "1.235e+04");
    CHECK(act_format_g4(1234.5f) == "1235");
    CHECK(act_format_g4(0.5f) == "0.5000");
    CHECK(act_format_g4(100.0f) == "100.0");
    CHECK(act_format_g4(2000.0f) == "2000");
    CHECK(act_format_g4(9.99999f) == "10.00");
    CHECK(act_format_g4(-0.5f) == "-0.5000");
    CHECK(act_format_g4(3.1415927f) == "3.142");
    CHECK(act_format_g4(9.9996f) == "10.00");
    // Tie cases: reference rounding uses the exact binary float value, not the shortest decimal string.
    CHECK(act_format_g4(128.45f) == "128.4");
    CHECK(act_format_g4(819.05f) == "819.0");
    CHECK(act_format_g4(-280.05f) == "-280.0");
    CHECK(act_format_g4(522.35f) == "522.3");
    CHECK(act_format_g4(0.53215f) == "0.5321");
    CHECK(act_format_g4(198.65f) == "198.6");
    CHECK(act_format_g4(729.05f) == "729.0");
    CHECK(act_format_g4(809.05f) == "809.0");
    CHECK(act_format_g4(1.2345f) == "1.235");
    CHECK(act_format_g4(2.5f) == "2.500");
    CHECK(act_format_g4(1.0005f) == "1.000");
    CHECK(act_format_g4(1.0015f) == "1.002");
    CHECK(act_format_g4(1.0025f) == "1.003");
    CHECK(act_format_g4(1.0035f) == "1.003");
    CHECK(act_format_g4(0.00015f) == "0.0001500");
}

// ---------------------------------------------------------------------------------------
// 2. Synthetic binary ACT parsing
// ---------------------------------------------------------------------------------------
SignalSpec make_particle_signal()
{
    SignalSpec s;
    s.index = 12;
    s.start = 10;
    s.end = 11;
    s.order = 3;
    s.extra = 0x2A;
    // data slots: [0]=0 [3]=0 [7]=0 [9]=1 [10]=1 [11]=float(0.4) [19]=2 [21]=0
    s.set_int(0, 0);
    s.set_int(3, 0);
    s.set_int(7, 0);
    s.set_int(9, 1);
    s.set_int(10, 1);
    s.set_float(11, 0.4f);
    s.set_int(19, 2);
    s.set_int(21, 0);
    s.vec2_slots = {21};
    s.vec2_vals = {1.5f, -2.25f};
    s.vec3_slots = {3, 9};
    s.vec3_vals = {1.0f, 2.0f, 3.0f, 0.375f, 0.5f, 1.0f};
    s.vec4_slots = {7};
    s.vec4_vals = {1.0f, 2.0f, 3.0f, 4.0f};
    s.str_slots = {0, 10, 19};
    s.strs = {"Dust_big02.ptc", "", "Hit.wav"};
    return s;
}

void test_synthetic_binary()
{
    section("2. synthetic binary ACT v1..v6, LP strings, table indirection, extra byte");

    for (int version = 1; version <= 6; ++version) {
        ActionSpec a;
        a.name = "Atk";
        a.link = "Hero_Atk";
        a.length = 123;
        a.next = "Idle";
        a.blend = 5;
        a.next_frame = 9;
        a.act2 = -2;
        a.act3 = 7;
        a.act4 = 255;
        a.act5 = 123456;
        a.act6 = 1;
        a.signals.push_back(make_particle_signal());

        ActionSpec b;
        b.name = "Idle";
        b.length = 0x80000000u;
        b.act6 = 0;

        const std::vector<std::uint8_t> bytes = build_act(version, {a, b});
        ActParseResult r = parse_act(bytes);
        CHECK(r.ok());
        if (!r.ok()) {
            std::printf("  v%d parse error: %s\n", version, r.error.c_str());
            continue;
        }
        const Act& act = *r.act;
        CHECK(!act.is_compound());
        CHECK(act.magic == "Eternity Action File");
        CHECK(act.version == version);
        CHECK(act.actions.size() == 2);
        if (act.actions.size() != 2) {
            continue;
        }
        const ActAction& p = act.actions[0];
        CHECK(p.name == "Atk");
        CHECK(p.link_ani_name == "Hero_Atk");
        CHECK(p.length == 123u);
        CHECK(p.next_action_name == "Idle");
        CHECK(p.blend_frame == 5u);
        CHECK(p.next_action_frame == 9u);
        CHECK(p.act2 == (version >= 2 ? -2 : 0));
        CHECK(p.act3 == (version >= 3 ? 7 : 0));
        CHECK(p.act4 == (version >= 4 ? 255 : 0));
        CHECK(p.act5 == (version >= 5 ? 123456 : 0));
        CHECK(p.act6 == (version >= 6 ? 1 : 0));
        CHECK(p.signals.size() == 1);
        CHECK(act.actions[1].name == "Idle");
        CHECK(act.actions[1].length == 0x80000000u);
        CHECK(act.actions[1].signals.empty());
        if (p.signals.size() != 1) {
            continue;
        }
        const ActSignal& s = p.signals[0];
        CHECK(s.signal_index == 12);
        CHECK(s.start_frame == 10);
        CHECK(s.end_frame == 11);
        CHECK(s.order == 3);
        CHECK(s.signal_name() == "SI_PARTICLE");
        CHECK(s.data.size() == 28);
        CHECK(s.raw_data.size() == 256);
        CHECK(s.data[0] == 0);
        CHECK(s.data[3] == 0);
        CHECK(s.data[7] == 0);
        CHECK(s.data[9] == 1);
        CHECK(s.data[10] == 1);
        CHECK(s.data[19] == 2);
        CHECK(s.data[21] == 0);
        CHECK(s.data_float(11) == 0.4f);
        CHECK(s.data_int(27) == 0);
        CHECK(s.data_int(28) == 0);
        CHECK(s.data_int(-1) == 0);
        CHECK(s.resolve_slot(0) == 0);
        CHECK(s.resolve_slot(10) == 1);
        CHECK(s.resolve_slot(19) == 2);
        CHECK(s.resolve_slot(21) == 0);
        CHECK(s.resolve_slot(27) == 0);
        CHECK(s.resolve_slot(28) == -1);
        CHECK(s.resolve_slot(-1) == -1);
        CHECK(s.vec2_index == std::vector<std::int32_t>{21});
        CHECK(s.vec2_values.size() == 2 && s.vec2_values[0] == 1.5f && s.vec2_values[1] == -2.25f);
        CHECK(s.vec3_index == (std::vector<std::int32_t>{3, 9}));
        CHECK(s.vec3_values.size() == 6 && s.vec3_values[3] == 0.375f && s.vec3_values[4] == 0.5f);
        CHECK(s.vec4_index == std::vector<std::int32_t>{7});
        CHECK(s.vec4_values.size() == 4 && s.vec4_values[3] == 4.0f);
        CHECK(s.string_index == (std::vector<std::int32_t>{0, 10, 19}));
        CHECK(s.strings.size() == 3);
        if (s.strings.size() == 3) {
            CHECK(s.strings[0] == "Dust_big02.ptc");
            CHECK(s.strings[1].empty());
            CHECK(s.strings[2] == "Hit.wav");
        }
        const std::string* str0 = s.string_at_slot(0);
        const std::string* str10 = s.string_at_slot(10);
        const std::string* str19 = s.string_at_slot(19);
        CHECK(str0 != nullptr && *str0 == "Dust_big02.ptc");
        CHECK(str10 != nullptr && str10->empty());
        CHECK(str19 != nullptr && *str19 == "Hit.wav");
        CHECK(s.string_at_slot(3) == nullptr);
        CHECK(s.string_at_slot(12) == nullptr);
        CHECK(s.string_at_slot(-1) == nullptr);
        const auto v2 = s.vec2_at_slot(21);
        CHECK(v2.has_value() && (*v2)[0] == 1.5f && (*v2)[1] == -2.25f);
        CHECK(!s.vec2_at_slot(0).has_value());
        const auto v3a = s.vec3_at_slot(3);
        const auto v3b = s.vec3_at_slot(9);
        CHECK(v3a.has_value() && (*v3a)[0] == 1.0f && (*v3a)[2] == 3.0f);
        CHECK(v3b.has_value() && (*v3b)[0] == 0.375f && (*v3b)[1] == 0.5f && (*v3b)[2] == 1.0f);
        CHECK(!s.vec3_at_slot(21).has_value());
        const auto v4 = s.vec4_at_slot(7);
        CHECK(v4.has_value() && (*v4)[3] == 4.0f);
        CHECK(s.extra_byte == (version >= 6 ? 0x2A : -1));
        CHECK(act_has_magic(bytes));
        CHECK(is_valid_act(bytes));
    }

    // v6 extra byte is gated on action.act6 != 0 (not on version alone).
    {
        ActionSpec a;
        a.name = "NoExtra";
        a.act6 = 0;
        a.signals.push_back(make_particle_signal());
        const std::vector<std::uint8_t> bytes = build_act(6, {a});
        ActParseResult r = parse_act(bytes);
        CHECK(r.ok());
        if (r.ok()) {
            CHECK(r.act->actions.size() == 1 && r.act->actions[0].signals.size() == 1);
            CHECK(r.act->actions[0].signals[0].extra_byte == -1);
        }
        // act6 == 0 but a stray byte after the tables -> trailing bytes error.
        std::vector<std::uint8_t> with_extra = bytes;
        with_extra.push_back(0);
        CHECK(!parse_act(with_extra).ok());
        // v6 with act6 == 1 and its extra byte present parses; value 0 works too.
        a.act6 = 1;
        a.signals[0].extra = 0;
        const std::vector<std::uint8_t> bytes1 = build_act(6, {a});
        ActParseResult r1 = parse_act(bytes1);
        CHECK(r1.ok());
        if (r1.ok() && !r1.act->actions.empty() && !r1.act->actions[0].signals.empty()) {
            CHECK(r1.act->actions[0].signals[0].extra_byte == 0);
        }
        // Missing the extra byte -> truncated error.
        std::vector<std::uint8_t> missing = bytes1;
        missing.pop_back();
        CHECK(!parse_act(missing).ok());
    }

    // Signal 4 (SI_DAMAGE, 72 ints): first 64 from the data block, last 8 zero.
    {
        SignalSpec s;
        s.index = 4;
        s.set_int(0, 42);
        s.set_int(63, -7);
        ActionSpec a;
        a.name = "Hit";
        a.signals.push_back(s);
        const std::vector<std::uint8_t> bytes = build_act(5, {a});
        ActParseResult r = parse_act(bytes);
        CHECK(r.ok());
        if (r.ok() && !r.act->actions.empty() && !r.act->actions[0].signals.empty()) {
            const ActSignal& sig = r.act->actions[0].signals[0];
            CHECK(sig.data.size() == 72);
            CHECK(sig.data[0] == 42);
            CHECK(sig.data[63] == -7);
            bool tail_zero = true;
            for (std::size_t i = 64; i < sig.data.size(); ++i) {
                tail_zero = tail_zero && sig.data[i] == 0;
            }
            CHECK(tail_zero);
            CHECK(sig.raw_data[0] == 42 && sig.raw_data[1] == 0);
            CHECK(sig.extra_byte == -1);
        }
    }

    // Unknown signal index -> 64 ints, name "SIG_<n>".
    {
        SignalSpec s;
        s.index = 200;
        s.set_int(0, 5);
        s.set_int(63, 6);
        ActionSpec a;
        a.name = "Unknown";
        a.signals.push_back(s);
        ActParseResult r = parse_act(build_act(3, {a}));
        CHECK(r.ok());
        if (r.ok() && !r.act->actions.empty() && !r.act->actions[0].signals.empty()) {
            const ActSignal& sig = r.act->actions[0].signals[0];
            CHECK(sig.data.size() == 64);
            CHECK(sig.data[0] == 5 && sig.data[63] == 6);
            CHECK(sig.signal_name() == "SIG_200");
        }
    }

    // Zero-signal / zero-action files.
    {
        ActParseResult r = parse_act(build_act(5, {}));
        CHECK(r.ok());
        if (r.ok()) {
            CHECK(r.act->version == 5);
            CHECK(r.act->actions.empty());
        }
    }

    // LP string semantics: trailing NULs stripped, embedded NUL preserved, len 0 accepted.
    {
        ActionSpec a;
        a.name = std::string("AB\0CD", 5);
        a.link = "XYZ";
        a.next = "";
        const std::vector<std::uint8_t> base = build_act(1, {a});
        // Rebuild with explicit padded/embedded bytes for name/link/next.
        std::vector<std::uint8_t> bytes;
        put_magic(bytes);
        put_i32(bytes, 1);
        put_i32(bytes, 1);
        const std::string name_bytes("AB\0CD\0", 6);
        put_i32(bytes, 6);
        bytes.insert(bytes.end(), name_bytes.begin(), name_bytes.end());
        const std::string link_bytes("XYZ\0\0\0", 7);
        put_i32(bytes, 7);
        bytes.insert(bytes.end(), link_bytes.begin(), link_bytes.end());
        put_u32(bytes, 0);
        put_i32(bytes, 0); // next: len 0 -> ""
        put_u32(bytes, 0);
        put_u32(bytes, 0);
        put_i32(bytes, 0); // signal count
        ActParseResult r = parse_act(bytes);
        CHECK(r.ok());
        if (r.ok() && r.act->actions.size() == 1) {
            const ActAction& p = r.act->actions[0];
            CHECK(p.name.size() == 5);
            CHECK(p.name == std::string("AB\0CD", 5));
            CHECK(p.link_ani_name == "XYZ");
            CHECK(p.next_action_name.empty());
            // ActLibrary.norm strips NUL bytes, so "AB\0CD" becomes "abcd".
            CHECK(act_norm_key(p.name) == "abcd");
        }
        CHECK(base.size() != bytes.size());
    }

    // Data block is genuinely a raw 256-byte copy even when unused by the signal's int count
    // (signal 0 has int count 0 but still stores the block; here index 5 has 4 ints).
    {
        SignalSpec s;
        s.index = 5;
        s.set_int(0, 0x11223344);
        s.set_int(3, -1);
        s.set_int(60, 0x55667788); // beyond intCount(5)=4: present in raw_data, not in data[]
        ActionSpec a;
        a.name = "Raw";
        a.signals.push_back(s);
        ActParseResult r = parse_act(build_act(1, {a}));
        CHECK(r.ok());
        if (r.ok() && !r.act->actions.empty() && !r.act->actions[0].signals.empty()) {
            const ActSignal& sig = r.act->actions[0].signals[0];
            CHECK(sig.data.size() == 4);
            CHECK(sig.data[0] == 0x11223344);
            CHECK(sig.data[3] == -1);
            CHECK(sig.raw_data[60 * 4] == 0x88 && sig.raw_data[60 * 4 + 3] == 0x55);
        }
    }
}

// ---------------------------------------------------------------------------------------
// 3. Compound playlists + text rendering
// ---------------------------------------------------------------------------------------
void test_compound_and_text()
{
    section("3. compound text playlists + ActViewer text helpers");

    // CRLF / LF, whitespace lines, trailing empty lines.
    {
        const std::string text = "  Child_One.act \r\n\r\n\tChild_Two.act\r\n   \r\nChild_Three.act";
        ActParseResult r = parse_act(to_bytes(text));
        CHECK(r.ok());
        if (r.ok()) {
            const Act& act = *r.act;
            CHECK(act.is_compound());
            CHECK(act.actions.empty());
            CHECK(act.child_acts.size() == 5);
            if (act.child_acts.size() == 5) {
                CHECK(act.child_acts[0] == "  Child_One.act ");
                CHECK(act.child_acts[1].empty());
                CHECK(act.child_acts[2] == "\tChild_Two.act");
                CHECK(act.child_acts[3] == "   ");
                CHECK(act.child_acts[4] == "Child_Three.act");
            }
            const auto children = act.compound_children();
            CHECK(children.size() == 3);
            if (children.size() == 3) {
                CHECK(children[0] == "Child_One.act");
                CHECK(children[1] == "Child_Two.act");
                CHECK(children[2] == "Child_Three.act");
            }
            CHECK(build_act_text(act) ==
                  "Compound ACT playlist\n"
                  "Select a child .act file on the right to view its actions and music/ptc/eff references.\n\n"
                  "Child_One.act\nChild_Two.act\nChild_Three.act\n");
        }
    }

    // UTF-8 BOM + CRLF + trailing newline.
    {
        const std::string text = "\xEF\xBB\xBF" "Lencea_Basic.act\r\nLencea_Skill.act\r\n";
        ActParseResult r = parse_act(to_bytes(text));
        CHECK(r.ok());
        if (r.ok()) {
            const auto children = r.act->compound_children();
            CHECK(r.act->is_compound());
            CHECK(children.size() == 2);
            if (children.size() == 2) {
                CHECK(children[0] == "Lencea_Basic.act");
                CHECK(children[1] == "Lencea_Skill.act");
            }
        }
    }

    // Blank lines only / zero bytes / whitespace-only -> empty compound playlist.
    for (const char* text : {"", "\n", "\r\n", "\n\n\n", "   \r\n\t\n"}) {
        ActParseResult r = parse_act(to_bytes(text));
        CHECK(r.ok());
        if (r.ok()) {
            CHECK(r.act->is_compound());
            CHECK(r.act->compound_children().empty());
        }
    }
    {
        ActParseResult r = parse_act({});
        CHECK(r.ok() && r.act->is_compound() && r.act->compound_children().empty());
        CHECK(build_act_text(*r.act) ==
              "Compound ACT playlist\n"
              "Select a child .act file on the right to view its actions and music/ptc/eff references.\n\n");
    }

    // Short partial magic prefix (< 21 bytes) is treated as text, like the reference.
    {
        ActParseResult r = parse_act(to_bytes("Eternity Action Fil"));
        CHECK(r.ok() && r.act->is_compound());
        if (r.ok()) {
            const auto children = r.act->compound_children();
            CHECK(children.size() == 1 && children[0] == "Eternity Action Fil");
        }
    }

    // Text output + asset reference classification on a synthetic binary ACT.
    {
        SignalSpec part;
        part.index = 12;
        part.start = 10;
        part.end = 11;
        part.order = 3;
        part.extra = 0;
        // string table slots -> data[slot] -> strings[index]
        part.str_slots = {0, 10, 19, 5, 6, 8, 9, 11, 12, 13};
        part.strs = {"Dust_big02.ptc", "", "Hit.wav", "Skill_Name", "none", "fx.ui", "trail.eff", "bar.ptc.",
                     "12.34", "42"};
        part.set_int(0, 0);
        part.set_int(10, 1);
        part.set_int(19, 2);
        part.set_int(5, 3);
        part.set_int(6, 4);
        part.set_int(8, 5);
        part.set_int(9, 6);
        part.set_int(11, 7);
        part.set_int(12, 8);
        part.set_int(13, 9);

        SignalSpec dmg;
        dmg.index = 4;
        dmg.start = 20;
        dmg.end = 21;
        dmg.set_int(0, 1);

        ActionSpec a;
        a.name = "Atk";
        a.link = "Hero_Atk";
        a.length = 50;
        a.next = "Idle";
        a.blend = 2;
        a.next_frame = 7;
        a.act2 = 1;
        a.act3 = 2;
        a.act4 = 0;
        a.act5 = 5;
        a.act6 = 1;
        a.signals = {part, dmg};

        const std::vector<std::uint8_t> bytes = build_act(6, {a});
        ActParseResult r = parse_act(bytes);
        CHECK(r.ok());
        if (!r.ok()) {
            std::printf("  text-test parse error: %s\n", r.error.c_str());
            return;
        }
        const Act& act = *r.act;
        const ActAssetRefs refs = ActLibrary::refs(act.actions[0]);
        CHECK(refs.total_signals == 2);
        CHECK(refs.damage_signals == 1);
        CHECK(refs.particles.size() == 2);
        CHECK(refs.particles.count("Dust_big02.ptc") == 1);
        CHECK(refs.particles.count("bar.ptc.") == 1); // trailing dot kept in the name, ext still parsed
        CHECK(refs.music.size() == 1 && refs.music.count("Hit.wav") == 1);
        CHECK(refs.effects.size() == 1 && refs.effects.count("trail.eff") == 1);
        CHECK(refs.other_assets.size() == 1 && refs.other_assets.count("fx.ui") == 1);
        CHECK(refs.decals.empty());
        CHECK(refs.actions.empty());
        CHECK(refs.meshes.empty());
        CHECK(refs.other_strings.size() == 1 && refs.other_strings.count("Skill_Name") == 1);
        CHECK(refs.assets.size() == 5);
        CHECK(refs.assets == (std::set<std::string>{"Dust_big02.ptc", "Hit.wav", "bar.ptc.", "fx.ui", "trail.eff"}));

        const ActAssetRefs collected = ActLibrary::collect_refs(act);
        CHECK(collected.assets == refs.assets);
        CHECK(collected.total_signals == 2);
        CHECK(collected.damage_signals == 1);

        const std::string text = build_act_text(act);
        const auto has = [&text](const std::string& needle) {
            const bool ok = text.find(needle) != std::string::npos;
            if (!ok) {
                std::printf("  missing text: [%s]\n", needle.c_str());
            }
            return ok;
        };
        CHECK(!text.empty() && text.back() == '\n');
        CHECK(has("======================================================\nHEADER\n"));
        CHECK(has("magic: Eternity Action File\nversion: 6\nactions: 1\n"));
        CHECK(has("all with extension (5): Dust_big02.ptc, Hit.wav, bar.ptc., fx.ui, trail.eff\n"));
        CHECK(has("music (1): Hit.wav\n"));
        CHECK(has("particles (2): Dust_big02.ptc, bar.ptc.\n"));
        CHECK(has("effects (1): trail.eff\n"));
        CHECK(has("dds/decals (0): \n"));
        CHECK(has("act/actions (0): \n"));
        CHECK(has("mesh/ani/cam (0): \n"));
        CHECK(has("other assets (1): fx.ui\n"));
        CHECK(has("ACTIONS (1)\n"));
        CHECK(has("[  0] \"Atk\"\n"));
        CHECK(has("      linkAni: \"Hero_Atk\"\n"));
        CHECK(has("      length: 50  nextAction: \"Idle\"  blendFrame: 2  nextActionFrame: 7\n"));
        CHECK(has("      settings: act2=1 act3=2 act4=0 act5=5 act6=1\n"));
        CHECK(has("      signals: 2\n"));
        CHECK(has("        [ 0] SIG 12 (SI_PARTICLE) frames 10..11 order 3\n"));
        CHECK(has("             data[28]: 0, 0, 0, 0, 0, 3, 4, 0, 5, 6, 1, 7, 8, 9, 0, 0, ...\n"));
        CHECK(has("             strings:\n"));
        CHECK(has("               slot 0 -> [0] \"Dust_big02.ptc\"\n"));
        CHECK(has("               slot 10 -> [1] \"\"\n"));
        CHECK(has("               slot 19 -> [2] \"Hit.wav\"\n"));
        CHECK(has("               slot 13 -> [9] \"42\"\n"));
        CHECK(has("             extraByte: 0\n"));
        CHECK(has("        [ 1] SIG 4 (SI_DAMAGE) frames 20..21 order 0\n"));
        CHECK(has("             data[72]: 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, ...\n"));
    }

    // Vector table formatting (%.4g) and out-of-range table index rendering.
    {
        SignalSpec s;
        s.index = 30;
        s.vec2_slots = {1};
        s.vec2_vals = {0.375f, -0.0f};
        s.vec3_slots = {2, 4};
        s.vec3_vals = {1.0f, 21.065239f, 1.0e-5f, 9.0f, 9.0f, 9.0f};
        s.vec4_slots = {3};
        s.vec4_vals = {1.0f, 2.0f, 3.0f, 4.0f};
        s.set_int(1, 0);
        s.set_int(2, 0);
        s.set_int(3, 0);
        s.set_int(4, 5); // out of range for a 1-entry vec3 table
        ActionSpec a;
        a.name = "Vec";
        a.signals = {s};
        ActParseResult r = parse_act(build_act(1, {a}));
        CHECK(r.ok());
        if (r.ok()) {
            const std::string text = build_act_text(*r.act);
            const auto has = [&text](const char* needle) {
                if (text.find(needle) == std::string::npos) {
                    std::printf("  missing vec text: [%s]\n", needle);
                    return false;
                }
                return true;
            };
            CHECK(has("             vec2:\n               slot 1 -> [0] (0.3750, -0.000)\n"));
            CHECK(has("             vec3:\n               slot 2 -> [0] (1.000, 21.07, 1.000e-05)\n"));
            CHECK(has("               slot 4 -> [5] ()\n"));
            CHECK(has("             vec4:\n               slot 3 -> [0] (1.000, 2.000, 3.000, 4.000)\n"));
            CHECK(text.find("extraByte") == std::string::npos);
        }
    }
}

// ---------------------------------------------------------------------------------------
// 4. Malformed / truncated input
// ---------------------------------------------------------------------------------------
void test_malformed()
{
    section("4. malformed / truncated input rejection");

    const auto expect_error = [](const std::vector<std::uint8_t>& bytes, const char* needle, const char* label) {
        ActParseResult r;
        bool threw = false;
        try {
            r = parse_act(bytes);
        } catch (...) {
            threw = true;
        }
        const bool ok = !threw && !r.act.has_value() && !r.error.empty() &&
                        (needle == nullptr || r.error.find(needle) != std::string::npos);
        if (!ok) {
            std::printf("  expected error [%s] for %s, got: %s%s\n", needle ? needle : "*", label,
                        threw ? "<exception>" : (r.act ? "<parsed ok>" : ""), threw ? "" : r.error.c_str());
        }
        CHECK(ok);
    };

    // Valid v6 reference file for truncation tests.
    ActionSpec a;
    a.name = "Atk";
    a.link = "Hero_Atk";
    a.length = 10;
    a.next = "Idle";
    a.act2 = 1;
    a.act6 = 1;
    a.signals = {make_particle_signal()};
    const std::vector<std::uint8_t> good = build_act(6, {a});
    CHECK(parse_act(good).ok());

    // Every truncation that keeps the full 21-byte magic must fail.
    int trunc_failures = 0;
    for (std::size_t cut = ACT_MAGIC.size(); cut < good.size(); ++cut) {
        const std::vector<std::uint8_t> bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut));
        if (parse_act(bytes).ok()) {
            ++trunc_failures;
            if (trunc_failures <= 3) {
                std::printf("  truncation at %zu/%zu unexpectedly parsed\n", cut, good.size());
            }
        }
    }
    CHECK(trunc_failures == 0);
    // Truncations before the full magic fall back to compound text (reference semantics).
    for (std::size_t cut = 0; cut < ACT_MAGIC.size(); ++cut) {
        const std::vector<std::uint8_t> bytes(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(cut));
        const ActParseResult r = parse_act(bytes);
        CHECK(r.ok() && r.act->is_compound());
    }

    // Trailing bytes after the last action.
    {
        std::vector<std::uint8_t> bad = good;
        bad.push_back(0);
        expect_error(bad, "trailing", "one trailing byte");
        bad = good;
        bad.push_back(0xFF);
        bad.push_back(0xFF);
        expect_error(bad, "trailing", "two trailing bytes");
    }

    // Header / version / action count.
    // (build_raw_signal_act with action_count == 0 writes a header-only file -> valid.)
    {
        ActParseResult r = parse_act(build_raw_signal_act(1, 0, 0, 0, {}, {}, true, 0));
        CHECK(r.ok() && r.act->actions.empty());
    }
    expect_error(build_raw_signal_act(1, 0, 0, 0, {}, {}, true, -1), "negative action count", "negative actionCount");
    expect_error(build_raw_signal_act(1, 0, 0, 0, {}, {}, true, 0x7FFFFFFF), "truncated", "huge actionCount");
    expect_error(build_raw_signal_act(0, 0, 0, 0, {}, {}, true, 0), "version 0", "version 0");
    expect_error(build_raw_signal_act(7, 0, 0, 0, {}, {}, true, 0), "version 7", "version 7");
    expect_error(build_raw_signal_act(-1, 0, 0, 0, {}, {}, true, 0), "version -1", "version -1");
    {
        std::vector<std::uint8_t> bad(good.begin(), good.begin() + 39);
        expect_error(bad, "header", "truncated 39-byte header");
        std::vector<std::uint8_t> hdr(good.begin(), good.begin() + 40);
        expect_error(hdr, "truncated", "header only with actionCount 1");
    }

    // Action / signal counts.
    expect_error(build_raw_signal_act(1, 0, -5, 0, {}, {}), "negative signal count", "negative signal count");
    expect_error(build_raw_signal_act(1, 0, 0x7FFFFFFF, 0, {}, {}), "truncated", "huge signal count");
    expect_error(build_raw_signal_act(6, 1, 0x7FFFFFFF, 0, {}, {}, false), "truncated", "huge signal count v6");
    // (A huge count with no body is rejected on the first truncated element, not by allocating.)
    // Action truncated before signal count.
    {
        std::vector<std::uint8_t> bad;
        put_magic(bad);
        put_i32(bad, 1);
        put_i32(bad, 1);
        put_lp(bad, "A");
        expect_error(bad, "truncated", "action truncated after name");
    }
    // Negative LP string lengths / overlong LP strings.
    {
        std::vector<std::uint8_t> bad;
        put_magic(bad);
        put_i32(bad, 1);
        put_i32(bad, 1);
        put_i32(bad, -1);
        expect_error(bad, "negative LP string length", "negative action name length");
    }
    {
        std::vector<std::uint8_t> bad;
        put_magic(bad);
        put_i32(bad, 1);
        put_i32(bad, 1);
        put_i32(bad, 1000);
        bad.insert(bad.end(), {'a', 'b', 0});
        expect_error(bad, "exceeds remaining", "overlong action name LP string");
    }
    {
        // LP string whose length is valid but swallows subsequent action fields -> later truncation.
        std::vector<std::uint8_t> bad;
        put_magic(bad);
        put_i32(bad, 1);
        put_i32(bad, 1);
        put_i32(bad, 8);
        bad.insert(bad.end(), {'A', 0, 0, 0, 0, 0, 0, 0});
        expect_error(bad, "truncated", "action fields swallowed by LP string");
    }

    // Signal-level malformed tables (v1 single signal, 256-byte zero data block).
    const std::vector<std::uint8_t> zeros256(256, 0);
    const auto with_tail = [&](std::vector<std::uint8_t> tail, const char* needle, const char* label) {
        expect_error(build_raw_signal_act(1, 0, 1, 12, zeros256, tail), needle, label);
    };
    with_tail({}, "truncated", "missing vec2 count");
    with_tail(i32s({-1}), "negative vec2", "negative vec2 count");
    with_tail(i32s({0x7fffffff}), "vec2 table count", "huge vec2 count");
    with_tail(i32s({0, -2}), "negative vec3", "negative vec3 count");
    with_tail(i32s({0, 1000000}), "vec3 table count", "huge vec3 count");
    with_tail(i32s({0, 0, -1}), "negative vec4", "negative vec4 count");
    with_tail(i32s({0, 0, 1000000}), "vec4 table count", "huge vec4 count");
    with_tail(i32s({0, 0, 0, -3}), "negative string table", "negative string count");
    with_tail(i32s({0, 0, 0, 0x7fffffff}), "string table count", "huge string count");
    with_tail(i32s({0, 0, 0, 1}), "string table count", "string count without slot indices");
    with_tail(i32s({0, 0, 0, 1, 0}), "string table count", "string count with slot but no LP bytes");
    with_tail(append_bytes(i32s({0, 0, 0, 1, 0, 5}), "ab"), "LP string length", "truncated string table LP");
    with_tail(i32s({0, 0, 0, 1, 0, -1}), "negative LP string length", "negative string table LP length");
    {
        // vec2 count 1, slot 0, no float values -> count check fires before reading.
        with_tail(i32s({1, 0}), "vec2 table count", "vec2 table values missing");
        // vec2 count 1, slot 0, only one float -> truncated while reading values.
        std::vector<std::uint8_t> tail = i32s({1, 0});
        put_f32(tail, 1.0f);
        with_tail(tail, "vec2 table count", "vec2 table second float missing");
        // Proper vec2 table then missing vec3 count -> truncated.
        tail = i32s({1, 0});
        put_f32(tail, 1.0f);
        put_f32(tail, 2.0f);
        with_tail(tail, "truncated", "missing vec3 count after valid vec2 table");
        // vec3 table with one slot but only 2 of 3 floats.
        tail = i32s({0, 1, 0});
        put_f32(tail, 1.0f);
        put_f32(tail, 2.0f);
        with_tail(tail, "vec3 table count", "vec3 table third float missing");
    }


    // v6 extra byte / extra byte gating.
    {
        // act6 = 1, extra byte absent
        expect_error(build_raw_signal_act(6, 1, 1, 12, zeros256, empty_signal_tail(), false), "truncated",
                     "v6 missing extra byte");
        // act6 = 0 with a stray byte after the tables -> trailing bytes
        std::vector<std::uint8_t> stray = build_raw_signal_act(6, 0, 1, 12, zeros256, empty_signal_tail(), false);
        stray.push_back(0);
        expect_error(stray, "trailing", "v6 act6=0 stray byte");
        // act6 = 0 without extra byte is valid and extra_byte == -1
        const std::vector<std::uint8_t> ok_bytes =
            build_raw_signal_act(6, 0, 1, 12, zeros256, empty_signal_tail(), false);
        const ActParseResult r = parse_act(ok_bytes);
        CHECK(r.ok());
        if (r.ok() && !r.act->actions.empty() && !r.act->actions[0].signals.empty()) {
            CHECK(r.act->actions[0].act6 == 0);
            CHECK(r.act->actions[0].signals[0].extra_byte == -1);
        }
        // act6 = 0x100? act6 is a single byte: only 0 vs nonzero matters.
        const std::vector<std::uint8_t> ok128 =
            build_raw_signal_act(6, 0x80, 1, 12, zeros256, empty_signal_tail(), true);
        const ActParseResult r128 = parse_act(ok128);
        CHECK(r128.ok());
        if (r128.ok() && !r128.act->actions.empty() && !r128.act->actions[0].signals.empty()) {
            CHECK(r128.act->actions[0].act6 == 0x80);
            CHECK(r128.act->actions[0].signals[0].extra_byte == 0x5A);
        }
    }

    // Truncated signal data block.
    {
        expect_error(build_raw_signal_act(1, 0, 1, 12, std::vector<std::uint8_t>(100, 0), empty_signal_tail()),
                     "truncated signal data block", "100-byte data block");
        expect_error(build_raw_signal_act(1, 0, 1, 12, {}, empty_signal_tail()), "truncated signal data block",
                     "missing data block");
    }

    // data_float / string_at_slot / vec helpers never read out of bounds on malformed slot ids.
    {
        SignalSpec s;
        s.index = 12;
        s.str_slots = {0, 10, 19};
        s.strs = {"only.ptc", "", "second.wav"};
        s.set_int(0, 99);  // out of range -> no string
        s.set_int(10, -1); // negative -> no string
        s.set_int(19, 1);  // valid
        s.vec3_slots = {3};
        s.vec3_vals = {1.0f, 2.0f, 3.0f};
        s.set_int(3, 7); // out of range
        s.vec2_slots = {21};
        s.vec2_vals = {5.0f, 6.0f};
        // data[21] left at 0 -> valid
        ActionSpec act;
        act.name = "Bounds";
        act.signals = {s};
        const ActParseResult r = parse_act(build_act(5, {act}));
        CHECK(r.ok());
        if (r.ok() && !r.act->actions.empty() && !r.act->actions[0].signals.empty()) {
            const ActSignal& sig = r.act->actions[0].signals[0];
            CHECK(sig.string_at_slot(0) == nullptr);
            CHECK(sig.string_at_slot(10) == nullptr);
            CHECK(sig.string_at_slot(19) != nullptr && *sig.string_at_slot(19) == "");
            CHECK(!sig.vec3_at_slot(3).has_value());
            const auto v2 = sig.vec2_at_slot(21);
            CHECK(v2.has_value() && (*v2)[0] == 5.0f && (*v2)[1] == 6.0f);
            const ActAssetRefs refs = ActLibrary::refs(r.act->actions[0]);
            CHECK(refs.assets.empty());
        }
    }
}

// ---------------------------------------------------------------------------------------
// 5. ActLibrary with in-memory provider
// ---------------------------------------------------------------------------------------
void test_library_synthetic()
{
    section("5. ActLibrary (in-memory provider): compound recursion, matching, errors");

    std::map<std::string, std::vector<std::uint8_t>> files;
    std::vector<std::string> requested;
    auto provider = [&](const std::string& name) -> std::optional<std::vector<std::uint8_t>> {
        requested.push_back(name);
        const auto it = files.find(to_lower(trim_view(name)));
        if (it == files.end()) {
            return std::nullopt;
        }
        return it->second;
    };

    // A.act (v5): linkAniName matching, action-name fallback, refs.
    {
        ActionSpec idle;
        idle.name = "Idle";
        idle.link = "Hero_Idle";
        idle.next = "Attack";
        idle.length = 10;
        idle.act5 = 3;
        SignalSpec part;
        part.index = 12;
        part.str_slots = {0};
        part.strs = {"Dust.ptc"};
        part.set_int(0, 0);
        SignalSpec dmg;
        dmg.index = 4;
        idle.signals = {part, dmg};

        ActionSpec attack;
        attack.name = "Attack";
        attack.link = "Hero_Attack";
        attack.next = "Idle";

        ActionSpec fallback;
        fallback.name = "Special_Action";
        fallback.link = "";

        files["a.act"] = build_act(5, {idle, attack, fallback});
    }
    // B.act (v6, act6=1): duplicate linkAniName (case/whitespace-insensitive).
    {
        ActionSpec attack2;
        attack2.name = "Attack2";
        attack2.link = " hero_attack ";
        SignalSpec s;
        s.index = 12;
        s.str_slots = {0};
        s.strs = {"Hit.wav"};
        s.set_int(0, 0);
        attack2.signals = {s};
        attack2.act6 = 1;

        ActionSpec other;
        other.name = "Other";
        other.link = "B.A";
        other.act6 = 1;
        files["b.act"] = build_act(6, {attack2, other});
    }
    // C.act (v1) loaded through cycle.act
    {
        ActionSpec c;
        c.name = "CycleAction";
        c.link = "Hero_Cycle";
        files["c.act"] = build_act(1, {c});
    }
    // D.act (v2)
    {
        ActionSpec d;
        d.name = "Special_D";
        files["d.act"] = build_act(2, {d});
    }
    files["empty.act"] = {};
    files["cycle.act"] = to_bytes("hero.act\nC.act\n");
    // Binary magic with unsupported version -> parse error, loading continues.
    {
        std::vector<std::uint8_t> broken;
        put_magic(broken);
        put_i32(broken, 9);
        put_i32(broken, 0);
        files["broken.act"] = std::move(broken);
    }
    files["hero.act"] = to_bytes("  A.act  \r\n\r\nB.act\nmissing.act\nempty.act\ncycle.act\nbroken.act\nD.act\n");

    ActLibrary lib = ActLibrary::load("  hero  ", "resource\\char\\player\\hero", provider);
    CHECK(lib.errors().size() == 1);
    if (lib.errors().size() == 1) {
        CHECK(lib.errors()[0].find("broken.act") != std::string::npos);
        CHECK(lib.errors()[0].find("version 9") != std::string::npos);
    } else {
        for (const auto& e : lib.errors()) {
            std::printf("  unexpected library error: %s\n", e.c_str());
        }
    }
    CHECK(lib.loaded_files().size() == 4);
    if (lib.loaded_files().size() == 4) {
        CHECK(lib.loaded_files()[0] == "A.act");
        CHECK(lib.loaded_files()[1] == "B.act");
        CHECK(lib.loaded_files()[2] == "C.act");
        CHECK(lib.loaded_files()[3] == "D.act");
    } else {
        for (const auto& f : lib.loaded_files()) {
            std::printf("  loaded: %s\n", f.c_str());
        }
    }
    CHECK(lib.action_count() == 7);
    CHECK(lib.acts().size() == 4);
    if (!lib.empty()) {
        CHECK(lib.acts()[0].version == 5);
        CHECK(lib.acts()[0].actions[0].act5 == 3);
        CHECK(lib.acts()[0].actions[0].link_ani_name == "Hero_Idle");
    }

    // Provider request log: root then trimmed children (whitespace not passed through).
    CHECK(!requested.empty() && requested[0] == "hero.act");
    CHECK(std::find(requested.begin(), requested.end(), "A.act") != requested.end());
    CHECK(std::find(requested.begin(), requested.end(), "B.act") != requested.end());
    CHECK(std::find(requested.begin(), requested.end(), "  A.act  ") == requested.end());
    CHECK(std::find(requested.begin(), requested.end(), "missing.act") != requested.end());
    CHECK(std::find(requested.begin(), requested.end(), "empty.act") != requested.end());
    // The root is requested once, and cycle.act's "hero.act" line reaches the provider again
    // before the seen-set check in load_act_bytes skips it (same order as ActLibrary).
    CHECK(std::count(requested.begin(), requested.end(), "hero.act") == 2);

    // find_actions: linkAniName (case-insensitive, trimmed, NUL-stripped).
    {
        const auto r = lib.find_actions("Hero_Idle");
        CHECK(r.size() == 1 && r[0]->name == "Idle");
    }
    {
        const auto r = lib.find_actions("  hero_idle \t");
        CHECK(r.size() == 1 && r[0]->name == "Idle");
    }
    {
        const auto r = lib.find_actions(std::string_view("he\0ro_idle", 10));
        CHECK(r.size() == 1 && r[0]->name == "Idle");
    }
    {
        const auto r = lib.find_actions("HERO_ATTACK");
        CHECK(r.size() == 2);
        if (r.size() == 2) {
            CHECK(r[0]->name == "Attack");
            CHECK(r[1]->name == "Attack2");
        }
    }
    {
        const auto r = lib.find_actions("special_action"); // action-name fallback
        CHECK(r.size() == 1 && r[0]->name == "Special_Action");
    }
    {
        const auto r = lib.find_actions("special_d"); // action-name fallback (D.act binary)
        CHECK(r.size() == 1 && r[0]->name == "Special_D");
    }
    {
        const auto r = lib.find_actions("b.a");
        CHECK(r.size() == 1 && r[0]->name == "Other");
    }
    {
        const auto r = lib.find_actions("cycleaction"); // loaded through nested compound
        CHECK(r.size() == 1 && r[0]->name == "CycleAction");
    }
    CHECK(lib.find_actions("nope").empty());
    CHECK(lib.find_actions("").empty());
    CHECK(lib.find_actions("   ").empty());

    // refs on a library action.
    {
        const auto r = lib.find_actions("hero_idle");
        CHECK(r.size() == 1);
        if (r.size() == 1) {
            const ActAssetRefs refs = ActLibrary::refs(*r[0]);
            CHECK(refs.total_signals == 2);
            CHECK(refs.damage_signals == 1);
            CHECK(refs.particles.size() == 1 && refs.particles.count("Dust.ptc") == 1);
            CHECK(refs.assets.size() == 1);
        }
    }

    // Depth limit: leaf at depth 8 loads; leaf at depth 9 is skipped.
    {
        const auto build_chain = [&files](int links) {
            for (int i = 0; i < links; ++i) {
                files["chain" + std::to_string(i) + ".act"] =
                    to_bytes("chain" + std::to_string(i + 1) + ".act\n");
            }
            ActionSpec leaf;
            leaf.name = "Leaf";
            files["chain" + std::to_string(links) + ".act"] = build_act(1, {leaf});
        };
        build_chain(8);
        requested.clear();
        ActLibrary deep8 = ActLibrary::load("chain0", "", provider);
        CHECK(deep8.errors().empty());
        CHECK(deep8.loaded_files().size() == 1);
        CHECK(deep8.action_count() == 1);
        if (deep8.action_count() == 1) {
            CHECK(deep8.actions()[0]->name == "Leaf");
        }

        build_chain(9);
        requested.clear();
        ActLibrary deep9 = ActLibrary::load("chain0", "", provider);
        CHECK(deep9.errors().empty());
        CHECK(deep9.loaded_files().empty());
        CHECK(deep9.action_count() == 0);
        CHECK(deep9.find_actions("Leaf").empty());
    }

    // Missing root / empty root / empty base name -> empty library, no provider call for empty name.
    {
        requested.clear();
        ActLibrary missing = ActLibrary::load("does_not_exist", "", provider);
        CHECK(missing.empty() && missing.loaded_files().empty() && missing.errors().empty());
        CHECK(requested.size() == 1 && requested[0] == "does_not_exist.act");

        requested.clear();
        ActLibrary empty = ActLibrary::load("empty", "", provider);
        CHECK(empty.empty() && empty.loaded_files().empty() && empty.errors().empty());

        requested.clear();
        ActLibrary blank = ActLibrary::load("   ", "", provider);
        CHECK(blank.empty() && requested.empty());
    }

    // Root that is itself a binary ACT (non-compound) and a provider returning nothing for children.
    {
        requested.clear();
        ActLibrary single = ActLibrary::load("a", "", provider);
        CHECK(single.errors().empty());
        CHECK(single.loaded_files().size() == 1 && single.loaded_files()[0] == "a.act");
        CHECK(single.action_count() == 3);

        // load_from_bytes with a compound root: children still resolved via provider.
        requested.clear();
        ActLibrary from_bytes = ActLibrary::load_from_bytes("virtual.act", to_bytes("C.act\nD.act\n"), "", provider);
        CHECK(from_bytes.errors().empty());
        CHECK(from_bytes.loaded_files().size() == 2);
        CHECK(from_bytes.action_count() == 2);
        CHECK(from_bytes.find_actions("Hero_Cycle").size() == 1);
    }
}

// ---------------------------------------------------------------------------------------
// 6. Corpus directory scan
// ---------------------------------------------------------------------------------------
void test_corpus_directory()
{
    section("6. corpus directory J:\\Temp\\opencode\\dn_fixtures\\acts");

    const fs::path dir = "J:\\Temp\\opencode\\dn_fixtures\\acts";
    if (!fs::exists(dir) || !fs::is_directory(dir)) {
        std::printf("SKIP: %s not found\n", dir.string().c_str());
        return;
    }

    struct FileInfo {
        std::uint64_t size = 0;
        int version = 0;
        std::size_t actions = 0;
        std::size_t signals = 0;
        std::string first_action;
    };
    std::map<std::string, FileInfo> parsed;

    // Note: one corpus file name is non-ASCII (contains U+FFFD / a CJK char); libc++'s
    // path::string() throws on it in the ANSI code page, so use UTF-8 (u8string) names.
    const auto path_utf8 = [](const fs::path& p) {
        const std::u8string u = p.u8string();
        return std::string(u.begin(), u.end());
    };
    std::vector<std::pair<std::string, fs::path>> files_list;
    for (const fs::directory_entry& entry : fs::directory_iterator(dir)) {
        if (!entry.is_regular_file()) {
            continue;
        }
        const std::string name = path_utf8(entry.path().filename());
        if (name.size() >= 4 && to_lower(name.substr(name.size() - 4)) == ".act") {
            files_list.emplace_back(name, entry.path());
        }
    }
    std::sort(files_list.begin(), files_list.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });

    const auto t0 = std::chrono::steady_clock::now();
    std::uint64_t total_bytes = 0;
    std::uint64_t total_actions = 0;
    std::uint64_t total_signals = 0;
    int binaries = 0;
    int compounds = 0;
    int zero_bytes = 0;
    int errors = 0;
    std::map<int, int> version_files;
    std::map<int, std::uint64_t> version_actions;
    std::vector<std::string> error_samples;

    for (const auto& file_entry : files_list) {
        const std::string& name = file_entry.first;
        const fs::path& p = file_entry.second;
        std::vector<std::uint8_t> bytes;
        if (!read_file(p, bytes)) {
            ++errors;
            if (error_samples.size() < 10) {
                error_samples.push_back(name + ": read failed");
            }
            continue;
        }
        total_bytes += bytes.size();
        ActParseResult r = parse_act(bytes);
        if (!r.ok()) {
            ++errors;
            if (error_samples.size() < 10) {
                error_samples.push_back(name + ": " + r.error);
            }
            continue;
        }
        if (r.act->is_compound()) {
            if (bytes.empty()) {
                ++zero_bytes;
            } else {
                ++compounds;
            }
            continue;
        }
        ++binaries;
        ++version_files[r.act->version];
        version_actions[r.act->version] += r.act->actions.size();
        std::size_t sigs = 0;
        for (const ActAction& a : r.act->actions) {
            sigs += a.signals.size();
        }
        total_actions += r.act->actions.size();
        total_signals += sigs;
        FileInfo info;
        info.size = bytes.size();
        info.version = r.act->version;
        info.actions = r.act->actions.size();
        info.signals = sigs;
        info.first_action = r.act->actions.empty() ? std::string() : r.act->actions[0].name;
        parsed.emplace(name, std::move(info));
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(t1 - t0).count();

    std::printf("files=%zu binaries=%d compounds=%d zero_byte=%d errors=%d bytes=%llu\n", files_list.size(),
                binaries, compounds, zero_bytes, errors, static_cast<unsigned long long>(total_bytes));
    std::printf("actions=%llu signals=%llu (%.2f s, %.1f MB/s)\n", static_cast<unsigned long long>(total_actions),
                static_cast<unsigned long long>(total_signals), seconds,
                seconds > 0.0 ? static_cast<double>(total_bytes) / 1.0e6 / seconds : 0.0);
    std::printf("versions:");
    for (const auto& kv : version_files) {
        std::printf(" v%d=%d/%llu actions", kv.first, kv.second,
                    static_cast<unsigned long long>(version_actions[kv.first]));
    }
    std::printf("\n");
    for (const std::string& e : error_samples) {
        std::printf("  ERROR %s\n", e.c_str());
    }

    // Corpus totals (parser consumed all bytes of all 18,232 files).
    CHECK(files_list.size() == 18232);
    CHECK(binaries == 18232);
    CHECK(compounds == 0);
    CHECK(zero_bytes == 0);
    CHECK(errors == 0);
    CHECK(total_actions == 278721);
    CHECK(total_signals == 4344662);
    CHECK(version_files[1] == 3603);
    CHECK(version_files[2] == 2126);
    CHECK(version_files[3] == 963);
    CHECK(version_files[4] == 33);
    CHECK(version_files[5] == 6126);
    CHECK(version_files[6] == 5381);
    CHECK(version_files.size() == 6);

    // Cross-check every file against act_scan's _index.tsv (path, byte length, version, actions).
    {
        const fs::path index_path = dir / "_index.tsv";
        std::ifstream f(index_path);
        CHECK(static_cast<bool>(f));
        std::string line;
        int index_lines = 0;
        int mismatches = 0;
        int missing = 0;
        std::uint64_t index_actions = 0;
        std::map<int, int> index_versions;
        while (std::getline(f, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (line.empty()) {
                continue;
            }
            ++index_lines;
            // path \t size \t version \t actions
            const std::size_t t1p = line.find('\t');
            const std::size_t t2p = t1p == std::string::npos ? std::string::npos : line.find('\t', t1p + 1);
            const std::size_t t3p = t2p == std::string::npos ? std::string::npos : line.find('\t', t2p + 1);
            if (t3p == std::string::npos) {
                ++mismatches;
                continue;
            }
            const std::string rel_path = line.substr(0, t1p);
            const std::uint64_t exp_size = std::stoull(line.substr(t1p + 1, t2p - t1p - 1));
            const int exp_ver = std::stoi(line.substr(t2p + 1, t3p - t2p - 1));
            const std::size_t exp_actions = static_cast<std::size_t>(std::stoull(line.substr(t3p + 1)));
            index_actions += exp_actions;
            ++index_versions[exp_ver];
            std::string fname = rel_path;
            for (char& c : fname) {
                if (c == '\\' || c == '/') {
                    c = '_';
                }
            }
            const auto it = parsed.find(fname);
            if (it == parsed.end()) {
                ++missing;
                if (missing <= 5) {
                    std::printf("  index file missing from parsed set: %s -> %s\n", rel_path.c_str(), fname.c_str());
                }
                continue;
            }
            const FileInfo& info = it->second;
            if (info.size != exp_size || info.version != exp_ver || info.actions != exp_actions) {
                ++mismatches;
                if (mismatches <= 5) {
                    std::printf("  index mismatch %s: parsed size=%llu v%d a%zu vs index size=%llu v%d a%zu\n",
                                fname.c_str(), static_cast<unsigned long long>(info.size), info.version, info.actions,
                                static_cast<unsigned long long>(exp_size), exp_ver, exp_actions);
                }
            }
        }
        std::printf("_index.tsv cross-check: lines=%d index_actions=%llu missing=%d mismatches=%d\n", index_lines,
                    static_cast<unsigned long long>(index_actions), missing, mismatches);
        CHECK(index_lines == 18232);
        CHECK(index_actions == 278721);
        CHECK(missing == 0);
        CHECK(mismatches == 0);
    }

    // Spot-check large / known files (reference numbers from the independent Python parser
    // act_scan/actparse.py, which also verified end == len).
    struct Spot {
        const char* file;
        std::uint64_t size;
        int version;
        std::size_t actions;
        std::size_t signals;
        const char* first_action;
    };
    const Spot spots[] = {
        {"resource_char_monster_emperor_emperor.act", 6500083, 5, 439, 18208, "Stand"},
        {"resource_char_monster_frozen_dragon_frozen_dragon.act", 5266917, 5, 344, 14385, "Stand"},
        {"resource_char_player_warrior_warrior_skill_2st_mysticknight.act", 1887279, 6, 96, 5267, "Skill_MysticLink"},
        {"resource_char_player_archer_archer_skill.act", 772881, 6, 65, 2268, "Attack_SideKick"},
        {"resource_weapon_gigantes_maha_missile.act", 11435, 5, 4, 31, "Hit"},
    };
    for (const Spot& s : spots) {
        const auto it = parsed.find(s.file);
        CHECK(it != parsed.end());
        if (it == parsed.end()) {
            std::printf("  spot file missing: %s\n", s.file);
            continue;
        }
        const FileInfo& info = it->second;
        std::printf("spot %s: size=%llu v%d actions=%zu signals=%zu first=%s\n", s.file,
                    static_cast<unsigned long long>(info.size), info.version, info.actions, info.signals,
                    info.first_action.c_str());
        CHECK(info.size == s.size);
        CHECK(info.version == s.version);
        CHECK(info.actions == s.actions);
        CHECK(info.signals == s.signals);
        CHECK(info.first_action == s.first_action);
    }
}

// ---------------------------------------------------------------------------------------
// 7. Client PAKs: .act scan + ActLibrary compound playlist + asset references
// ---------------------------------------------------------------------------------------
struct PakCandidate {
    const pak::PakFile* pak = nullptr;
    const pak::Entry* entry = nullptr;
    std::string dir;
};

// Mirror of ViewerUtils.FileIndex + rankAssetRefs + findAssetBytes over the loaded PAKs.
class PakAssetIndex {
public:
    explicit PakAssetIndex(const std::vector<pak::PakFile>& paks)
    {
        for (const pak::PakFile& pf : paks) {
            for (const std::size_t idx : pf.effectiveEntryIndices()) {
                const pak::Entry& e = pf.entry(idx);
                std::string path = to_lower(e.fullPath);
                for (char& c : path) {
                    if (c == '/') {
                        c = '\\';
                    }
                }
                const std::size_t cut = path.rfind('\\');
                const std::string fn = cut == std::string::npos ? path : path.substr(cut + 1);
                std::string dir = cut == std::string::npos ? std::string() : path.substr(0, cut);
                while (!dir.empty() && dir.front() == '\\') {
                    dir.erase(dir.begin());
                }
                by_name_[fn].push_back(PakCandidate{&pf, &e, std::move(dir)});
            }
        }
    }

    std::size_t indexed_names() const noexcept { return by_name_.size(); }

    std::optional<std::vector<std::uint8_t>> find_asset(std::string_view name, std::string_view prefer_dir) const
    {
        std::string fn = to_lower(trim_view(name));
        for (char& c : fn) {
            if (c == '/') {
                c = '\\';
            }
        }
        const std::size_t sl = fn.rfind('\\');
        if (sl != std::string::npos) {
            fn = fn.substr(sl + 1);
        }
        while (!fn.empty() && fn.back() == '.') {
            fn.pop_back();
        }
        if (fn.empty()) {
            return std::nullopt;
        }
        std::string dir = to_lower(trim_view(prefer_dir));
        for (char& c : dir) {
            if (c == '/') {
                c = '\\';
            }
        }
        while (!dir.empty() && dir.front() == '\\') {
            dir.erase(dir.begin());
        }
        while (!dir.empty() && dir.back() == '\\') {
            dir.pop_back();
        }
        std::string parent_dir;
        const std::size_t dcut = dir.rfind('\\');
        if (dcut != std::string::npos) {
            parent_dir = dir.substr(0, dcut);
        }
        const std::string ext = act_extension_of(fn);
        std::vector<std::string> preferred;
        if (ext == "ptc" || ext == "eff" || ext == "ptcc" || ext == "efff" || ext == "effff" || ext == "pt" ||
            ext == "ef") {
            preferred = {"resource\\particle", "resource\\particle\\machina", "resource\\effect",
                         "resource\\stateeffect", "resource\\weapon\\effect_obj", "mapdata\\resource\\particle"};
        } else if (ext == "wav" || ext == "ogg" || ext == "mp3") {
            if (dir.rfind("mapdata\\resource\\prop", 0) == 0) {
                preferred = {"mapdata\\resource\\sound", "resource\\sound"};
            } else {
                preferred = {"resource\\sound", "mapdata\\resource\\sound"};
            }
        } else if (ext == "dds" || ext == "dxt" || ext == "tga") {
            preferred = {"resource\\particle", "resource\\effect", "resource\\char", "resource\\texture",
                         "resource\\weapon", "resource\\uitemplatetexture", "resource\\"};
        } else if (ext == "cam") {
            preferred = {"resource\\camera", "resource\\char", "resource\\"};
        } else if (ext == "ui") {
            preferred = {"resource\\ui", "resource\\"};
        } else if (ext == "skn" || ext == "ani" || ext == "act" || ext == "msh") {
            preferred = {"resource\\particle", "resource\\char", "resource\\weapon", "resource\\item",
                         "mapdata\\resource\\prop", "resource\\"};
        } else if (ext == "xml" || ext == "lua" || ext == "txt" || ext == "ini" || ext == "dmv") {
            preferred = {"resource\\script", "resource\\ext", "resource\\uistring", "resource\\xml", "resource\\ui",
                         "resource\\"};
        } else {
            preferred = {"resource\\"};
        }

        const auto it = by_name_.find(fn);
        if (it == by_name_.end()) {
            return std::nullopt;
        }
        const auto score = [&](const std::string& candidate_dir) {
            int base = 100;
            if (candidate_dir == dir) {
                base = 0;
            } else if (candidate_dir == parent_dir) {
                base = 1;
            } else {
                for (std::size_t i = 0; i < preferred.size(); ++i) {
                    if (candidate_dir == preferred[i] ||
                        (candidate_dir.size() > preferred[i].size() &&
                         candidate_dir.compare(0, preferred[i].size(), preferred[i]) == 0 &&
                         candidate_dir[preferred[i].size()] == '\\')) {
                        base = 2 + static_cast<int>(i);
                        break;
                    }
                }
            }
            std::size_t common = 0;
            const std::size_t n = std::min(candidate_dir.size(), dir.size());
            while (common < n && candidate_dir[common] == dir[common]) {
                ++common;
            }
            return base * 1000 - static_cast<int>(common);
        };
        std::vector<const PakCandidate*> ranked;
        ranked.reserve(it->second.size());
        for (const PakCandidate& c : it->second) {
            ranked.push_back(&c);
        }
        std::stable_sort(ranked.begin(), ranked.end(),
                         [&](const PakCandidate* x, const PakCandidate* y) { return score(x->dir) < score(y->dir); });
        for (const PakCandidate* c : ranked) {
            try {
                std::vector<std::uint8_t> data = c->pak->readSubfile(*c->entry);
                if (!data.empty()) {
                    return data;
                }
            } catch (const std::exception&) {
                // try next candidate, like the reference
            }
        }
        return std::nullopt;
    }

private:
    std::map<std::string, std::vector<PakCandidate>> by_name_;
};

bool set_has_ext(const std::set<std::string>& items, std::string_view ext)
{
    for (const std::string& s : items) {
        if (act_extension_of(s) == ext) {
            return true;
        }
    }
    return false;
}

std::string join_set(const std::set<std::string>& items, std::size_t limit = 0)
{
    std::string out;
    std::size_t n = 0;
    for (const std::string& s : items) {
        if (limit != 0 && n >= limit) {
            out += ", ...";
            break;
        }
        if (n > 0) {
            out += ", ";
        }
        out += s;
        ++n;
    }
    return out;
}

void test_client_paks()
{
    section("7. client PAKs: .act scan, compound playlists, asset references");

    const fs::path pak_dir = "L:\\DragonNest";
    if (!fs::exists(pak_dir / "Resource00.pak")) {
        std::printf("SKIP: client PAKs not found under %s\n", pak_dir.string().c_str());
        return;
    }
    std::vector<fs::path> pak_paths;
    for (int i = 0; i <= 31; ++i) {
        char name[32];
        std::snprintf(name, sizeof(name), "Resource%02d.pak", i);
        const fs::path p = pak_dir / name;
        if (fs::exists(p)) {
            pak_paths.push_back(p);
        }
    }
    const auto t_load0 = std::chrono::steady_clock::now();
    std::vector<pak::PakFile> paks;
    try {
        paks = pak::loadPaks(pak_paths);
    } catch (const std::exception& e) {
        std::printf("ERROR loading PAKs: %s\n", e.what());
        CHECK(false);
        return;
    }
    const auto t_load1 = std::chrono::steady_clock::now();
    const double load_s = std::chrono::duration<double>(t_load1 - t_load0).count();
    std::size_t total_entries = 0;
    for (const pak::PakFile& pf : paks) {
        total_entries += pf.effectiveEntryIndices().size();
    }
    std::printf("loaded %zu PAK indexes (%zu effective entries) in %.2f s\n", paks.size(), total_entries, load_s);
    CHECK(paks.size() == 32);

    const auto t_idx0 = std::chrono::steady_clock::now();
    PakAssetIndex index(paks);
    const auto t_idx1 = std::chrono::steady_clock::now();
    std::printf("asset index: %zu distinct lowercased file names (%.2f s)\n", index.indexed_names(),
                std::chrono::duration<double>(t_idx1 - t_idx0).count());

    // ---- 7a. .act entry scan for selected PAKs (expected totals) ----
    struct PakExpect {
        const char* name;
        int v[6];
        int empty;
        int text;
    };
    const PakExpect expect[] = {
        {"Resource00.pak", {821, 740, 428, 8, 1788, 636}, 0, 0},
        {"Resource01.pak", {430, 147, 93, 0, 483, 206}, 1, 0},
        {"Resource09.pak", {8, 21, 3, 0, 148, 34}, 0, 2},
        {"Resource10.pak", {27, 15, 13, 0, 269, 78}, 0, 3},
        {"Resource11.pak", {15, 16, 2, 0, 136, 37}, 0, 2},
        {"Resource22.pak", {0, 1, 0, 0, 350, 30}, 0, 1},
        {"Resource26.pak", {12, 4, 1, 0, 26, 631}, 0, 1},
        {"Resource28.pak", {0, 0, 0, 0, 28, 302}, 0, 2},
        {"Resource30.pak", {0, 0, 0, 0, 2, 266}, 3, 1},
        {"Resource31.pak", {0, 3, 0, 0, 2, 256}, 1, 0},
    };

    std::uint64_t scan_binaries = 0, scan_actions = 0, scan_signals = 0, scan_bytes = 0;
    int scan_text = 0, scan_empty = 0, scan_errors = 0;
    for (const PakExpect& ex : expect) {
        std::size_t pak_index = paks.size();
        for (std::size_t i = 0; i < paks.size(); ++i) {
            if (paks[i].path().filename().string() == ex.name) {
                pak_index = i;
                break;
            }
        }
        CHECK(pak_index != paks.size());
        if (pak_index == paks.size()) {
            continue;
        }
        const pak::PakFile& pf = paks[pak_index];
        const auto t0 = std::chrono::steady_clock::now();
        int ver[6] = {0, 0, 0, 0, 0, 0};
        int empty = 0, text = 0, errors = 0;
        std::uint64_t binaries = 0, actions = 0, signals = 0, bytes_total = 0;
        std::vector<std::string> pak_errors;
        for (const std::size_t idx : pf.effectiveEntryIndices()) {
            const pak::Entry& e = pf.entry(idx);
            const std::string lower_path = to_lower(e.fullPath);
            if (!ends_with(lower_path, ".act")) {
                continue;
            }
            std::vector<std::uint8_t> bytes;
            try {
                bytes = pf.readSubfile(e);
            } catch (const std::exception& ex2) {
                ++errors;
                if (pak_errors.size() < 5) {
                    pak_errors.push_back(e.fullPath + ": read error: " + ex2.what());
                }
                continue;
            }
            if (bytes.empty()) {
                ++empty;
                continue;
            }
            if (!act_has_magic(bytes)) {
                const ActParseResult r = parse_act(bytes);
                if (!r.ok() || !r.act->is_compound()) {
                    ++errors;
                    if (pak_errors.size() < 5) {
                        pak_errors.push_back(e.fullPath + ": text playlist failed: " + r.error);
                    }
                } else {
                    ++text;
                }
                continue;
            }
            const ActParseResult r = parse_act(bytes);
            if (!r.ok()) {
                ++errors;
                if (pak_errors.size() < 5) {
                    pak_errors.push_back(e.fullPath + ": " + r.error);
                }
                continue;
            }
            ++binaries;
            bytes_total += bytes.size();
            ++ver[r.act->version - 1];
            actions += r.act->actions.size();
            for (const ActAction& a : r.act->actions) {
                signals += a.signals.size();
            }
        }
        const auto t1 = std::chrono::steady_clock::now();
        std::printf("%s: binary=%llu [v1=%d v2=%d v3=%d v4=%d v5=%d v6=%d] empty=%d text=%d "
                    "actions=%llu signals=%llu errors=%d (%.2f s, %.1f MB)\n",
                    ex.name, static_cast<unsigned long long>(binaries), ver[0], ver[1], ver[2], ver[3], ver[4],
                    ver[5], empty, text, static_cast<unsigned long long>(actions),
                    static_cast<unsigned long long>(signals), errors,
                    std::chrono::duration<double>(t1 - t0).count(),
                    static_cast<double>(bytes_total) / 1.0e6);
        for (const std::string& pe : pak_errors) {
            std::printf("  ERROR %s\n", pe.c_str());
        }
        bool counts_ok = (empty == ex.empty && text == ex.text && errors == 0);
        for (int v = 0; v < 6; ++v) {
            counts_ok = counts_ok && (ver[v] == ex.v[v]);
        }
        CHECK(counts_ok);
        scan_binaries += binaries;
        scan_actions += actions;
        scan_signals += signals;
        scan_bytes += bytes_total;
        scan_text += text;
        scan_empty += empty;
        scan_errors += errors;
    }
    std::printf("scanned subset total: binaries=%llu actions=%llu signals=%llu text_playlists=%d zero_byte=%d "
                "errors=%d bytes=%llu\n",
                static_cast<unsigned long long>(scan_binaries), static_cast<unsigned long long>(scan_actions),
                static_cast<unsigned long long>(scan_signals), scan_text, scan_empty, scan_errors,
                static_cast<unsigned long long>(scan_bytes));
    CHECK(scan_errors == 0);
    CHECK(scan_text == 12);
    CHECK(scan_empty == 5);

    // ---- 7b. Compound playlist resolution + asset refs across all 32 PAKs ----
    const auto dir_provider = [&index](const std::string& prefer_dir) {
        return [&index, prefer_dir](const std::string& fileName) { return index.find_asset(fileName, prefer_dir); };
    };

    // archer: resource\char\player\archer\archer.act (Resource11) is a text playlist with 18 children.
    {
        const auto t0 = std::chrono::steady_clock::now();
        ActLibrary archer = ActLibrary::load("archer", "resource\\char\\player\\archer",
                                             dir_provider("resource\\char\\player\\archer"));
        const auto t1 = std::chrono::steady_clock::now();
        std::printf("ActLibrary archer: files=%zu actions=%zu errors=%zu (%.2f s)\n", archer.loaded_files().size(),
                    archer.action_count(), archer.errors().size(),
                    std::chrono::duration<double>(t1 - t0).count());
        for (const std::string& e : archer.errors()) {
            std::printf("  ERROR %s\n", e.c_str());
        }
        std::printf("  loaded:");
        for (const std::string& f : archer.loaded_files()) {
            std::printf(" %s", f.c_str());
        }
        std::printf("\n");
        CHECK(archer.errors().empty());
        CHECK(archer.loaded_files().size() == 18);
        CHECK(archer.action_count() == 2043);

        const auto hits = archer.find_actions("CH_Archer_10001_Stand");
        std::printf("  find_actions(CH_Archer_10001_Stand): %zu ->", hits.size());
        for (const ActAction* a : hits) {
            std::printf(" %s", a->name.c_str());
        }
        std::printf("\n");
        CHECK(hits.size() == 5);
        const auto hits_lower = archer.find_actions("  ch_archer_10001_stand ");
        CHECK(hits_lower.size() == hits.size());
    }

    // warrior: resource\char\player\warrior\warrior.act (Resource22) is a text playlist with 22 children
    // spread across PAKs (e.g. warrior_skill_2st_mysticknight.act lives in Resource26).
    {
        const auto t0 = std::chrono::steady_clock::now();
        ActLibrary warrior = ActLibrary::load("warrior", "resource\\char\\player\\warrior",
                                              dir_provider("resource\\char\\player\\warrior"));
        const auto t1 = std::chrono::steady_clock::now();
        std::printf("ActLibrary warrior: files=%zu actions=%zu errors=%zu (%.2f s)\n", warrior.loaded_files().size(),
                    warrior.action_count(), warrior.errors().size(),
                    std::chrono::duration<double>(t1 - t0).count());
        for (const std::string& e : warrior.errors()) {
            std::printf("  ERROR %s\n", e.c_str());
        }
        CHECK(warrior.errors().empty());
        CHECK(warrior.loaded_files().size() == 22);
        CHECK(warrior.action_count() == 2482);

        ActAssetRefs wrefs;
        for (const ActAction* a : warrior.actions()) {
            merge_asset_refs(wrefs, ActLibrary::refs(*a));
        }
        std::printf("  refs: all=%zu music=%zu particles=%zu effects=%zu decals=%zu actions=%zu meshes=%zu "
                    "other_assets=%zu other_strings=%zu damage_signals=%d total_signals=%d\n",
                    wrefs.assets.size(), wrefs.music.size(), wrefs.particles.size(), wrefs.effects.size(),
                    wrefs.decals.size(), wrefs.actions.size(), wrefs.meshes.size(), wrefs.other_assets.size(),
                    wrefs.other_strings.size(), wrefs.damage_signals, wrefs.total_signals);
        std::printf("  decals: %s\n", join_set(wrefs.decals).c_str());
        std::printf("  actions: %s\n", join_set(wrefs.actions).c_str());
        std::printf("  meshes: %s\n", join_set(wrefs.meshes).c_str());
        // Independent check (Python actparse.py over the same 22 leaves): all=2670 music=792
        // particles=557 effects=1169 decals=78 actions=35 meshes=39 other_assets=0
        // other_strings=676 total_signals=62898 damage_signals=2223.
        CHECK(wrefs.assets.size() == 2670);
        CHECK(wrefs.music.size() == 792);
        CHECK(wrefs.particles.size() == 557);
        CHECK(wrefs.effects.size() == 1169);
        CHECK(wrefs.decals.size() == 78);
        CHECK(wrefs.actions.size() == 35);
        CHECK(wrefs.meshes.size() == 39);
        CHECK(wrefs.other_assets.empty());
        CHECK(wrefs.other_strings.size() == 676);
        CHECK(wrefs.total_signals == 62898);
        CHECK(wrefs.damage_signals == 2223);
        CHECK(wrefs.assets.size() ==
              wrefs.music.size() + wrefs.particles.size() + wrefs.effects.size() + wrefs.decals.size() +
                  wrefs.actions.size() + wrefs.meshes.size() + wrefs.other_assets.size());
        CHECK(wrefs.decals.count("EYE_Lwy_T_dec_05_1-1.dds") == 1);
        CHECK(wrefs.decals.count("WJ-Tx_Mystic_MagicCircle.dds") == 1);
        CHECK(wrefs.actions.count("MysticKnight_Effect_Dragon.act") == 1);
        CHECK(wrefs.meshes.count("Asiadragon_MysticKnight.skn") == 1);
        CHECK(wrefs.meshes.count("Vehicle_Asiadragon.ani") == 1);
        CHECK(wrefs.meshes.count("Warrior.skn") == 1);
    }

    // Single binary leaf: warrior_skill_2st_mysticknight.act (Resource26, v6, 96 actions).
    {
        const auto t0 = std::chrono::steady_clock::now();
        ActLibrary leaf = ActLibrary::load("warrior_skill_2st_mysticknight", "resource\\char\\player\\warrior",
                                           dir_provider("resource\\char\\player\\warrior"));
        const auto t1 = std::chrono::steady_clock::now();
        CHECK(leaf.errors().empty());
        CHECK(leaf.loaded_files().size() == 1);
        if (leaf.loaded_files().size() == 1) {
            CHECK(leaf.loaded_files()[0] == "warrior_skill_2st_mysticknight.act");
        }
        CHECK(leaf.action_count() == 96);
        CHECK(leaf.acts().size() == 1);
        if (!leaf.acts().empty()) {
            CHECK(leaf.acts()[0].version == 6);
        }
        ActAssetRefs refs;
        for (const ActAction* a : leaf.actions()) {
            merge_asset_refs(refs, ActLibrary::refs(*a));
        }
        if (leaf.acts().size() == 1) {
            const ActAssetRefs direct = ActLibrary::collect_refs(leaf.acts()[0]);
            CHECK(direct.assets == refs.assets);
            CHECK(direct.music == refs.music && direct.particles == refs.particles && direct.effects == refs.effects);
            CHECK(direct.total_signals == refs.total_signals && direct.damage_signals == refs.damage_signals);
        }
        std::printf("Leaf warrior_skill_2st_mysticknight.act: 1 file, %zu actions, %zu signals (%zu damage), %.2f s\n",
                    leaf.action_count(), static_cast<std::size_t>(refs.total_signals),
                    static_cast<std::size_t>(refs.damage_signals),
                    std::chrono::duration<double>(t1 - t0).count());
        std::printf("  refs: all=%zu music=%zu particles=%zu effects=%zu decals=%zu actions=%zu meshes=%zu "
                    "other_assets=%zu other_strings=%zu\n",
                    refs.assets.size(), refs.music.size(), refs.particles.size(), refs.effects.size(),
                    refs.decals.size(), refs.actions.size(), refs.meshes.size(), refs.other_assets.size(),
                    refs.other_strings.size());
        std::printf("  assets: %s\n", join_set(refs.assets, 40).c_str());
        std::printf("  extensions present:");
        for (const char* ext : {"skn", "ani", "act", "dds", "eff", "ptc", "ogg", "wav"}) {
            std::printf(" .%s=%s", ext, set_has_ext(refs.assets, ext) ? "yes" : "no");
        }
        std::printf("\n");
        CHECK(set_has_ext(refs.assets, "skn"));
        CHECK(set_has_ext(refs.assets, "ani"));
        CHECK(set_has_ext(refs.assets, "act"));
        CHECK(set_has_ext(refs.assets, "dds"));
        CHECK(set_has_ext(refs.assets, "eff"));
        CHECK(set_has_ext(refs.assets, "ptc"));
        CHECK(set_has_ext(refs.assets, "ogg"));
        CHECK(set_has_ext(refs.assets, "wav"));
        CHECK(!refs.assets.empty());
        // Leaf refs (warrior_skill_2st_mysticknight.act: all 403 = music 121 + particles 79 + effects 188 +
        // decals 5 + actions 3 + meshes 7, other assets 0).
        CHECK(refs.assets.size() == 403);
        CHECK(refs.music.size() == 121);
        CHECK(refs.particles.size() == 79);
        CHECK(refs.effects.size() == 188);
        CHECK(refs.decals.size() == 5);
        CHECK(refs.actions.size() == 3);
        CHECK(refs.meshes.size() == 7);
        CHECK(refs.other_assets.empty());
        CHECK(refs.other_strings.size() == 79);
        CHECK(refs.total_signals == 5267);
        CHECK(refs.damage_signals == 120);
        CHECK(refs.assets.size() ==
              refs.music.size() + refs.particles.size() + refs.effects.size() + refs.decals.size() +
                  refs.actions.size() + refs.meshes.size() + refs.other_assets.size());

        // Text helper on the real leaf: HEADER + REFERENCED ASSETS summary like ActViewerTextProbe.
        if (!leaf.acts().empty()) {
            const std::string text = build_binary_act_text(leaf.acts()[0]);
            const std::size_t start = text.find("REFERENCED ASSETS");
            const std::size_t end = text.find("ACTIONS (", start);
            CHECK(start != std::string::npos && end != std::string::npos && end > start);
            if (start != std::string::npos && end != std::string::npos && end > start) {
                std::string block = text.substr(start, std::min<std::size_t>(end - start, 700));
                std::printf("  build_binary_act_text leaf excerpt:\n%s\n", block.c_str());
                CHECK(block.find("all with extension (") != std::string::npos);
            }
            CHECK(text.find("ACTIONS (96)") != std::string::npos);
            CHECK(text.find("        [ 0] SIG ") != std::string::npos);
        }
    }

    // Nonexistent base -> empty library.
    {
        ActLibrary none = ActLibrary::load("no_such_act_base", "resource\\char\\player\\archer",
                                           dir_provider("resource\\char\\player\\archer"));
        CHECK(none.empty());
        CHECK(none.loaded_files().empty());
        CHECK(none.errors().empty());
    }

    // The other text playlists parse as compounds and their children resolve through the index.
    {
        const char* roots[] = {
            "lencea", "soceress", "assassin", "cleric", "kali", "academic", "artaralpha", "artarbeta", "vandar",
            "machina",
        };
        const char* dirs[] = {
            "resource\\char\\player\\lencea",    "resource\\char\\player\\soceress",
            "resource\\char\\player\\assassin",  "resource\\char\\player\\cleric",
            "resource\\char\\player\\kali",      "resource\\char\\player\\academic",
            "resource\\char\\player\\artaralpha", "resource\\char\\player\\artarbeta",
            "resource\\char\\player\\vandar",    "resource\\char\\player\\machina",
        };
        for (std::size_t i = 0; i < 10; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            ActLibrary lib = ActLibrary::load(roots[i], dirs[i], dir_provider(dirs[i]));
            const auto t1 = std::chrono::steady_clock::now();
            std::printf("class %-10s: files=%2zu actions=%4zu errors=%zu (%.2f s)\n", roots[i],
                        lib.loaded_files().size(), lib.action_count(), lib.errors().size(),
                        std::chrono::duration<double>(t1 - t0).count());
            for (const std::string& e : lib.errors()) {
                std::printf("  ERROR %s\n", e.c_str());
            }
            CHECK(lib.errors().empty());
            CHECK(!lib.loaded_files().empty());
            CHECK(lib.action_count() > 0);
        }
    }
}

} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("ACT subsystem tests (dnt::viewers)\n");
    const auto run = [](const char* name, void (*fn)()) {
        try {
            fn();
        } catch (const std::exception& e) {
            ++g_failures;
            std::printf("EXCEPTION in %s: %s\n", name, e.what());
        } catch (...) {
            ++g_failures;
            std::printf("UNKNOWN EXCEPTION in %s\n", name);
        }
    };
    run("metadata", test_metadata);
    run("synthetic_binary", test_synthetic_binary);
    run("compound_and_text", test_compound_and_text);
    run("malformed", test_malformed);
    run("library_synthetic", test_library_synthetic);
    run("corpus_directory", test_corpus_directory);
    run("client_paks", test_client_paks);

    std::printf("\n==== SUMMARY: %d checks, %d failure(s) ====\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
