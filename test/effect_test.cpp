// Standalone tests for the C++20 .ptc / .eff effect parsers (src/viewers/effect.{hpp,cpp}).
//
// Build:
//   & "J:\clang\bin\clang++.exe" -std=c++20 -O2 -I "J:\dntool\src" -I "J:\dntool\lib\zlib-turbo" -I "J:\dntool\build-release\lib\zlib-turbo" ^
//       "J:\dntool\test\effect_test.cpp" "J:\dntool\src\viewers\effect.cpp" ^
//       "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
//       "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\build-release\lib\zlib-turbo\libzs.a" ^
//       -o "J:\dntool\test\effect_test.exe"
//
// Usage: effect_test.exe [--no-pak] [--no-thor] [--pak-dir <dir>]
//   Default run: synthetic track/PTC/EFF tests + ThorHammer fixture directory
//                (J:\Temp\opencode\dn_fixtures\thorhammer\assets) + full client PAK scan
//                (L:\DragonNest\Resource*.pak). Missing fixture dirs are skipped with a message.
//
// Reference:
//   ThorHammer assets: 15 .ptc + 11 .eff parsed, 0 errors.
//   Client PAK corpus (doc): 14,283 .eff entries -> 11,009 valid EFFs (v10 12 / v12 151 /
//   v13 182 / v14 10,664), 3,274 rejected.
//   C++ note: those 3,272 "rejected" entries that differ are actually EwAF256-encrypted .eff
//   blobs (the extraction harness wrote the raw ciphertext for them); this reader
//   decrypts them, yielding 14,281 valid EFFs (v10 12 / v12 151 / v13 182 / v14 13,935 /
//   v15 1) and 2 genuine rejects (a .msh payload named .eff + a zero-length tombstone).
//   PTC: 11,299 entries -> 11,296 valid (incl. 19 legacy v10 with harmless trailing bytes)
//   and 3 non-PTC entries (EFF payloads stored with a .ptc extension).

#include "viewers/effect.hpp"

#include "pak/pak_core.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace dnt::viewers;

namespace {

// ---------------------------------------------------------------------------------------
// Tiny test harness
// ---------------------------------------------------------------------------------------
int gChecks = 0;
int gFailures = 0;

void checkImpl(bool ok, const char* expr, int line) {
    ++gChecks;
    if (!ok) {
        ++gFailures;
        std::cout << "  [FAIL] line " << line << ": " << expr << "\n";
    }
}

#define CHECK(cond) checkImpl(static_cast<bool>(cond), #cond, __LINE__)

template <typename A, typename B>
void checkEqImpl(const A& a, const B& b, const char* ea, const char* eb, int line) {
    ++gChecks;
    if (!(a == b)) {
        ++gFailures;
        std::cout << "  [FAIL] line " << line << ": " << ea << " == " << eb << " (got " << a << " vs " << b << ")\n";
    }
}

#define CHECK_EQ(a, b) checkEqImpl((a), (b), #a, #b, __LINE__)

void checkNearImpl(float a, float b, float eps, const char* ea, const char* eb, int line) {
    ++gChecks;
    if (!(std::fabs(a - b) <= eps)) {
        ++gFailures;
        std::cout << "  [FAIL] line " << line << ": " << ea << " ~= " << eb << " (got " << a << " vs " << b
                  << ", eps " << eps << ")\n";
    }
}

#define CHECK_NEAR(a, b, eps) checkNearImpl((a), (b), (eps), #a, #b, __LINE__)

void checkVec3Impl(const std::array<float, 3>& v, float x, float y, float z, const char* expr, int line) {
    checkNearImpl(v[0], x, 1e-5f, expr, "x", line);
    checkNearImpl(v[1], y, 1e-5f, expr, "y", line);
    checkNearImpl(v[2], z, 1e-5f, expr, "z", line);
}

#define CHECK_VEC3(v, x, y, z) checkVec3Impl((v), (x), (y), (z), #v, __LINE__)

// ---------------------------------------------------------------------------------------
// Byte writer / synthetic file builders
// ---------------------------------------------------------------------------------------
struct Writer {
    std::vector<std::uint8_t> b;

    void u8(std::uint32_t v) { b.push_back(static_cast<std::uint8_t>(v & 0xFFu)); }
    void u16(std::uint32_t v) {
        u8(v);
        u8(v >> 8);
    }
    void u32(std::uint32_t v) {
        u8(v);
        u8(v >> 8);
        u8(v >> 16);
        u8(v >> 24);
    }
    void i32(std::int32_t v) { u32(static_cast<std::uint32_t>(v)); }
    void f32(float v) {
        std::uint32_t bits = 0;
        std::memcpy(&bits, &v, sizeof(bits));
        u32(bits);
    }
    void zeros(std::size_t n) { b.insert(b.end(), n, std::uint8_t{0}); }
    void fill(std::size_t n, std::uint8_t v) { b.insert(b.end(), n, v); }
    void bytes(const std::vector<std::uint8_t>& v) { b.insert(b.end(), v.begin(), v.end()); }
    void padTo(std::size_t n) {
        if (b.size() < n) {
            zeros(n - b.size());
        }
    }
};

// Fixed-size NUL-padded C string block (`n` bytes consumed).
void writeFixed(Writer& w, std::string_view s, std::size_t n) {
    const std::size_t k = std::min(s.size(), n);
    for (std::size_t i = 0; i < k; ++i) {
        w.u8(static_cast<unsigned char>(s[i]));
    }
    if (k < n) {
        w.u8(0);
        w.zeros(n - k - 1);
    }
}

struct KeySpec {
    std::uint32_t type = 0;
    float time = 0.0f;
    std::array<float, 3> value{0.0f, 0.0f, 0.0f};
};

void appendTrack(Writer& w, const std::vector<KeySpec>& keys) {
    w.i32(static_cast<std::int32_t>(keys.size()));
    for (const KeySpec& k : keys) {
        w.u32(k.type);
        w.f32(k.time);
        if (k.type == 0 || k.type == 3 || k.type == 4) {
            w.f32(k.value[0]);
            w.f32(k.value[1]);
            w.f32(k.value[2]);
        } else {
            // EffectTrack parser: one float for types 1, 2 and any other type id.
            w.f32(k.value[0]);
        }
    }
}

void appendSimpleScaleTrack(Writer& w, float v0, float v1) {
    w.i32(2);
    w.u32(2);
    w.f32(0.0f);
    w.f32(v0);
    w.u32(2);
    w.f32(1.0f);
    w.f32(v1);
}

// ---- PTC builder ---------------------------------------------------------------------
struct PtcEmitterSpec {
    std::int32_t generate_count = 1;
    std::int32_t life_duration = 60;
    std::int32_t beginning_time = 0;
    float speed_min = 0.0f;
    float speed_max = 0.0f;
    std::array<float, 4> initiate_launch{0.0f, 0.0f, 0.0f, 0.0f};
    float fall_speed = 0.0f;
    std::array<float, 3> fall_vector{0.0f, 0.0f, 0.0f};
    float rotate_start = 0.0f;
    float rotate_end = 0.0f;
    float oppose_time = 0.0f;
    float oppose_scale = 0.0f;
    float texture_repeat = 1.0f;
    std::uint32_t random_seed = 0;
    bool use_random_spin = false;
    std::int32_t blend_op = 0;
    std::int32_t src_blend = 4;
    std::int32_t dest_blend = 5;
    bool disregard_trace_pos = false;
    bool use_bump_effect_texture = false;
    std::string texture_name;
    bool use_y_billboard = false;
    bool use_time_random_seed = false;
    std::array<float, 3> inner{0.0f, 0.0f, 0.0f};
    std::array<float, 3> outer{0.0f, 0.0f, 0.0f};
    std::int32_t size_adjust_rate = 0;
    std::int32_t use_rotate_by_dir = 0;
    std::int32_t option_mid = 0;
    std::int32_t option_low = 0;
    std::vector<KeySpec> color;
    std::vector<KeySpec> alpha;
    std::vector<KeySpec> scale;
    bool negative_color_count = false;
};

std::vector<std::uint8_t> serializePtcEmitter(const PtcEmitterSpec& s, std::int32_t version) {
    Writer w;
    w.i32(s.generate_count);
    w.i32(s.life_duration);
    w.i32(s.beginning_time);
    w.f32(s.speed_min);
    w.f32(s.speed_max);
    for (float v : s.initiate_launch) {
        w.f32(v);
    }
    w.f32(s.fall_speed);
    for (float v : s.fall_vector) {
        w.f32(v);
    }
    w.f32(s.rotate_start);
    w.f32(s.rotate_end);
    w.f32(s.oppose_time);
    w.f32(s.oppose_scale);
    w.f32(s.texture_repeat);
    w.u32(s.random_seed);
    w.i32(s.use_random_spin ? 1 : 0);
    w.i32(s.blend_op);
    w.i32(s.src_blend);
    w.i32(s.dest_blend);
    w.i32(s.disregard_trace_pos ? 1 : 0);
    w.i32(s.use_bump_effect_texture ? 1 : 0);
    // 260-byte textureName field: string, NUL, then junk (0xAB) after the terminator to prove
    // the parser stops at the first NUL and the rest of the block is ignored.
    const std::size_t k = std::min<std::size_t>(s.texture_name.size(), 259u);
    for (std::size_t i = 0; i < k; ++i) {
        w.u8(static_cast<unsigned char>(s.texture_name[i]));
    }
    w.u8(0);
    w.fill(260u - k - 1u, 0xABu);
    w.i32(s.use_y_billboard ? 1 : 0);

    if (version >= 11) {
        w.u8(s.use_time_random_seed ? 1u : 0u);
        w.u8(0x11u);
        w.u8(0x22u);
        w.u8(0x33u);
        for (float v : s.inner) {
            w.f32(v);
        }
        for (float v : s.outer) {
            w.f32(v);
        }
        w.i32(s.size_adjust_rate);
        w.i32(s.use_rotate_by_dir);
    }
    if (version >= 12) {
        w.i32(s.option_mid);
        w.i32(s.option_low);
    }
    // Rest of the 1024-byte emitter block is padding / version-gated garbage.
    if (w.b.size() > 1024u) {
        std::cout << "  [INTERNAL] emitter block overflow: " << w.b.size() << "\n";
    }
    w.fill(1024u - w.b.size(), 0xABu);

    if (s.negative_color_count) {
        w.i32(-1); // reference: negative key count -> empty track
    } else {
        appendTrack(w, s.color);
    }
    appendTrack(w, s.alpha);
    appendTrack(w, s.scale);
    return w.b;
}

std::vector<std::uint8_t> buildPtc(std::int32_t version, const std::vector<PtcEmitterSpec>& emitters,
                                   std::int32_t countOverride = std::numeric_limits<std::int32_t>::min(),
                                   std::string_view banner = "Eternity Engine Particle File") {
    Writer w;
    writeFixed(w, banner, 256);
    w.i32(version);
    w.i32(countOverride == std::numeric_limits<std::int32_t>::min() ? static_cast<std::int32_t>(emitters.size())
                                                                    : countOverride);
    for (float v : {-1.0f, -2.0f, -3.0f, 10.0f, 20.0f, 30.0f}) {
        w.f32(v);
    }
    w.padTo(1024);
    for (const PtcEmitterSpec& e : emitters) {
        w.bytes(serializePtcEmitter(e, version));
    }
    return w.b;
}

// PTC header with an explicit count and arbitrary bytes after the 1024-byte header.
std::vector<std::uint8_t> buildRawPtc(std::int32_t version, std::int32_t count,
                                      const std::vector<std::uint8_t>& afterHeader,
                                      std::string_view banner = "Eternity Engine Particle File") {
    Writer w;
    writeFixed(w, banner, 256);
    w.i32(version);
    w.i32(count);
    for (float v : {-1.0f, -2.0f, -3.0f, 10.0f, 20.0f, 30.0f}) {
        w.f32(v);
    }
    w.padTo(1024);
    w.bytes(afterHeader);
    return w.b;
}

// ---- EFF builder ---------------------------------------------------------------------
struct RefSpec {
    std::int32_t type = 0;
    std::string name;
};

struct ElementSpec {
    std::int32_t type = 0;
    std::string comment = "mesh.skn - 1";
    std::string name = "mesh.skn";
    std::int32_t start = 0;
    std::int32_t end = 30;
    std::int32_t y_order = 0;
    std::int32_t pos_interp = 0;

    std::vector<KeySpec> color = {{0, 0.0f, {1.0f, 1.0f, 1.0f}}, {0, 1.0f, {1.0f, 0.5f, 0.25f}}};
    std::vector<KeySpec> alpha = {{1, 0.0f, {1.0f, 0.0f, 0.0f}}, {1, 1.0f, {0.25f, 0.0f, 0.0f}}};
    std::vector<KeySpec> scale = {{2, 0.0f, {2.0f, 0.0f, 0.0f}}, {2, 1.0f, {4.0f, 0.0f, 0.0f}}};
    std::vector<KeySpec> pos = {{3, 0.0f, {0.0f, 0.0f, 0.0f}}, {3, 10.0f, {10.0f, 20.0f, 30.0f}}};
    std::vector<KeySpec> rot = {{4, 0.0f, {0.0f, 0.0f, 0.0f}}, {4, 30.0f, {45.0f, 90.0f, 180.0f}}};
    bool negative_color_count = false;

    // PARTICLE
    std::int32_t iterate = 1;
    std::int32_t loop = 2;
    std::int32_t stop = 3;

    // MESH
    float loop_count_ratio = 1.5f;
    std::int32_t view_axis = 1;
    std::int32_t fixed_axis = 4;
    std::int32_t blend_op = 2;
    std::int32_t src_blend = 6;
    std::int32_t dest_blend = 7;
    std::int32_t cull_mode = 1;
    std::int32_t tiling_mode = 1;
    std::int32_t z_write_mode = 1;
    std::array<float, 2> scale_x{1.0f, 0.5f};
    std::array<float, 2> scale_y{1.0f, 0.75f};
    std::array<float, 2> scale_z{1.0f, 1.25f};
    std::array<std::int32_t, 4> legacy_indices{-1, -1, -1, -1};
    std::int32_t legacy_table_type = 2;
    std::array<float, 2> legacy_values{1.0f, 3.0f};

    // POINT_LIGHT
    std::int32_t default_range = 123;
};

void appendEffElement(Writer& w, const ElementSpec& e, std::int32_t version) {
    const std::size_t nameLen = version < 12 ? 32u : 64u;
    w.i32(e.type);
    writeFixed(w, e.comment, nameLen);
    writeFixed(w, e.name, nameLen);
    w.i32(e.start);
    w.i32(e.end);
    w.i32(e.y_order);
    w.i32(e.pos_interp);
    if (e.negative_color_count) {
        w.i32(-3);
    } else {
        appendTrack(w, e.color);
    }
    appendTrack(w, e.alpha);
    appendTrack(w, e.scale);
    appendTrack(w, e.pos);
    appendTrack(w, e.rot);

    if (e.type == 1) {
        w.i32(e.iterate);
        w.i32(e.loop);
        w.i32(e.stop);
    } else if (e.type == 0) {
        if (version < 11) {
            w.f32(e.loop_count_ratio);
        }
        w.i32(e.view_axis);
        w.i32(e.fixed_axis);
        w.i32(e.blend_op);
        w.i32(e.src_blend);
        w.i32(e.dest_blend);
        if (version >= 13) {
            w.i32(e.cull_mode);
        }
        if (version >= 14) {
            w.i32(e.tiling_mode);
        }
        if (version != 11) {
            w.i32(e.z_write_mode);
            appendSimpleScaleTrack(w, e.scale_x[0], e.scale_x[1]);
            appendSimpleScaleTrack(w, e.scale_y[0], e.scale_y[1]);
            appendSimpleScaleTrack(w, e.scale_z[0], e.scale_z[1]);
        }
        if (version < 11) {
            for (int i = 0; i < 4; ++i) {
                const std::int32_t idx = e.legacy_indices[static_cast<std::size_t>(i)];
                w.i32(idx);
                if (idx != -1) {
                    w.i32(e.legacy_table_type);
                    appendSimpleScaleTrack(w, e.legacy_values[0], e.legacy_values[1]);
                }
            }
        }
    } else if (e.type == 2) {
        if (version < 12) {
            w.i32(e.default_range);
        }
    }
    // Unknown types are never serialized through this helper (malformed tests write them manually).
}

struct EffSpec {
    std::int32_t version = 14;
    std::string banner = "Eternity Engine Effect File";
    std::vector<RefSpec> refs;
    std::int32_t total_frame = 60;
    std::vector<ElementSpec> elements;
};

std::vector<std::uint8_t> buildEff(const EffSpec& s) {
    Writer w;
    writeFixed(w, s.banner, 256);
    w.i32(s.version);
    w.padTo(1024);
    if (s.version < 12) {
        // 528 legacy header bytes; fill with junk to prove they are skipped.
        w.fill(528u, 0x5Au);
    }
    w.i32(static_cast<std::int32_t>(s.refs.size()));
    for (const RefSpec& r : s.refs) {
        w.i32(r.type);
        if (s.version < 12) {
            writeFixed(w, r.name, 32);
            w.fill(44u, 0xA5u); // desc[32] + colors[8] + initials/pad[4]
        } else {
            writeFixed(w, r.name, 64);
        }
    }
    if (s.version < 12) {
        // 32-byte legacy top block ("FX Object - 1"); junk to prove it is skipped.
        w.fill(32u, 0xC3u);
    }
    w.i32(s.total_frame);
    w.i32(static_cast<std::int32_t>(s.elements.size()));
    for (const ElementSpec& e : s.elements) {
        appendEffElement(w, e, s.version);
    }
    return w.b;
}

// Minimal EFF header prefix up to (not including) the resource table.
std::vector<std::uint8_t> effPrefix(std::int32_t version, std::string_view banner = "Eternity Engine Effect File") {
    Writer w;
    writeFixed(w, banner, 256);
    w.i32(version);
    w.padTo(1024);
    if (version < 12) {
        w.fill(528u, 0x5Au);
    }
    return w.b;
}

// ---- parse result helpers ------------------------------------------------------------
std::optional<PtcFile> mustParsePtc(const std::vector<std::uint8_t>& bytes, int line) {
    ++gChecks;
    PtcParseResult r = parse_ptc(bytes);
    if (!r.ok()) {
        ++gFailures;
        std::cout << "  [FAIL] line " << line << ": parse_ptc failed: " << r.error << "\n";
        return std::nullopt;
    }
    return std::move(r.file);
}

std::optional<EffFile> mustParseEff(const std::vector<std::uint8_t>& bytes, int line) {
    ++gChecks;
    EffParseResult r = parse_eff(bytes);
    if (!r.ok()) {
        ++gFailures;
        std::cout << "  [FAIL] line " << line << ": parse_eff failed: " << r.error << "\n";
        return std::nullopt;
    }
    return std::move(r.file);
}

#define MUST_PTC(bytes) mustParsePtc((bytes), __LINE__)
#define MUST_EFF(bytes) mustParseEff((bytes), __LINE__)

void expectPtcError(const std::vector<std::uint8_t>& bytes, const char* label, const char* mustContain = nullptr) {
    ++gChecks;
    PtcParseResult r = parse_ptc(bytes);
    const bool hasText = !r.error.empty();
    const bool contains = mustContain == nullptr || r.error.find(mustContain) != std::string::npos;
    if (r.ok() || !hasText || !contains) {
        ++gFailures;
        std::cout << "  [FAIL] expectPtcError(" << label << "): ok=" << r.ok() << " error=\"" << r.error
                  << "\" (must contain \"" << (mustContain ? mustContain : "") << "\")\n";
    }
}

void expectEffError(const std::vector<std::uint8_t>& bytes, const char* label, const char* mustContain = nullptr) {
    ++gChecks;
    EffParseResult r = parse_eff(bytes);
    const bool hasText = !r.error.empty();
    const bool contains = mustContain == nullptr || r.error.find(mustContain) != std::string::npos;
    if (r.ok() || !hasText || !contains) {
        ++gFailures;
        std::cout << "  [FAIL] expectEffError(" << label << "): ok=" << r.ok() << " error=\"" << r.error
                  << "\" (must contain \"" << (mustContain ? mustContain : "") << "\")\n";
    }
}

TrackKey mkScalar(std::uint32_t type, float time, float v) {
    TrackKey k;
    k.value_type = type;
    k.time = time;
    k.value = {v, 0.0f, 0.0f};
    k.components = 1;
    return k;
}

TrackKey mkVec3(std::uint32_t type, float time, float x, float y, float z) {
    TrackKey k;
    k.value_type = type;
    k.time = time;
    k.value = {x, y, z};
    k.components = 3;
    return k;
}

EffectTrack makeTrack(TrackType expected, std::initializer_list<TrackKey> keys) {
    EffectTrack t;
    t.expected_type = expected;
    t.keys.assign(keys.begin(), keys.end());
    return t;
}

// ---------------------------------------------------------------------------------------
// 1. Track evaluation sanity tests
// ---------------------------------------------------------------------------------------
void testTrackEvaluation() {
    std::cout << "[1] EffectTrack sampling\n";
    const std::array<float, 3> def{7.0f, 8.0f, 9.0f};

    {
        EffectTrack t = makeTrack(TrackType::Color, {});
        CHECK(t.empty());
        CHECK(!t.sample(0.5f).has_value());
        CHECK(!t.sample_step(0.5f).has_value());
        CHECK(!t.sample_catmull(0.5f).has_value());
        CHECK_NEAR(t.sample_scalar(0.5f, 42.0f), 42.0f, 0.0f);
        CHECK(t.sample_vec3(0.5f, def) == def);
        CHECK(t.sample_vec3_catmull(0.5f, def) == def);
    }

    {
        // Single scalar key: clamped everywhere, never returns a vec3.
        EffectTrack t = makeTrack(TrackType::Alpha, {mkScalar(1, 0.25f, 0.75f)});
        for (float time : {-1.0f, 0.0f, 0.25f, 1.0f, 5.0f}) {
            auto v = t.sample(time);
            CHECK(v.has_value());
            if (v) {
                CHECK_EQ(static_cast<int>(v->components), 1);
                CHECK_NEAR(v->value[0], 0.75f, 0.0f);
                CHECK_NEAR(v->value[1], 0.0f, 0.0f);
            }
            CHECK_NEAR(t.sample_scalar(time, 42.0f), 0.75f, 0.0f);
            CHECK(t.sample_vec3(time, def) == def);
            CHECK(t.sample_vec3_catmull(time, def) == def);
            CHECK(t.sample_step(time).has_value());
            CHECK(t.sample_catmull(time).has_value());
        }
    }

    {
        // Single vec3 key.
        EffectTrack t = makeTrack(TrackType::Position, {mkVec3(3, 0.5f, 1.0f, 2.0f, 3.0f)});
        CHECK((t.sample_vec3(-10.0f, def) == std::array<float, 3>{1.0f, 2.0f, 3.0f}));
        CHECK((t.sample_vec3(10.0f, def) == std::array<float, 3>{1.0f, 2.0f, 3.0f}));
        CHECK_VEC3(t.sample_vec3(0.5f, def), 1.0f, 2.0f, 3.0f);
        CHECK_VEC3(t.sample_vec3_catmull(0.5f, def), 1.0f, 2.0f, 3.0f);
        CHECK_NEAR(t.sample_scalar(0.5f, 99.0f), 1.0f, 0.0f);
        auto v = t.sample(0.5f);
        CHECK(v.has_value());
        if (v) {
            CHECK_EQ(static_cast<int>(v->components), 3);
        }
    }

    {
        // Linear scalar: clamped to first/last key.
        EffectTrack t = makeTrack(TrackType::Alpha, {mkScalar(1, 0.0f, 0.0f), mkScalar(1, 10.0f, 100.0f)});
        CHECK_NEAR(t.sample_scalar(-5.0f, -1.0f), 0.0f, 0.0f);
        CHECK_NEAR(t.sample_scalar(0.0f, -1.0f), 0.0f, 0.0f);
        CHECK_NEAR(t.sample_scalar(2.5f, -1.0f), 25.0f, 1e-6f);
        CHECK_NEAR(t.sample_scalar(5.0f, -1.0f), 50.0f, 1e-6f);
        CHECK_NEAR(t.sample_scalar(7.5f, -1.0f), 75.0f, 1e-6f);
        CHECK_NEAR(t.sample_scalar(10.0f, -1.0f), 100.0f, 0.0f);
        CHECK_NEAR(t.sample_scalar(20.0f, -1.0f), 100.0f, 0.0f);
        auto v = t.sample(5.0f);
        CHECK(v.has_value());
        if (v) {
            CHECK_EQ(static_cast<int>(v->components), 1);
            CHECK_NEAR(v->value[0], 50.0f, 1e-6f);
        }
    }

    {
        // Linear vec3 (color): per-channel interpolation.
        EffectTrack t = makeTrack(TrackType::Color,
                                  {mkVec3(0, 1.0f, 0.0f, 0.0f, 0.0f), mkVec3(0, 3.0f, 10.0f, 20.0f, 30.0f)});
        CHECK((t.sample_vec3(0.0f, def) == std::array<float, 3>{0.0f, 0.0f, 0.0f}));
        CHECK((t.sample_vec3(1.0f, def) == std::array<float, 3>{0.0f, 0.0f, 0.0f}));
        CHECK_VEC3(t.sample_vec3(2.0f, def), 5.0f, 10.0f, 15.0f);
        CHECK((t.sample_vec3(3.0f, def) == std::array<float, 3>{10.0f, 20.0f, 30.0f}));
        CHECK((t.sample_vec3(4.0f, def) == std::array<float, 3>{10.0f, 20.0f, 30.0f}));
        CHECK_NEAR(t.sample_scalar(2.0f, -1.0f), 5.0f, 1e-6f);
        auto v = t.sample(2.0f);
        CHECK(v.has_value());
        if (v) {
            CHECK_EQ(static_cast<int>(v->components), 3);
            CHECK_NEAR(v->value[0], 5.0f, 1e-6f);
            CHECK_NEAR(v->value[1], 10.0f, 1e-6f);
            CHECK_NEAR(v->value[2], 15.0f, 1e-6f);
        }
    }

    {
        // Duplicate key times: the reference's scan uses keys[i+1].time <= t, so exact-time samples
        // pick the later duplicate and the following interval starts there.
        EffectTrack t = makeTrack(TrackType::Alpha, {mkScalar(1, 0.0f, 0.0f), mkScalar(1, 2.0f, 5.0f),
                                                     mkScalar(1, 2.0f, 9.0f), mkScalar(1, 5.0f, 10.0f)});
        CHECK_NEAR(t.sample_scalar(1.0f, -1.0f), 2.5f, 1e-6f);
        CHECK_NEAR(t.sample_scalar(2.0f, -1.0f), 9.0f, 0.0f);
        CHECK_NEAR(t.sample_scalar(3.5f, -1.0f), 9.5f, 1e-6f);
        CHECK_NEAR(t.sample_step(2.0f)->value[0], 9.0f, 0.0f);
        CHECK_NEAR(t.sample_step(1.999f)->value[0], 0.0f, 0.0f);
    }

    {
        // Malformed mixed-component track: safe, no crash.
        EffectTrack up = makeTrack(TrackType::Alpha, {mkScalar(1, 0.0f, 0.0f), mkVec3(0, 1.0f, 10.0f, 20.0f, 30.0f)});
        CHECK_NEAR(up.sample_scalar(0.5f, -1.0f), 5.0f, 1e-6f);
        CHECK(up.sample_vec3(0.5f, def) == def);
        EffectTrack down = makeTrack(TrackType::Color, {mkVec3(0, 0.0f, 0.0f, 0.0f, 0.0f), mkScalar(1, 1.0f, 5.0f)});
        auto v = down.sample(0.5f);
        CHECK(v.has_value());
        if (v) {
            CHECK_EQ(static_cast<int>(v->components), 3);
            CHECK_NEAR(v->value[0], 2.5f, 1e-6f);
            CHECK_NEAR(v->value[1], 2.5f, 1e-6f);
            CHECK_NEAR(v->value[2], 2.5f, 1e-6f);
        }
        CHECK_VEC3(down.sample_vec3(0.5f, def), 2.5f, 2.5f, 2.5f);
    }

    {
        // Step / hold-previous sampler.
        EffectTrack t = makeTrack(TrackType::Scale, {mkScalar(2, 0.0f, 0.0f), mkScalar(2, 1.0f, 10.0f),
                                                     mkScalar(2, 2.0f, 20.0f)});
        CHECK_NEAR(t.sample_scalar(-1.0f, -1.0f), 0.0f, 0.0f); // before first -> first
        CHECK_NEAR(t.sample_scalar(0.5f, -1.0f), 5.0f, 1e-6f); // linear baseline
        CHECK_NEAR(t.sample_step(-1.0f)->value[0], 0.0f, 0.0f);
        CHECK_NEAR(t.sample_step(0.0f)->value[0], 0.0f, 0.0f);
        CHECK_NEAR(t.sample_step(0.999f)->value[0], 0.0f, 0.0f);
        CHECK_NEAR(t.sample_step(1.0f)->value[0], 10.0f, 0.0f);
        CHECK_NEAR(t.sample_step(1.5f)->value[0], 10.0f, 0.0f);
        CHECK_NEAR(t.sample_step(2.0f)->value[0], 20.0f, 0.0f);
        CHECK_NEAR(t.sample_step(99.0f)->value[0], 20.0f, 0.0f);
    }

    {
        // Catmull-Rom (EffectTrack.sampleCatmull), scalar 4-key curve.
        EffectTrack t = makeTrack(TrackType::Scale, {mkScalar(2, 0.0f, 0.0f), mkScalar(2, 1.0f, 10.0f),
                                                     mkScalar(2, 2.0f, 20.0f), mkScalar(2, 3.0f, 15.0f)});
        CHECK_NEAR(t.sample_catmull(-1.0f)->value[0], 0.0f, 0.0f);
        CHECK_NEAR(t.sample_catmull(0.0f)->value[0], 0.0f, 0.0f);
        CHECK_NEAR(t.sample_catmull(0.25f)->value[0], 1.796875f, 1e-6f);
        CHECK_NEAR(t.sample_catmull(1.0f)->value[0], 10.0f, 0.0f);
        CHECK_NEAR(t.sample_catmull(1.5f)->value[0], 15.9375f, 1e-6f);
        CHECK_NEAR(t.sample_catmull(2.0f)->value[0], 20.0f, 0.0f);
        CHECK_NEAR(t.sample_catmull(2.5f)->value[0], 18.125f, 1e-6f);
        CHECK_NEAR(t.sample_catmull(3.0f)->value[0], 15.0f, 0.0f);
        CHECK_NEAR(t.sample_catmull(9.0f)->value[0], 15.0f, 0.0f);
    }

    {
        // Catmull-Rom with only 2 keys: endpoints duplicated. This is an S-shaped curve
        // (not linear): 0.5*((2*p0) + (-p0+p1)*w + (4*p1-p0-p1)*w^2 + (-3*p1+p0)*w^3).
        EffectTrack scalar = makeTrack(TrackType::Alpha, {mkScalar(1, 0.0f, 0.0f), mkScalar(1, 1.0f, 10.0f)});
        CHECK_NEAR(scalar.sample_catmull(0.5f)->value[0], 5.0f, 1e-6f);
        CHECK_NEAR(scalar.sample_catmull(0.25f)->value[0], 2.03125f, 1e-6f);
        CHECK_NEAR(scalar.sample_catmull(0.75f)->value[0], 7.96875f, 1e-6f);

        // vec3 data lying on a line: interior 4-key spans reproduce the line exactly,
        // while the two end spans (duplicated endpoints) bend slightly.
        EffectTrack vec = makeTrack(TrackType::Position,
                                    {mkVec3(3, 0.0f, 0.0f, 0.0f, 0.0f), mkVec3(3, 1.0f, 1.0f, 1.0f, 2.0f),
                                     mkVec3(3, 2.0f, 2.0f, 2.0f, 4.0f), mkVec3(3, 3.0f, 3.0f, 3.0f, 6.0f)});
        CHECK_VEC3(vec.sample_vec3_catmull(1.5f, def), 1.5f, 1.5f, 3.0f);
        CHECK_VEC3(vec.sample_vec3_catmull(0.25f, def), 0.1796875f, 0.1796875f, 0.359375f);
        CHECK_VEC3(vec.sample_vec3_catmull(2.75f, def), 2.8203125f, 2.8203125f, 5.640625f);
        CHECK_VEC3(vec.sample_vec3_catmull(-1.0f, def), 0.0f, 0.0f, 0.0f);
        CHECK_VEC3(vec.sample_vec3_catmull(5.0f, def), 3.0f, 3.0f, 6.0f);
        // Linear sampler still interpolates linearly on the same keys.
        CHECK_VEC3(vec.sample_vec3(1.5f, def), 1.5f, 1.5f, 3.0f);
        // Scalar track through the vec3 helper falls back to the default.
        CHECK(scalar.sample_vec3_catmull(0.5f, def) == def);
    }
}

// ---------------------------------------------------------------------------------------
// 2. Synthetic PTC tests
// ---------------------------------------------------------------------------------------
PtcEmitterSpec richPtcEmitter() {
    PtcEmitterSpec a;
    a.generate_count = 25;
    a.life_duration = 90;
    a.beginning_time = 5;
    a.speed_min = 1.25f;
    a.speed_max = 3.75f;
    a.initiate_launch = {0.5f, 0.25f, -0.125f, 1.5f};
    a.fall_speed = 2.5f;
    a.fall_vector = {0.125f, -1.0f, 0.5f};
    a.rotate_start = -10.0f;
    a.rotate_end = 350.0f;
    a.oppose_time = 0.6f;
    a.oppose_scale = 0.25f;
    a.texture_repeat = 3.5f;
    a.random_seed = 0xDEADBEEFu;
    a.use_random_spin = true;
    a.blend_op = 1;
    a.src_blend = 4;
    a.dest_blend = 5;
    a.disregard_trace_pos = true;
    a.use_bump_effect_texture = true;
    a.texture_name = "  tex/a.dds  ";
    a.use_y_billboard = true;
    a.use_time_random_seed = true;
    a.inner = {1.5f, 2.5f, 3.5f};
    a.outer = {4.5f, 5.5f, 6.5f};
    a.size_adjust_rate = 12;
    a.use_rotate_by_dir = 1;
    a.option_mid = 7;
    a.option_low = 3;
    a.color = {{0, 0.0f, {1.0f, 0.5f, 0.25f}}, {0, 1.0f, {0.0f, 0.25f, 0.75f}}};
    a.alpha = {{1, 0.0f, {1.0f, 0.0f, 0.0f}}, {1, 1.0f, {0.25f, 0.0f, 0.0f}}};
    a.scale = {{2, 0.0f, {0.5f, 0.0f, 0.0f}}, {2, 1.0f, {2.0f, 0.0f, 0.0f}}};
    return a;
}

void testPtcSynthetic() {
    std::cout << "[2] PTC synthetic / edge / malformed\n";
    const PtcEmitterSpec a = richPtcEmitter();
    PtcEmitterSpec b = a;
    b.generate_count = 3;
    b.option_mid = 9;
    b.option_low = 2;
    b.alpha.clear();
    b.color = {{0, 0.0f, {1.0f, 1.0f, 1.0f}}};
    b.scale = {{2, 0.0f, {1.0f, 0.0f, 0.0f}}};
    b.texture_name = "tex/b.dds";

    // --- v13 with two emitters, full field verification.
    {
        const std::vector<std::uint8_t> bytes = buildPtc(13, {a, b});
        auto f = MUST_PTC(bytes);
        if (f) {
            CHECK_EQ(f->magic, std::string("Eternity Engine Particle File"));
            CHECK_EQ(f->version, 13);
            CHECK_EQ(f->emitter_count, 2);
            CHECK_EQ(f->emitters.size(), std::size_t{2});
            CHECK_EQ(f->file_size, bytes.size());
            CHECK_EQ(f->bytes_consumed, bytes.size());
            CHECK(f->exact_size());
            CHECK_NEAR(f->bounding_box[0], -1.0f, 0.0f);
            CHECK_NEAR(f->bounding_box[1], -2.0f, 0.0f);
            CHECK_NEAR(f->bounding_box[2], -3.0f, 0.0f);
            CHECK_NEAR(f->bounding_box[3], 10.0f, 0.0f);
            CHECK_NEAR(f->bounding_box[4], 20.0f, 0.0f);
            CHECK_NEAR(f->bounding_box[5], 30.0f, 0.0f);

            const PtcEmitter& e = f->emitters[0];
            CHECK_EQ(e.generate_count, 25);
            CHECK_EQ(e.life_duration, 90);
            CHECK_EQ(e.beginning_time, 5);
            CHECK_NEAR(e.speed_min, 1.25f, 0.0f);
            CHECK_NEAR(e.speed_max, 3.75f, 0.0f);
            CHECK_NEAR(e.initiate_launch[0], 0.5f, 0.0f);
            CHECK_NEAR(e.initiate_launch[1], 0.25f, 0.0f);
            CHECK_NEAR(e.initiate_launch[2], -0.125f, 0.0f);
            CHECK_NEAR(e.initiate_launch[3], 1.5f, 0.0f);
            CHECK_NEAR(e.fall_speed, 2.5f, 0.0f);
            CHECK_NEAR(e.fall_vector[0], 0.125f, 0.0f);
            CHECK_NEAR(e.fall_vector[1], -1.0f, 0.0f);
            CHECK_NEAR(e.fall_vector[2], 0.5f, 0.0f);
            CHECK_NEAR(e.rotate_start, -10.0f, 0.0f);
            CHECK_NEAR(e.rotate_end, 350.0f, 0.0f);
            CHECK_NEAR(e.oppose_time, 0.6f, 0.0f);
            CHECK_NEAR(e.oppose_scale, 0.25f, 0.0f);
            CHECK_NEAR(e.texture_repeat, 3.5f, 0.0f);
            CHECK_EQ(e.random_seed, 0xDEADBEEFu);
            CHECK(e.use_random_spin);
            CHECK_EQ(e.blend_op, 1);
            CHECK_EQ(e.src_blend, 4);
            CHECK_EQ(e.dest_blend, 5);
            CHECK(e.disregard_trace_pos);
            CHECK(e.use_bump_effect_texture);
            CHECK_EQ(e.texture_name, std::string("tex/a.dds")); // trimmed and cut at first NUL
            CHECK(e.use_y_billboard);
            CHECK(e.use_time_random_seed);
            CHECK_NEAR(e.start_inner_radius[0], 1.5f, 0.0f);
            CHECK_NEAR(e.start_inner_radius[1], 2.5f, 0.0f);
            CHECK_NEAR(e.start_inner_radius[2], 3.5f, 0.0f);
            CHECK_NEAR(e.start_outer_radius[0], 4.5f, 0.0f);
            CHECK_NEAR(e.start_outer_radius[1], 5.5f, 0.0f);
            CHECK_NEAR(e.start_outer_radius[2], 6.5f, 0.0f);
            CHECK_EQ(e.size_adjust_rate, 12);
            CHECK_EQ(e.use_rotate_by_dir, 1);
            CHECK_EQ(e.option_count_mid, 7);
            CHECK_EQ(e.option_count_low, 3);

            CHECK(e.color_track.expected_type == TrackType::Color);
            CHECK(e.alpha_track.expected_type == TrackType::Alpha);
            CHECK(e.scale_track.expected_type == TrackType::Scale);
            CHECK_EQ(e.color_track.keys.size(), std::size_t{2});
            CHECK_EQ(e.color_track.keys[0].value_type, 0u);
            CHECK_EQ(static_cast<int>(e.color_track.keys[0].components), 3);
            CHECK_NEAR(e.color_track.keys[0].time, 0.0f, 0.0f);
            CHECK_NEAR(e.color_track.keys[0].value[0], 1.0f, 0.0f);
            CHECK_NEAR(e.color_track.keys[0].value[1], 0.5f, 0.0f);
            CHECK_NEAR(e.color_track.keys[0].value[2], 0.25f, 0.0f);
            CHECK_EQ(e.color_track.keys[1].value_type, 0u);
            CHECK_NEAR(e.color_track.keys[1].time, 1.0f, 0.0f);
            CHECK_NEAR(e.color_track.keys[1].value[0], 0.0f, 0.0f);
            CHECK_NEAR(e.color_track.keys[1].value[1], 0.25f, 0.0f);
            CHECK_NEAR(e.color_track.keys[1].value[2], 0.75f, 0.0f);
            CHECK_EQ(e.alpha_track.keys[1].value_type, 1u);
            CHECK_EQ(static_cast<int>(e.alpha_track.keys[1].components), 1);
            CHECK_NEAR(e.alpha_track.keys[1].value[0], 0.25f, 0.0f);
            CHECK_NEAR(e.scale_track.keys[0].value[0], 0.5f, 0.0f);
            CHECK_NEAR(e.scale_track.keys[1].value[0], 2.0f, 0.0f);
            CHECK(e.has_complete_tracks());

            auto c = e.color_track.sample(0.5f);
            CHECK(c.has_value());
            if (c) {
                CHECK_EQ(static_cast<int>(c->components), 3);
                CHECK_NEAR(c->value[0], 0.5f, 1e-6f);
                CHECK_NEAR(c->value[1], 0.375f, 1e-6f);
                CHECK_NEAR(c->value[2], 0.5f, 1e-6f);
            }
            CHECK_VEC3(e.color_track.sample_vec3(0.5f, {9.0f, 9.0f, 9.0f}), 0.5f, 0.375f, 0.5f);
            CHECK_NEAR(e.alpha_track.sample_scalar(0.5f, 9.0f), 0.625f, 1e-6f);
            CHECK_NEAR(e.scale_track.sample_scalar(0.5f, 9.0f), 1.25f, 1e-6f);

            const PtcEmitter& e2 = f->emitters[1];
            CHECK_EQ(e2.generate_count, 3);
            CHECK_EQ(e2.texture_name, std::string("tex/b.dds"));
            CHECK_EQ(e2.alpha_track.keys.size(), std::size_t{0});
            CHECK_EQ(e2.color_track.keys.size(), std::size_t{1});
            CHECK_EQ(e2.scale_track.keys.size(), std::size_t{1});
            CHECK(!e2.has_complete_tracks());
            CHECK_NEAR(e2.alpha_track.sample_scalar(0.5f, 7.0f), 7.0f, 0.0f);
            CHECK_EQ(e2.option_count_mid, 9);
            CHECK_EQ(e2.option_count_low, 2);
        }
    }

    // --- Version gates: v10 / v11 / v12.
    for (std::int32_t ver : {10, 11, 12}) {
        const std::vector<std::uint8_t> bytes = buildPtc(ver, {a});
        auto f = MUST_PTC(bytes);
        if (f) {
            CHECK_EQ(f->version, ver);
            CHECK_EQ(f->emitters.size(), std::size_t{1});
            CHECK(f->exact_size());
            if (f->emitters.size() == 1) {
                const PtcEmitter& e = f->emitters[0];
                // Base fields are identical in every version.
                CHECK_EQ(e.generate_count, 25);
                CHECK_EQ(e.life_duration, 90);
                CHECK_EQ(e.beginning_time, 5);
                CHECK_NEAR(e.speed_max, 3.75f, 0.0f);
                CHECK_NEAR(e.initiate_launch[3], 1.5f, 0.0f);
                CHECK_NEAR(e.fall_vector[1], -1.0f, 0.0f);
                CHECK_EQ(e.texture_name, std::string("tex/a.dds"));
                CHECK(e.use_random_spin);
                CHECK_EQ(e.blend_op, 1);
                CHECK_EQ(e.src_blend, 4);
                CHECK_EQ(e.dest_blend, 5);
                CHECK(e.disregard_trace_pos);
                CHECK(e.use_bump_effect_texture);
                CHECK(e.use_y_billboard);
                CHECK(e.has_complete_tracks());
                CHECK_EQ(e.alpha_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.scale_track.keys.size(), std::size_t{2});

                if (ver >= 11) {
                    CHECK(e.use_time_random_seed);
                    CHECK_NEAR(e.start_inner_radius[0], 1.5f, 0.0f);
                    CHECK_NEAR(e.start_inner_radius[2], 3.5f, 0.0f);
                    CHECK_NEAR(e.start_outer_radius[1], 5.5f, 0.0f);
                    CHECK_EQ(e.size_adjust_rate, 12);
                    CHECK_EQ(e.use_rotate_by_dir, 1);
                } else {
                    // Bytes 364..1024 are 0xAB junk in the v10 file and must be ignored.
                    CHECK(!e.use_time_random_seed);
                    CHECK_NEAR(e.start_inner_radius[0], 0.0f, 0.0f);
                    CHECK_NEAR(e.start_inner_radius[1], 0.0f, 0.0f);
                    CHECK_NEAR(e.start_inner_radius[2], 0.0f, 0.0f);
                    CHECK_NEAR(e.start_outer_radius[0], 0.0f, 0.0f);
                    CHECK_NEAR(e.start_outer_radius[1], 0.0f, 0.0f);
                    CHECK_NEAR(e.start_outer_radius[2], 0.0f, 0.0f);
                    CHECK_EQ(e.size_adjust_rate, 0);
                    CHECK_EQ(e.use_rotate_by_dir, 0);
                }
                if (ver >= 12) {
                    CHECK_EQ(e.option_count_mid, 7);
                    CHECK_EQ(e.option_count_low, 3);
                } else {
                    // v10/v11: copies generateCount; bytes 400.. are junk and must be ignored.
                    CHECK_EQ(e.option_count_mid, e.generate_count);
                    CHECK_EQ(e.option_count_low, e.generate_count);
                }
            }
        }
    }

    // --- "0.1" banner suffix accepted (client strstr check).
    {
        const std::vector<std::uint8_t> bytes = buildPtc(12, {a}, std::numeric_limits<std::int32_t>::min(),
                                                         "Eternity Engine Particle File 0.1");
        auto f = MUST_PTC(bytes);
        if (f) {
            CHECK_EQ(f->magic, std::string("Eternity Engine Particle File 0.1"));
            CHECK_EQ(f->version, 12);
            CHECK(f->exact_size());
        }
    }

    // --- Zero / negative emitter counts (Math.max(0, emitterCount)).
    {
        auto f0 = MUST_PTC(buildPtc(12, {}));
        if (f0) {
            CHECK_EQ(f0->emitter_count, 0);
            CHECK_EQ(f0->emitters.size(), std::size_t{0});
            CHECK_EQ(f0->bytes_consumed, std::size_t{1024});
            CHECK(f0->exact_size());
        }
        auto fNeg = MUST_PTC(buildPtc(12, {}, -5));
        if (fNeg) {
            CHECK_EQ(fNeg->emitter_count, -5);
            CHECK_EQ(fNeg->emitters.size(), std::size_t{0});
            CHECK_EQ(fNeg->bytes_consumed, std::size_t{1024});
            CHECK(fNeg->exact_size());
        }
        auto fMin = MUST_PTC(buildPtc(12, {}, std::numeric_limits<std::int32_t>::min() + 1));
        if (fMin) {
            CHECK_EQ(fMin->emitter_count, std::numeric_limits<std::int32_t>::min() + 1);
            CHECK_EQ(fMin->emitters.size(), std::size_t{0});
            CHECK(fMin->exact_size());
        }
    }

    // --- Trailing bytes are allowed and reported via exact_size().
    {
        std::vector<std::uint8_t> bytes = buildPtc(13, {a});
        const std::size_t declared = bytes.size();
        for (std::uint8_t v : {std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}, std::uint8_t{4},
                               std::uint8_t{5}}) {
            bytes.push_back(v);
        }
        auto f = MUST_PTC(bytes);
        if (f) {
            CHECK_EQ(f->file_size, bytes.size());
            CHECK_EQ(f->bytes_consumed, declared);
            CHECK(!f->exact_size());
            CHECK_EQ(f->emitters.size(), std::size_t{1});
        }
    }

    // --- Negative track key count -> empty track (reference), remaining tracks still parsed.
    {
        PtcEmitterSpec n = a;
        n.negative_color_count = true;
        const std::vector<std::uint8_t> bytes = buildPtc(12, {n});
        auto f = MUST_PTC(bytes);
        if (f) {
            CHECK(f->emitters[0].color_track.empty());
            CHECK_EQ(f->emitters[0].alpha_track.keys.size(), std::size_t{2});
            CHECK_EQ(f->emitters[0].scale_track.keys.size(), std::size_t{2});
            CHECK_NEAR(f->emitters[0].alpha_track.keys[1].value[0], 0.25f, 0.0f);
            CHECK(!f->emitters[0].has_complete_tracks());
            CHECK(f->exact_size());
        }
    }

    // --- Malformed / truncated PTC inputs (must return errors, never crash).
    expectPtcError({}, "empty", "too short");
    expectPtcError(std::vector<std::uint8_t>(100, 0), "100 zero bytes", "too short");
    expectPtcError(std::vector<std::uint8_t>(1023, 0), "1023 zero bytes", "too short");
    expectPtcError(std::vector<std::uint8_t>(1024, 0), "1024 zero bytes (no banner)", "banner");
    expectPtcError(buildPtc(12, {}, std::numeric_limits<std::int32_t>::min(), "Eternity Engine Effect File"),
                   "EFF banner in PTC", "banner");

    {
        std::vector<std::uint8_t> bytes = buildPtc(12, {a});
        std::vector<std::uint8_t> truncated(bytes.begin(), bytes.begin() + 1024 + 500);
        expectPtcError(truncated, "truncated emitter block", "emitter count");

        std::vector<std::uint8_t> truncated2(bytes.begin(), bytes.begin() + 1024 + 1024 + 2);
        expectPtcError(truncated2, "truncated track count", "emitter count");

        std::vector<std::uint8_t> truncated3(bytes.begin(), bytes.end() - 1);
        expectPtcError(truncated3, "truncated last key", "key count");

        std::vector<std::uint8_t> noTracks(bytes.begin(), bytes.begin() + 1024 + 1024);
        expectPtcError(noTracks, "missing all tracks", "emitter count");

        std::vector<std::uint8_t> onlyColor(bytes.begin(), bytes.begin() + 1024 + 1024 + 4 + 2 * 20);
        expectPtcError(onlyColor, "missing alpha/scale tracks", "EOF");
    }
    expectPtcError(buildPtc(12, {}, 100000000), "huge emitter count", "emitter count");
    expectPtcError(buildPtc(12, {}, 1), "count 1, no emitter data", "emitter count");
    {
        Writer w;
        w.zeros(1024);
        w.i32(0x7FFFFFFF); // color track count, implausible
        w.zeros(32);       // enough trailing bytes to pass the emitter-count sanity check
        expectPtcError(buildRawPtc(12, 1, w.b), "huge track count", "key count");
    }
    {
        // 1 vec3 key needs 20 bytes after the count; provide 16 -> EOF while reading the key.
        Writer w;
        w.zeros(1024);
        w.i32(1);
        w.u32(0);
        w.f32(0.0f);
        w.f32(1.0f);
        w.f32(2.0f); // third float missing
        expectPtcError(buildRawPtc(12, 1, w.b), "truncated vec3 key payload", "EOF");
    }
    {
        // Complete scalar color key, then missing alpha/scale track counts -> EOF.
        Writer w;
        w.zeros(1024);
        w.i32(1);
        w.u32(1);
        w.f32(0.0f);
        w.f32(0.5f);
        expectPtcError(buildRawPtc(12, 1, w.b), "missing tracks after complete color", "EOF");
    }
    {
        // Negative color count -> empty track, followed by two empty tracks: valid file.
        Writer w;
        w.zeros(1024);
        w.i32(-1);
        w.i32(0);
        w.i32(0);
        auto f = MUST_PTC(buildRawPtc(11, 1, w.b));
        if (f) {
            CHECK(f->emitters[0].color_track.empty());
            CHECK(f->emitters[0].alpha_track.empty());
            CHECK(f->emitters[0].scale_track.empty());
            CHECK(!f->emitters[0].has_complete_tracks());
            CHECK(f->exact_size());
        }
    }
}

// ---------------------------------------------------------------------------------------
// 3. Synthetic EFF tests
// ---------------------------------------------------------------------------------------
ElementSpec richMeshSpec() {
    ElementSpec m;
    m.type = 0;
    m.comment = "  look_mesh.skn - 1  ";
    m.name = "  look_mesh.skn  ";
    m.start = 5;
    m.end = 40;
    m.y_order = 1;
    m.pos_interp = 1;
    m.color = {{0, 0.0f, {1.0f, 1.0f, 1.0f}}, {0, 1.0f, {1.0f, 0.5f, 0.25f}}};
    m.alpha = {{1, 0.0f, {1.0f, 0.0f, 0.0f}}, {1, 1.0f, {0.25f, 0.0f, 0.0f}}};
    m.scale = {{2, 0.0f, {2.0f, 0.0f, 0.0f}}, {2, 1.0f, {4.0f, 0.0f, 0.0f}}};
    m.pos = {{3, 0.0f, {0.0f, 0.0f, 0.0f}}, {3, 10.0f, {10.0f, 20.0f, 30.0f}}};
    m.rot = {{4, 0.0f, {0.0f, 0.0f, 0.0f}}, {4, 30.0f, {45.0f, 90.0f, 180.0f}}};
    m.loop_count_ratio = 1.5f;
    m.view_axis = 1;
    m.fixed_axis = 4;
    m.blend_op = 2;
    m.src_blend = 6;
    m.dest_blend = 7;
    m.cull_mode = 1;
    m.tiling_mode = 1;
    m.z_write_mode = 1;
    m.scale_x = {1.0f, 0.5f};
    m.scale_y = {1.0f, 0.75f};
    m.scale_z = {1.0f, 1.25f};
    m.legacy_indices = {-1, 7, -1, -1};
    m.legacy_table_type = 2;
    m.legacy_values = {1.0f, 3.0f};
    return m;
}

ElementSpec particleSpec() {
    ElementSpec p;
    p.type = 1;
    p.comment = "launcher.ptc - 2";
    p.name = "launcher.ptc";
    p.start = 10;
    p.end = 50;
    p.y_order = 2;
    p.pos_interp = 0;
    p.iterate = 4;
    p.loop = 2;
    p.stop = 3;
    return p;
}

ElementSpec pointLightSpec() {
    ElementSpec l;
    l.type = 2;
    l.comment = "light - 1";
    l.name = "light";
    l.start = 0;
    l.end = 20;
    l.default_range = 321;
    return l;
}

void testEffSynthetic() {
    std::cout << "[3] EFF synthetic / version gates / edge / malformed\n";
    const ElementSpec m = richMeshSpec();
    const ElementSpec p = particleSpec();
    const ElementSpec l = pointLightSpec();

    // --- v14: mesh + particle + pointlight (pointlight has no extra bytes in v12+).
    {
        EffSpec spec;
        spec.version = 14;
        spec.banner = "Eternity Engine Effect File";
        spec.refs = {{0, "  Skin/Look_Mesh.skn  "}, {1, "Particle/Launcher.ptc"}};
        spec.total_frame = 120;
        spec.elements = {m, p, l};
        const std::vector<std::uint8_t> bytes = buildEff(spec);
        auto f = MUST_EFF(bytes);
        if (f) {
            CHECK_EQ(f->magic, std::string("Eternity Engine Effect File"));
            CHECK_EQ(f->version, 14);
            CHECK_EQ(f->file_size, bytes.size());
            CHECK_EQ(f->bytes_consumed, bytes.size());
            CHECK(f->exact_size());
            CHECK_EQ(f->resources.size(), std::size_t{2});
            if (f->resources.size() == 2) {
                CHECK_EQ(f->resources[0].type, 0);
                CHECK_EQ(f->resources[0].file_name, std::string("Skin/Look_Mesh.skn"));
                CHECK_EQ(f->resources[1].type, 1);
                CHECK_EQ(f->resources[1].file_name, std::string("Particle/Launcher.ptc"));
            }
            CHECK_EQ(f->total_frame, 120);
            CHECK_EQ(f->elements.size(), std::size_t{3});
            if (f->elements.size() == 3) {
                const EffElement& e = f->elements[0];
                CHECK(e.is_mesh());
                CHECK(!e.is_particle());
                CHECK(!e.is_point_light());
                CHECK_EQ(e.type, EFF_TYPE_MESH);
                CHECK_EQ(e.comment_name, std::string("look_mesh.skn - 1"));
                CHECK_EQ(e.file_name, std::string("look_mesh.skn"));
                CHECK_EQ(e.start_frame, 5);
                CHECK_EQ(e.end_frame, 40);
                CHECK_EQ(e.y_order, 1);
                CHECK_EQ(e.pos_interp, 1);
                CHECK(e.color_track.expected_type == TrackType::Color);
                CHECK(e.alpha_track.expected_type == TrackType::Alpha);
                CHECK(e.scale_track.expected_type == TrackType::Scale);
                CHECK(e.position_track.expected_type == TrackType::Position);
                CHECK(e.rotation_track.expected_type == TrackType::Rotation);
                CHECK_EQ(e.color_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.alpha_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.scale_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.position_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.rotation_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.color_track.keys[0].value_type, 0u);
                CHECK_EQ(e.alpha_track.keys[0].value_type, 1u);
                CHECK_EQ(e.scale_track.keys[0].value_type, 2u);
                CHECK_EQ(e.position_track.keys[0].value_type, 3u);
                CHECK_EQ(e.rotation_track.keys[0].value_type, 4u);
                CHECK_EQ(static_cast<int>(e.color_track.keys[0].components), 3);
                CHECK_EQ(static_cast<int>(e.alpha_track.keys[0].components), 1);
                CHECK_EQ(static_cast<int>(e.scale_track.keys[0].components), 1);
                CHECK_EQ(static_cast<int>(e.position_track.keys[0].components), 3);
                CHECK_EQ(static_cast<int>(e.rotation_track.keys[0].components), 3);
                CHECK_NEAR(e.position_track.keys[1].time, 10.0f, 0.0f);
                CHECK_NEAR(e.rotation_track.keys[1].value[2], 180.0f, 0.0f);

                CHECK_VEC3(e.color_track.sample_vec3(0.5f, {9, 9, 9}), 1.0f, 0.75f, 0.625f);
                CHECK_NEAR(e.alpha_track.sample_scalar(0.5f, 9.0f), 0.625f, 1e-6f);
                CHECK_NEAR(e.scale_track.sample_scalar(0.5f, 9.0f), 3.0f, 1e-6f);
                CHECK_VEC3(e.position_track.sample_vec3(4.0f, {9, 9, 9}), 4.0f, 8.0f, 12.0f);
                CHECK_VEC3(e.position_track.sample_vec3_catmull(4.0f, {9, 9, 9}), 3.76f, 7.52f, 11.28f);
                CHECK_VEC3(e.rotation_track.sample_vec3(15.0f, {9, 9, 9}), 22.5f, 45.0f, 90.0f);

                // Mesh extras for v14.
                CHECK_NEAR(e.loop_count_ratio, 0.0f, 0.0f); // version < 11 only
                CHECK_EQ(e.view_axis, 1);
                CHECK_EQ(e.fixed_axis, 4);
                CHECK_EQ(e.blend_op, 2);
                CHECK_EQ(e.src_blend, 6);
                CHECK_EQ(e.dest_blend, 7);
                CHECK_EQ(e.cull_mode, 1);   // v13+
                CHECK_EQ(e.tiling_mode, 1); // v14+
                CHECK_EQ(e.z_write_mode, 1);
                CHECK(e.has_scale_axis_tracks);
                CHECK_EQ(e.scale_axis_tracks[0].expected_type == TrackType::Scale, true);
                for (const EffectTrack& t : e.scale_axis_tracks) {
                    CHECK_EQ(t.keys.size(), std::size_t{2});
                    CHECK_EQ(t.keys[0].value_type, 2u);
                    CHECK_NEAR(t.keys[0].time, 0.0f, 0.0f);
                }
                CHECK_NEAR(e.scale_axis_tracks[0].sample_scalar(0.5f, 0.0f), 0.75f, 1e-6f);
                CHECK_NEAR(e.scale_axis_tracks[1].sample_scalar(0.5f, 0.0f), 0.875f, 1e-6f);
                CHECK_NEAR(e.scale_axis_tracks[2].sample_scalar(0.5f, 0.0f), 1.125f, 1e-6f);
                CHECK(e.legacy_slots.empty());
                CHECK_EQ(e.default_range, 0);

                CHECK(!e.active_at(4));
                CHECK(e.active_at(5));
                CHECK(e.active_at(39));
                CHECK(!e.active_at(40));
                CHECK(!e.active_at(41));

                const EffElement& pe = f->elements[1];
                CHECK(pe.is_particle());
                CHECK(!pe.is_mesh());
                CHECK_EQ(pe.comment_name, std::string("launcher.ptc - 2"));
                CHECK_EQ(pe.file_name, std::string("launcher.ptc"));
                CHECK_EQ(pe.start_frame, 10);
                CHECK_EQ(pe.end_frame, 50);
                CHECK_EQ(pe.y_order, 2);
                CHECK_EQ(pe.pos_interp, 0);
                CHECK_EQ(pe.iterate, 4);
                CHECK_EQ(pe.loop, 2);
                CHECK_EQ(pe.stop, 3);
                CHECK_EQ(pe.view_axis, 0);
                CHECK_EQ(pe.cull_mode, 0);
                CHECK_EQ(pe.tiling_mode, 0);
                CHECK_EQ(pe.z_write_mode, 0);
                CHECK(!pe.has_scale_axis_tracks);
                CHECK(pe.legacy_slots.empty());
                CHECK_EQ(pe.scale_track.keys.size(), std::size_t{2});
                CHECK_EQ(pe.color_track.keys.size(), std::size_t{2});

                const EffElement& le = f->elements[2];
                CHECK(le.is_point_light());
                CHECK_EQ(le.file_name, std::string("light"));
                CHECK_EQ(le.start_frame, 0);
                CHECK_EQ(le.end_frame, 20);
                CHECK_EQ(le.default_range, 0); // not read for v12+
                CHECK_EQ(le.iterate, 0);
            }
        }
    }

    // --- v13 / v12: mesh version gates.
    for (std::int32_t ver : {13, 12}) {
        EffSpec spec;
        spec.version = ver;
        spec.refs = {{0, "look_mesh.skn"}};
        spec.total_frame = 80;
        spec.elements = {m, p};
        const std::vector<std::uint8_t> bytes = buildEff(spec);
        auto f = MUST_EFF(bytes);
        if (f) {
            CHECK_EQ(f->version, ver);
            CHECK(f->exact_size());
            CHECK_EQ(f->elements.size(), std::size_t{2});
            if (f->elements.size() == 2) {
                const EffElement& e = f->elements[0];
                CHECK_EQ(e.view_axis, 1);
                CHECK_EQ(e.fixed_axis, 4);
                CHECK_EQ(e.blend_op, 2);
                CHECK_EQ(e.src_blend, 6);
                CHECK_EQ(e.dest_blend, 7);
                CHECK_EQ(e.cull_mode, ver >= 13 ? 1 : 0);
                CHECK_EQ(e.tiling_mode, 0);
                CHECK_EQ(e.z_write_mode, 1);
                CHECK(e.has_scale_axis_tracks);
                CHECK_NEAR(e.scale_axis_tracks[2].sample_scalar(0.5f, 0.0f), 1.125f, 1e-6f);
                CHECK(e.legacy_slots.empty());
                CHECK_NEAR(e.loop_count_ratio, 0.0f, 0.0f);
                CHECK_EQ(f->elements[1].iterate, 4);
            }
        }
    }

    // --- v11: no loopCountRatio, no zWrite/scale-axis tracks, no legacy slots, no cull/tiling.
    {
        EffSpec spec;
        spec.version = 11;
        spec.banner = "Eternity Engine Effect File 0.1";
        spec.refs = {{0, "look_mesh.skn"}};
        spec.total_frame = 66;
        spec.elements = {m, p};
        const std::vector<std::uint8_t> bytes = buildEff(spec);
        auto f = MUST_EFF(bytes);
        if (f) {
            CHECK_EQ(f->version, 11);
            CHECK_EQ(f->magic, std::string("Eternity Engine Effect File 0.1"));
            CHECK(f->exact_size());
            CHECK_EQ(f->elements.size(), std::size_t{2});
            if (f->elements.size() == 2) {
                const EffElement& e = f->elements[0];
                CHECK_NEAR(e.loop_count_ratio, 0.0f, 0.0f);
                CHECK_EQ(e.view_axis, 1);
                CHECK_EQ(e.fixed_axis, 4);
                CHECK_EQ(e.blend_op, 2);
                CHECK_EQ(e.src_blend, 6);
                CHECK_EQ(e.dest_blend, 7);
                CHECK_EQ(e.cull_mode, 0);
                CHECK_EQ(e.tiling_mode, 0);
                CHECK_EQ(e.z_write_mode, 0);
                CHECK(!e.has_scale_axis_tracks);
                CHECK(e.scale_axis_tracks[0].empty());
                CHECK(e.legacy_slots.empty());
                CHECK_EQ(f->elements[1].iterate, 4);
                CHECK_EQ(f->elements[1].loop, 2);
            }
        }
    }

    // --- v10 legacy layout: 32-byte names, 76-byte refs, top block, mesh legacy slots, pointlight range.
    {
        EffSpec spec;
        spec.version = 10;
        spec.banner = "Eternity Engine Effect File 0.1";
        spec.refs = {{0, "legacy.skn"}, {2, "ignored ref"}};
        spec.total_frame = 100;
        spec.elements = {m, p, l};
        const std::vector<std::uint8_t> bytes = buildEff(spec);
        auto f = MUST_EFF(bytes);
        if (f) {
            CHECK_EQ(f->version, 10);
            CHECK_EQ(f->magic, std::string("Eternity Engine Effect File 0.1"));
            CHECK(f->exact_size());
            CHECK_EQ(f->resources.size(), std::size_t{2});
            if (f->resources.size() == 2) {
                CHECK_EQ(f->resources[0].type, 0);
                CHECK_EQ(f->resources[0].file_name, std::string("legacy.skn"));
                CHECK_EQ(f->resources[1].type, 2);
                CHECK_EQ(f->resources[1].file_name, std::string("ignored ref"));
            }
            CHECK_EQ(f->total_frame, 100);
            CHECK_EQ(f->elements.size(), std::size_t{3});
            if (f->elements.size() == 3) {
                const EffElement& e = f->elements[0];
                CHECK_EQ(e.comment_name, std::string("look_mesh.skn - 1"));
                CHECK_EQ(e.file_name, std::string("look_mesh.skn"));
                CHECK_NEAR(e.loop_count_ratio, 1.5f, 0.0f); // version < 11
                CHECK_EQ(e.view_axis, 1);
                CHECK_EQ(e.fixed_axis, 4);
                CHECK_EQ(e.blend_op, 2);
                CHECK_EQ(e.src_blend, 6);
                CHECK_EQ(e.dest_blend, 7);
                CHECK_EQ(e.cull_mode, 0);
                CHECK_EQ(e.tiling_mode, 0);
                CHECK_EQ(e.z_write_mode, 1);
                CHECK(e.has_scale_axis_tracks);
                CHECK_NEAR(e.scale_axis_tracks[0].sample_scalar(0.5f, 0.0f), 0.75f, 1e-6f);
                CHECK_NEAR(e.scale_axis_tracks[1].sample_scalar(0.5f, 0.0f), 0.875f, 1e-6f);
                CHECK_NEAR(e.scale_axis_tracks[2].sample_scalar(0.5f, 0.0f), 1.125f, 1e-6f);
                CHECK_EQ(e.legacy_slots.size(), std::size_t{4});
                if (e.legacy_slots.size() == 4) {
                    CHECK(!e.legacy_slots[0].present());
                    CHECK(e.legacy_slots[1].present());
                    CHECK_EQ(e.legacy_slots[1].index, 7);
                    CHECK_EQ(e.legacy_slots[1].table_type, 2);
                    CHECK_EQ(e.legacy_slots[1].track.keys.size(), std::size_t{2});
                    CHECK_NEAR(e.legacy_slots[1].track.sample_scalar(0.5f, 0.0f), 2.0f, 1e-6f);
                    CHECK(!e.legacy_slots[2].present());
                    CHECK(!e.legacy_slots[3].present());
                }
                const EffElement& pe = f->elements[1];
                CHECK(pe.is_particle());
                CHECK_EQ(pe.iterate, 4);
                CHECK_EQ(pe.loop, 2);
                CHECK_EQ(pe.stop, 3);
                const EffElement& le = f->elements[2];
                CHECK(le.is_point_light());
                CHECK_EQ(le.default_range, 321); // read for version < 12
            }
        }
    }

    // --- Negative resource/element counts -> 0 (the reference clamps both).
    {
        Writer w;
        writeFixed(w, "Eternity Engine Effect File", 256);
        w.i32(14);
        w.padTo(1024);
        w.i32(-1); // resource count
        w.i32(5);  // totalFrame
        w.i32(-7); // element count
        auto f = MUST_EFF(w.b);
        if (f) {
            CHECK_EQ(f->version, 14);
            CHECK_EQ(f->resources.size(), std::size_t{0});
            CHECK_EQ(f->total_frame, 5);
            CHECK_EQ(f->elements.size(), std::size_t{0});
            CHECK(f->exact_size());
        }
    }

    // --- Zero resources/elements.
    {
        EffSpec spec;
        spec.version = 14;
        spec.refs = {};
        spec.total_frame = 5;
        spec.elements = {};
        auto f = MUST_EFF(buildEff(spec));
        if (f) {
            CHECK_EQ(f->resources.size(), std::size_t{0});
            CHECK_EQ(f->elements.size(), std::size_t{0});
            CHECK_EQ(f->total_frame, 5);
            CHECK(f->exact_size());
        }
    }

    // --- Unknown resource type is kept verbatim; unknown track value type consumes 1 float (reference).
    {
        ElementSpec u = m;
        u.comment = "unit test";
        u.name = "unit.skn";
        u.color = {{9, 0.0f, {0.25f, 0.0f, 0.0f}}};
        EffSpec spec;
        spec.version = 14;
        spec.refs = {{7, "mystery.bin"}};
        spec.total_frame = 10;
        spec.elements = {u};
        auto f = MUST_EFF(buildEff(spec));
        if (f) {
            CHECK(f->exact_size());
            CHECK_EQ(f->resources.size(), std::size_t{1});
            if (f->resources.size() == 1) {
                CHECK_EQ(f->resources[0].type, 7);
                CHECK_EQ(f->resources[0].file_name, std::string("mystery.bin"));
            }
            CHECK_EQ(f->elements.size(), std::size_t{1});
            if (f->elements.size() == 1) {
                const EffectTrack& t = f->elements[0].color_track;
                CHECK_EQ(t.keys.size(), std::size_t{1});
                if (t.keys.size() == 1) {
                    CHECK_EQ(t.keys[0].value_type, 9u);
                    CHECK_EQ(static_cast<int>(t.keys[0].components), 1);
                    CHECK_NEAR(t.keys[0].value[0], 0.25f, 0.0f);
                }
                CHECK_NEAR(t.sample_scalar(0.5f, -1.0f), 0.25f, 0.0f);
                CHECK(t.sample_vec3(0.5f, {7, 8, 9}) == (std::array<float, 3>{7, 8, 9}));
            }
        }
    }

    // --- Negative track key count -> empty track (reference), rest of the element still parsed.
    {
        ElementSpec n = m;
        n.negative_color_count = true;
        EffSpec spec;
        spec.version = 14;
        spec.refs = {};
        spec.total_frame = 30;
        spec.elements = {n};
        auto f = MUST_EFF(buildEff(spec));
        if (f) {
            CHECK(f->exact_size());
            CHECK_EQ(f->elements.size(), std::size_t{1});
            if (f->elements.size() == 1) {
                const EffElement& e = f->elements[0];
                CHECK(e.color_track.empty());
                CHECK_EQ(e.alpha_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.scale_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.position_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.rotation_track.keys.size(), std::size_t{2});
                CHECK_EQ(e.view_axis, 1);
                CHECK(e.has_scale_axis_tracks);
            }
        }
    }

    // --- Trailing bytes allowed and reported.
    {
        EffSpec spec;
        spec.version = 14;
        spec.refs = {{0, "look_mesh.skn"}};
        spec.total_frame = 30;
        spec.elements = {m};
        std::vector<std::uint8_t> bytes = buildEff(spec);
        const std::size_t declared = bytes.size();
        bytes.insert(bytes.end(), {9, 8, 7, 6, 5, 4, 3});
        auto f = MUST_EFF(bytes);
        if (f) {
            CHECK_EQ(f->file_size, bytes.size());
            CHECK_EQ(f->bytes_consumed, declared);
            CHECK(!f->exact_size());
            CHECK_EQ(f->elements.size(), std::size_t{1});
        }
    }

    // --- banner_contains direct checks (client strstr over the NUL-terminated magic).
    {
        auto bannerBytes = [](std::string_view s) {
            std::vector<std::uint8_t> v(s.begin(), s.end());
            return v;
        };
        CHECK(banner_contains(bannerBytes("Eternity Engine Effect File"), EFF_BANNER));
        CHECK(banner_contains(bannerBytes("Eternity Engine Effect File 0.1"), EFF_BANNER));
        CHECK(!banner_contains(bannerBytes("Eternity Engine Particle File"), EFF_BANNER));
        CHECK(banner_contains(bannerBytes("Eternity Engine Particle File"), PTC_BANNER));
        CHECK(banner_contains(bannerBytes("Eternity Engine Particle File 0.1"), PTC_BANNER));
        CHECK(!banner_contains(bannerBytes("Eternity Engine Effect File"), PTC_BANNER));
        CHECK(!banner_contains(bannerBytes(""), PTC_BANNER));
    }

    // --- Malformed / truncated EFF inputs.
    expectEffError({}, "empty", "too short");
    expectEffError(std::vector<std::uint8_t>(100, 0), "100 zero bytes", "too short");
    expectEffError(std::vector<std::uint8_t>(259, 0), "259 zero bytes", "too short");
    expectEffError(std::vector<std::uint8_t>(1024, 0), "1024 zero bytes (no banner)", "banner");
    {
        Writer w;
        writeFixed(w, "Eternity Engine Effect File", 256);
        w.i32(14);
        CHECK_EQ(w.b.size(), std::size_t{260});
        expectEffError(w.b, "banner+version only (260 bytes)", "past EOF");
        w.padTo(1023);
        expectEffError(w.b, "1023-byte header", "past EOF");
    }
    expectEffError(buildEff(EffSpec{12, "Eternity Engine Particle File", {}, 60, {}}), "PTC banner in EFF",
                   "banner");
    {
        // v10 header alone (1024) fails at the 528-byte legacy header skip.
        Writer w;
        writeFixed(w, "Eternity Engine Effect File", 256);
        w.i32(10);
        w.padTo(1024);
        expectEffError(w.b, "v10 header only (no legacy header)", "EOF");
        w.zeros(176); // 1200 total, still < 1552
        expectEffError(w.b, "v10 truncated legacy header (1200 bytes)", "EOF");
    }
    {
        std::vector<std::uint8_t> prefix14 = effPrefix(14);
        {
            std::vector<std::uint8_t> b = prefix14;
            Writer w;
            w.u32(0x7FFFFFFFu); // resource count
            b.insert(b.end(), w.b.begin(), w.b.end());
            expectEffError(b, "huge resource count", "resource count");
        }
        {
            std::vector<std::uint8_t> b = prefix14;
            Writer w;
            w.i32(0);       // resource count
            w.i32(60);      // totalFrame
            w.i32(0x7FFFFFFF); // element count
            b.insert(b.end(), w.b.begin(), w.b.end());
            expectEffError(b, "huge element count", "element count");
        }
        {
            std::vector<std::uint8_t> b = prefix14;
            Writer w;
            w.i32(1); // resource count
            w.i32(0); // type
            w.zeros(20); // truncated 64-byte name (caught by the min-entry-size check)
            b.insert(b.end(), w.b.begin(), w.b.end());
            expectEffError(b, "truncated resource name", "resource count");
        }
        {
            // 184 bytes after the element count pass the min-element-size sanity check
            // (>= 168) and then hit EOF part-way through the mesh extras.
            std::vector<std::uint8_t> b = prefix14;
            Writer w;
            w.i32(0);  // resource count
            w.i32(60); // totalFrame
            w.i32(1);  // element count
            w.i32(0);  // element type mesh
            w.zeros(180);
            b.insert(b.end(), w.b.begin(), w.b.end());
            expectEffError(b, "truncated element", "EOF");
        }
        {
            // Unknown element types are rejected (unlike the reference, which would keep reading base fields
            // for any type; the client skips unknown types after the type dword).
            for (std::int32_t badType : {3, -1, 99}) {
                std::vector<std::uint8_t> b = prefix14;
                Writer w;
                w.i32(0);
                w.i32(60);
                w.i32(1);
                w.i32(badType);
                w.zeros(300);
                b.insert(b.end(), w.b.begin(), w.b.end());
                expectEffError(b, "unknown element type", "unknown EFF element type");
            }
        }
    }
    {
        // Valid v14 file truncated by one byte -> EOF while reading the last key.
        EffSpec spec;
        spec.version = 14;
        spec.refs = {};
        spec.total_frame = 30;
        spec.elements = {m};
        std::vector<std::uint8_t> bytes = buildEff(spec);
        bytes.pop_back();
        expectEffError(bytes, "truncated final key", "key count");
    }
    {
        // Huge track count in a mesh element (enough trailing bytes to pass the
        // min-element-size sanity check and reach the track reader).
        Writer w;
        w.bytes(effPrefix(14));
        w.i32(0);
        w.i32(60);
        w.i32(1);
        w.i32(0);
        writeFixed(w, "c", 64);
        writeFixed(w, "n.skn", 64);
        w.i32(0);
        w.i32(10);
        w.i32(0);
        w.i32(0);
        w.i32(0x7FFFFFFF); // color track count
        w.zeros(32);
        expectEffError(w.b, "huge element track count", "key count");
    }
    {
        // 1 vec3 color key truncated part-way through its payload. Offset arithmetic:
        // header(1024) + refCount(4) + totalFrame(4) + elemCount(4) + 168 = 1204 bytes.
        // The 168 bytes after elemCount pass the min-element-size check; the color key
        // needs 20 bytes after its count but only 16 remain.
        ElementSpec one = m;
        one.color = {{0, 0.0f, {1.0f, 1.0f, 1.0f}}};
        EffSpec spec;
        spec.version = 14;
        spec.refs = {};
        spec.total_frame = 30;
        spec.elements = {one};
        std::vector<std::uint8_t> bytes = buildEff(spec);
        const std::size_t cut = 1024 + 4 + 4 + 4 + 168;
        CHECK(bytes.size() > cut);
        bytes.resize(cut);
        expectEffError(bytes, "truncated element track key payload", "EOF");
    }
    {
        // v10 mesh legacy slot present but truncated before its track.
        Writer w;
        w.bytes(effPrefix(10));
        w.i32(0); // refs
        w.fill(32, 0); // legacy top block
        w.i32(60);
        w.i32(1);
        w.i32(0); // mesh
        writeFixed(w, "c", 32);
        writeFixed(w, "n.skn", 32);
        w.i32(0);
        w.i32(10);
        w.i32(0);
        w.i32(0);
        for (int i = 0; i < 5; ++i) {
            w.i32(0); // 5 empty tracks
        }
        w.f32(1.0f); // loopCountRatio
        w.i32(0);
        w.i32(0);
        w.i32(0);
        w.i32(0);
        w.i32(0);
        w.i32(0); // zWriteMode
        for (int i = 0; i < 3; ++i) {
            w.i32(0); // 3 empty scale-axis tracks
        }
        w.i32(4); // legacy slot index != -1
        w.i32(2); // table type
        w.i32(1); // legacy track key count
        w.u32(2);
        w.f32(0.0f);
        w.u16(0); // truncated float -> key-count sanity check
        expectEffError(w.b, "truncated v10 legacy slot track", "key count");
    }
    {
        // v10 truncated legacy slot: index present but no table type.
        Writer w;
        w.bytes(effPrefix(10));
        w.i32(0);
        w.fill(32, 0);
        w.i32(60);
        w.i32(1);
        w.i32(0);
        writeFixed(w, "c", 32);
        writeFixed(w, "n.skn", 32);
        w.i32(0);
        w.i32(10);
        w.i32(0);
        w.i32(0);
        for (int i = 0; i < 5; ++i) {
            w.i32(0);
        }
        w.f32(1.0f);
        w.i32(0);
        w.i32(0);
        w.i32(0);
        w.i32(0);
        w.i32(0);
        w.i32(0);
        for (int i = 0; i < 3; ++i) {
            w.i32(0);
        }
        w.i32(4); // slot index present -> expects table type next
        expectEffError(w.b, "truncated v10 legacy slot table type", "EOF");
    }
}

// ---------------------------------------------------------------------------------------
// 4. Real fixtures: ThorHammer assets
// ---------------------------------------------------------------------------------------
std::string lowerAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return s;
}

bool endsWith(const std::string& s, std::string_view suffix) {
    return s.size() >= suffix.size() && std::string_view(s).substr(s.size() - suffix.size()) == suffix;
}

std::vector<std::uint8_t> readFile(const fs::path& p) {
    std::error_code ec;
    const auto sz = fs::file_size(p, ec);
    if (ec) {
        return {};
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(sz));
    std::ifstream in(p, std::ios::binary);
    if (!in) {
        return {};
    }
    if (!data.empty()) {
        in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!in) {
            return {};
        }
    }
    return data;
}

void testThorHammer() {
    std::cout << "[4] ThorHammer fixture directory\n";
    const fs::path dir(L"J:\\Temp\\opencode\\dn_fixtures\\thorhammer\\assets");
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        std::cout << "  SKIP: fixture directory not found: " << dir.string() << "\n";
        return;
    }
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) {
            break;
        }
        if (entry.is_regular_file(ec)) {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    int ptcFiles = 0, effFiles = 0, ptcOk = 0, effOk = 0, bad = 0;
    std::map<std::int32_t, int> ptcVersions, effVersions;
    long long ptcEmitters = 0, effElements = 0;
    int shownPtc = 0, shownEff = 0;
    for (const fs::path& p : files) {
        const std::string name = p.filename().string();
        const std::string lname = lowerAscii(name);
        if (!endsWith(lname, ".ptc") && !endsWith(lname, ".eff")) {
            continue;
        }
        const std::vector<std::uint8_t> bytes = readFile(p);
        if (endsWith(lname, ".ptc")) {
            ++ptcFiles;
            PtcParseResult r = parse_ptc(bytes);
            if (!r.ok()) {
                ++bad;
                std::cout << "  BAD PTC " << name << ": " << r.error << "\n";
                continue;
            }
            ++ptcOk;
            ++ptcVersions[r.file->version];
            ptcEmitters += static_cast<long long>(r.file->emitters.size());
            if (shownPtc < 5) {
                ++shownPtc;
                std::cout << "  PTC " << name << " v" << r.file->version
                          << " emitters=" << r.file->emitters.size()
                          << " firstTex="
                          << (r.file->emitters.empty() ? std::string("-") : r.file->emitters[0].texture_name)
                          << (r.file->exact_size() ? "" : " [trailing bytes]") << "\n";
            }
        } else {
            ++effFiles;
            EffParseResult r = parse_eff(bytes);
            if (!r.ok()) {
                ++bad;
                std::cout << "  BAD EFF " << name << ": " << r.error << "\n";
                continue;
            }
            ++effOk;
            ++effVersions[r.file->version];
            effElements += static_cast<long long>(r.file->elements.size());
            if (shownEff < 5) {
                ++shownEff;
                std::cout << "  EFF " << name << " v" << r.file->version << " frames=" << r.file->total_frame
                          << " res=" << r.file->resources.size() << " elems=" << r.file->elements.size()
                          << " first="
                          << (r.file->elements.empty() ? std::string("-") : r.file->elements[0].file_name)
                          << (r.file->exact_size() ? "" : " [trailing bytes]") << "\n";
            }
        }
    }
    std::cout << "  ThorHammer: ptcFiles=" << ptcFiles << " ptcOk=" << ptcOk << " effFiles=" << effFiles
              << " effOk=" << effOk << " bad=" << bad << " emitters=" << ptcEmitters
              << " elements=" << effElements << "\n";
    CHECK_EQ(bad, 0);
    if (ptcFiles == 15 && effFiles == 11) {
        // Matches the EffectParseTest fixture counts (15 .ptc + 11 .eff).
        CHECK_EQ(ptcOk, 15);
        CHECK_EQ(effOk, 11);
    }
    for (const auto& kv : ptcVersions) {
        std::cout << "    ptc v" << kv.first << ": " << kv.second << "\n";
    }
    for (const auto& kv : effVersions) {
        std::cout << "    eff v" << kv.first << ": " << kv.second << "\n";
    }
}

// ---------------------------------------------------------------------------------------
// 5. Client PAK corpus scan
// ---------------------------------------------------------------------------------------
struct CorpusStats {
    long long entries = 0;
    long long tombstones = 0;
    long long readErrors = 0;
    long long valid = 0;
    long long invalid = 0;
    long long exact = 0;
    long long trailing = 0;
    long long units = 0; // emitters (ptc) / elements (eff)
    std::map<std::int32_t, long long> versions;
    std::vector<std::string> errorExamples;
};

void testClientPaks(const fs::path& pakDir) {
    std::cout << "[5] Client PAK corpus scan: " << pakDir.string() << "\n";
    std::error_code ec;
    if (!fs::is_directory(pakDir, ec)) {
        std::cout << "  SKIP: PAK directory not found\n";
        return;
    }
    std::vector<fs::path> paks;
    for (const auto& entry : fs::directory_iterator(pakDir, ec)) {
        if (ec) {
            break;
        }
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        const std::string name = lowerAscii(entry.path().filename().string());
        if (endsWith(name, ".pak") && name.rfind("resource", 0) == 0) {
            paks.push_back(entry.path());
        }
    }
    std::sort(paks.begin(), paks.end());
    if (paks.empty()) {
        std::cout << "  SKIP: no Resource*.pak files found\n";
        return;
    }

    const auto startTime = std::chrono::steady_clock::now();
    CorpusStats effStats, ptcStats;
    int paksOpened = 0, pakOpenErrors = 0;
    std::vector<std::uint8_t> data;
    for (const fs::path& pakPath : paks) {
        pak::PakFile pf;
        try {
            pf = pak::PakFile::open(pakPath);
            ++paksOpened;
        } catch (const std::exception& ex) {
            ++pakOpenErrors;
            std::cout << "  PAK open error " << pakPath.filename().string() << ": " << ex.what() << "\n";
            continue;
        }
        const std::vector<std::size_t> indices = pf.effectiveEntryIndices();
        for (std::size_t idx : indices) {
            const pak::Entry& e = pf.entry(idx);
            const std::string fname = lowerAscii(std::string(e.fileName()));
            const bool isEff = endsWith(fname, ".eff");
            const bool isPtc = endsWith(fname, ".ptc");
            if (!isEff && !isPtc) {
                continue;
            }
            CorpusStats& stats = isEff ? effStats : ptcStats;
            ++stats.entries;
            if (e.isTombstone()) {
                ++stats.tombstones;
                ++stats.invalid;
                if (stats.errorExamples.size() < 5) {
                    stats.errorExamples.push_back(e.fullPath + " -> tombstone (empty entry)");
                }
                continue;
            }
            try {
                pf.readSubfile(e, data);
            } catch (const std::exception& ex) {
                ++stats.readErrors;
                ++stats.invalid;
                if (stats.errorExamples.size() < 5) {
                    stats.errorExamples.push_back(e.fullPath + " -> read error: " + ex.what());
                }
                continue;
            }
            if (isEff) {
                EffParseResult r = parse_eff(data);
                if (r.ok()) {
                    ++stats.valid;
                    ++stats.versions[r.file->version];
                    stats.units += static_cast<long long>(r.file->elements.size());
                    if (r.file->exact_size()) {
                        ++stats.exact;
                    } else {
                        ++stats.trailing;
                        if (stats.errorExamples.size() < 5) {
                            stats.errorExamples.push_back(e.fullPath + " -> trailing bytes (" +
                                                          std::to_string(r.file->file_size - r.file->bytes_consumed) +
                                                          ")");
                        }
                    }
                } else {
                    ++stats.invalid;
                    if (stats.errorExamples.size() < 5) {
                        stats.errorExamples.push_back(e.fullPath + " -> " + r.error);
                    }
                }
            } else {
                PtcParseResult r = parse_ptc(data);
                if (r.ok()) {
                    ++stats.valid;
                    ++stats.versions[r.file->version];
                    stats.units += static_cast<long long>(r.file->emitters.size());
                    if (r.file->exact_size()) {
                        ++stats.exact;
                    } else {
                        ++stats.trailing;
                    }
                } else {
                    ++stats.invalid;
                    if (stats.errorExamples.size() < 5) {
                        stats.errorExamples.push_back(e.fullPath + " -> " + r.error);
                    }
                }
            }
        }
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - startTime)
                             .count();

    auto printStats = [](const char* label, const CorpusStats& s) {
        std::cout << "  " << label << ": entries=" << s.entries << " valid=" << s.valid << " invalid=" << s.invalid
                  << " (tombstones=" << s.tombstones << ", readErrors=" << s.readErrors << ")"
                  << " exact=" << s.exact << " trailing=" << s.trailing << " units=" << s.units
                  << " versions={";
        bool first = true;
        for (const auto& kv : s.versions) {
            if (!first) {
                std::cout << ", ";
            }
            first = false;
            std::cout << kv.first << ": " << kv.second;
        }
        std::cout << "}\n";
        for (const std::string& ex : s.errorExamples) {
            std::cout << "    e.g. " << ex << "\n";
        }
    };
    std::cout << "  PAKs opened=" << paksOpened << " openErrors=" << pakOpenErrors << " elapsed=" << elapsed
              << " ms\n";
    printStats("EFF", effStats);
    printStats("PTC", ptcStats);
    CHECK_EQ(pakOpenErrors, 0);

    // Reference values (full Resource00..31 scan, L:\DragonNest):
    //   14,283 .eff entries -> 14,281 valid (v10 12 / v12 151 / v13 182 / v14 13,935 / v15 1),
    //   2 rejected (1 mesh payload named .eff, 1 tombstone). The doc's 11,009 valid /
    //   3,274 rejected split came from an extractor that left 3,272 EwAF256-encrypted .eff
    //   payloads undecrypted; our PAK reader decrypts them (see file header comment).
    //   11,299 .ptc entries -> 11,296 valid (19 legacy v10 trailing), 3 rejected (EFF payloads).
    if (paks.size() == 32) {
        CHECK_EQ(effStats.entries, 14283);
        CHECK_EQ(effStats.valid, 14281);
        CHECK_EQ(effStats.invalid, 2);
        CHECK_EQ(effStats.tombstones, 1);
        CHECK_EQ(effStats.readErrors, 0);
        CHECK_EQ(effStats.exact, 14281);
        CHECK_EQ(effStats.trailing, 0);
        CHECK_EQ(effStats.versions[10], 12);
        CHECK_EQ(effStats.versions[12], 151);
        CHECK_EQ(effStats.versions[13], 182);
        CHECK_EQ(effStats.versions[14], 13935);
        CHECK_EQ(effStats.versions[15], 1);

        CHECK_EQ(ptcStats.entries, 11299);
        CHECK_EQ(ptcStats.valid, 11296);
        CHECK_EQ(ptcStats.invalid, 3);
        CHECK_EQ(ptcStats.tombstones, 0);
        CHECK_EQ(ptcStats.readErrors, 0);
        CHECK_EQ(ptcStats.exact, 11277);
        CHECK_EQ(ptcStats.trailing, 19);
        CHECK_EQ(ptcStats.versions[10], 707);
        CHECK_EQ(ptcStats.versions[11], 12);
        CHECK_EQ(ptcStats.versions[12], 3603);
        CHECK_EQ(ptcStats.versions[13], 6974);
    }
}

} // namespace

int main(int argc, char** argv) {
    bool runPak = true;
    bool runThor = true;
    fs::path pakDir(L"L:\\DragonNest");
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--no-pak") {
            runPak = false;
        } else if (arg == "--no-thor") {
            runThor = false;
        } else if (arg == "--pak-dir" && i + 1 < argc) {
            pakDir = fs::path(argv[++i]);
        }
    }

    testTrackEvaluation();
    testPtcSynthetic();
    testEffSynthetic();
    if (runThor) {
        testThorHammer();
    }
    if (runPak) {
        testClientPaks(pakDir);
    }

    std::cout << "RESULT: checks=" << gChecks << " failures=" << gFailures << "\n";
    if (gFailures == 0) {
        std::cout << "ALL PASS\n";
        return 0;
    }
    std::cout << "FAILED\n";
    return 1;
}
