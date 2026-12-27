#include "viewers/effect.hpp"

#include <algorithm>
#include <cstring>
#include <exception>
#include <string>

namespace dnt::viewers {
namespace {

// ---------------------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------------------

struct ParseFailure {
    std::string message;
};

std::string hexOffset(std::size_t v) {
    static constexpr char kDigits[] = "0123456789abcdef";
    char buf[2 + sizeof(std::size_t) * 2];
    std::size_t pos = sizeof(buf);
    do {
        buf[--pos] = kDigits[v & 0xFu];
        v >>= 4;
    } while (v != 0);
    buf[--pos] = 'x';
    buf[--pos] = '0';
    return std::string(buf + pos, sizeof(buf) - pos);
}

inline std::uint32_t loadU32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline float loadF32(const std::uint8_t* p) noexcept {
    const std::uint32_t bits = loadU32(p);
    float f = 0.0f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

// String.trim(): strips chars <= U+0020 from both ends.
std::string trimAscii(const std::string& s) {
    std::size_t begin = 0;
    std::size_t end = s.size();
    while (begin < end && static_cast<unsigned char>(s[begin]) <= 0x20u) {
        ++begin;
    }
    while (end > begin && static_cast<unsigned char>(s[end - 1]) <= 0x20u) {
        --end;
    }
    if (begin == 0 && end == s.size()) {
        return s;
    }
    return s.substr(begin, end - begin);
}

// ---------------------------------------------------------------------------------------
// Bounds-checked little-endian reader
// ---------------------------------------------------------------------------------------
class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> data) noexcept : data_(data) {}

    [[nodiscard]] std::size_t pos() const noexcept { return pos_; }
    [[nodiscard]] std::size_t size() const noexcept { return data_.size(); }
    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - pos_; }

    void require(std::size_t n, const char* what) const {
        if (n > remaining()) {
            throw ParseFailure{std::string(what) + ": unexpected EOF at offset " + hexOffset(pos_) + " (need " +
                               std::to_string(n) + " bytes, " + std::to_string(remaining()) + " left)"};
        }
    }

    void seek(std::size_t absolute, const char* what) {
        if (absolute > data_.size()) {
            throw ParseFailure{std::string(what) + ": offset " + hexOffset(absolute) +
                               " past EOF (size " + std::to_string(data_.size()) + ")"};
        }
        pos_ = absolute;
    }

    void skip(std::size_t n, const char* what) {
        require(n, what);
        pos_ += n;
    }

    std::uint8_t u8(const char* what) {
        require(1, what);
        return data_[pos_++];
    }

    std::int32_t i32(const char* what) {
        return static_cast<std::int32_t>(u32(what));
    }

    std::uint32_t u32(const char* what) {
        require(4, what);
        const std::uint32_t v = loadU32(data_.data() + pos_);
        pos_ += 4;
        return v;
    }

    float f32(const char* what) {
        require(4, what);
        const float v = loadF32(data_.data() + pos_);
        pos_ += 4;
        return v;
    }

    // Fixed-size NUL-padded string field (`n` bytes are always consumed).
    std::string fixedString(std::size_t n, bool trim, const char* what) {
        require(n, what);
        const char* p = reinterpret_cast<const char*>(data_.data() + pos_);
        std::size_t len = 0;
        while (len < n && p[len] != '\0') {
            ++len;
        }
        pos_ += n;
        std::string s(p, len);
        return trim ? trimAscii(s) : s;
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
};

// ---------------------------------------------------------------------------------------
// Track reading / sampling internals
// ---------------------------------------------------------------------------------------
void readTrack(ByteReader& r, EffectTrack& track, const char* what) {
    const std::size_t start = r.pos();
    const std::int32_t countRaw = r.i32(what);
    // Clamp negative key count: int n = buf.getInt(); if (n < 0) n = 0;
    const std::size_t count = countRaw < 0 ? 0u : static_cast<std::size_t>(countRaw);
    // Every key record is at least 12 bytes (type, time, one float). Validate before reserve().
    if (count > r.remaining() / 12u) {
        throw ParseFailure{std::string(what) + ": key count " + std::to_string(countRaw) +
                           " too large for remaining " + std::to_string(r.remaining()) + " bytes at offset " +
                           hexOffset(start) + " (need at least 12 bytes per key)"};
    }
    track.keys.clear();
    track.keys.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        TrackKey key;
        key.value_type = r.u32(what);
        key.time = r.f32(what);
        if (key.value_type == static_cast<std::uint32_t>(TrackType::Color) ||
            key.value_type == static_cast<std::uint32_t>(TrackType::Position) ||
            key.value_type == static_cast<std::uint32_t>(TrackType::Rotation)) {
            key.components = 3;
            key.value[0] = r.f32(what);
            key.value[1] = r.f32(what);
            key.value[2] = r.f32(what);
        } else {
            // The parser reads one float for types 1 (alpha), 2 (scale) and any unknown type.
            key.components = 1;
            key.value[0] = r.f32(what);
            key.value[1] = 0.0f;
            key.value[2] = 0.0f;
        }
        track.keys.push_back(key);
    }
}

inline float componentOr(const TrackKey& key, std::size_t channel) noexcept {
    if (channel < key.components) {
        return key.value[channel];
    }
    // Mixed-type malformed track: the reference throws; keep sampling safe by repeating component 0.
    return key.value[0];
}

inline TrackValue valueOf(const TrackKey& key) noexcept {
    TrackValue out;
    out.value = key.value;
    out.components = key.components;
    return out;
}

// ---------------------------------------------------------------------------------------
// PTC
// ---------------------------------------------------------------------------------------
void readPtcEmitter(ByteReader& r, PtcEmitter& e, std::int32_t version) {
    const std::size_t blockStart = r.pos();
    r.require(1024u, "PTC emitter block");
    e.generate_count = r.i32("PTC emitter generateCount");
    e.life_duration = r.i32("PTC emitter lifeDuration");
    e.beginning_time = r.i32("PTC emitter beginningTime");
    e.speed_min = r.f32("PTC emitter speedMin");
    e.speed_max = r.f32("PTC emitter speedMax");
    for (float& v : e.initiate_launch) {
        v = r.f32("PTC emitter initiateLaunch");
    }
    e.fall_speed = r.f32("PTC emitter fallSpeed");
    for (float& v : e.fall_vector) {
        v = r.f32("PTC emitter fallVector");
    }
    e.rotate_start = r.f32("PTC emitter rotateStart");
    e.rotate_end = r.f32("PTC emitter rotateEnd");
    e.oppose_time = r.f32("PTC emitter opposeTime");
    e.oppose_scale = r.f32("PTC emitter opposeScale");
    e.texture_repeat = r.f32("PTC emitter textureRepeat");
    e.random_seed = r.u32("PTC emitter randomSeed");
    e.use_random_spin = r.i32("PTC emitter useRandomSpin") != 0;
    e.blend_op = r.i32("PTC emitter blendOP");
    e.src_blend = r.i32("PTC emitter srcBlend");
    e.dest_blend = r.i32("PTC emitter destBlend");
    e.disregard_trace_pos = r.i32("PTC emitter disregardTracePos") != 0;
    e.use_bump_effect_texture = r.i32("PTC emitter useBumpEffectTexture") != 0;
    e.texture_name = r.fixedString(260u, true, "PTC emitter textureName");
    e.use_y_billboard = r.i32("PTC emitter useYBillboard") != 0;

    if (version >= 11) {
        e.use_time_random_seed = r.u8("PTC emitter useTimeRandomSeed") != 0;
        r.skip(3u, "PTC emitter padding");
        for (float& v : e.start_inner_radius) {
            v = r.f32("PTC emitter startInnerRadius");
        }
        for (float& v : e.start_outer_radius) {
            v = r.f32("PTC emitter startOuterRadius");
        }
        e.size_adjust_rate = r.i32("PTC emitter sizeAdjustRate");
        e.use_rotate_by_dir = r.i32("PTC emitter useRotateByDir");
    } else {
        e.use_time_random_seed = false;
        e.start_inner_radius = {0.0f, 0.0f, 0.0f};
        e.start_outer_radius = {0.0f, 0.0f, 0.0f};
        e.size_adjust_rate = 0;
        e.use_rotate_by_dir = 0;
    }

    if (version >= 12) {
        e.option_count_mid = r.i32("PTC emitter optionCountMid");
        e.option_count_low = r.i32("PTC emitter optionCountLow");
    } else {
        e.option_count_mid = e.generate_count;
        e.option_count_low = e.generate_count;
    }

    // The rest of the 1024-byte emitter block is padding (buf.position(blockStart + 1024)).
    r.seek(blockStart + 1024u, "PTC emitter block padding");

    e.color_track.expected_type = TrackType::Color;
    readTrack(r, e.color_track, "PTC color track");
    e.alpha_track.expected_type = TrackType::Alpha;
    readTrack(r, e.alpha_track, "PTC alpha track");
    e.scale_track.expected_type = TrackType::Scale;
    readTrack(r, e.scale_track, "PTC scale track");
}

PtcFile parsePtcImpl(std::span<const std::uint8_t> bytes) {
    PtcFile f;
    f.file_size = bytes.size();
    ByteReader r(bytes);

    if (bytes.size() < 1024u) {
        throw ParseFailure{"PTC too short for 1024-byte header (" + std::to_string(bytes.size()) + " bytes)"};
    }
    if (!banner_contains(bytes.first(256u), PTC_BANNER)) {
        throw ParseFailure{"not a PTC: banner \"" + std::string(PTC_BANNER) + "\" not found"};
    }

    f.magic = r.fixedString(256u, false, "PTC banner");
    f.version = r.i32("PTC version");
    f.emitter_count = r.i32("PTC emitter count");
    for (float& v : f.bounding_box) {
        v = r.f32("PTC bounding box");
    }
    r.seek(1024u, "PTC header padding");

    // Clamp negative emitter counts to 0: each emitter needs at least 1024 + 3*4 bytes.
    const std::size_t count = f.emitter_count < 0 ? 0u : static_cast<std::size_t>(f.emitter_count);
    if (count > r.remaining() / 1036u) {
        throw ParseFailure{"PTC emitter count " + std::to_string(f.emitter_count) + " too large for remaining " +
                           std::to_string(r.remaining()) + " bytes (need at least 1036 bytes per emitter)"};
    }
    f.emitters.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        readPtcEmitter(r, f.emitters[i], f.version);
    }
    f.bytes_consumed = r.pos();
    return f;
}

// ---------------------------------------------------------------------------------------
// EFF
// ---------------------------------------------------------------------------------------
void readEffElement(ByteReader& r, EffElement& e, std::int32_t version) {
    const std::size_t elementOffset = r.pos();
    e.type = r.i32("EFF element type");
    const std::size_t nameLen = version < 12 ? 32u : 64u;
    e.comment_name = r.fixedString(nameLen, true, "EFF element comment name");
    e.file_name = r.fixedString(nameLen, true, "EFF element file name");
    e.start_frame = r.i32("EFF element startFrame");
    e.end_frame = r.i32("EFF element endFrame");
    e.y_order = r.i32("EFF element yOrder");
    e.pos_interp = r.i32("EFF element posInterp");

    e.color_track.expected_type = TrackType::Color;
    readTrack(r, e.color_track, "EFF color track");
    e.alpha_track.expected_type = TrackType::Alpha;
    readTrack(r, e.alpha_track, "EFF alpha track");
    e.scale_track.expected_type = TrackType::Scale;
    readTrack(r, e.scale_track, "EFF scale track");
    e.position_track.expected_type = TrackType::Position;
    readTrack(r, e.position_track, "EFF position track");
    e.rotation_track.expected_type = TrackType::Rotation;
    readTrack(r, e.rotation_track, "EFF rotation track");

    if (e.type == EFF_TYPE_PARTICLE) {
        e.iterate = r.i32("EFF particle iterate");
        e.loop = r.i32("EFF particle loop");
        e.stop = r.i32("EFF particle stop");
    } else if (e.type == EFF_TYPE_MESH) {
        if (version < 11) {
            e.loop_count_ratio = r.f32("EFF mesh loopCountRatio");
        }
        e.view_axis = r.i32("EFF mesh viewAxis");
        e.fixed_axis = r.i32("EFF mesh fixedAxis");
        e.blend_op = r.i32("EFF mesh blendOP");
        e.src_blend = r.i32("EFF mesh srcBlend");
        e.dest_blend = r.i32("EFF mesh destBlend");
        if (version >= 13) {
            e.cull_mode = r.i32("EFF mesh cullMode");
        }
        if (version >= 14) {
            e.tiling_mode = r.i32("EFF mesh tilingMode");
        }
        if (version != 11) {
            e.z_write_mode = r.i32("EFF mesh zWriteMode");
            e.has_scale_axis_tracks = true;
            for (int i = 0; i < 3; ++i) {
                e.scale_axis_tracks[static_cast<std::size_t>(i)].expected_type = TrackType::Scale;
                readTrack(r, e.scale_axis_tracks[static_cast<std::size_t>(i)], "EFF mesh scale axis track");
            }
        }
        if (version < 11) {
            // 4 legacy slots: int32 index; if index != -1: int32 tableType + SCALE track.
            e.legacy_slots.reserve(4);
            for (int i = 0; i < 4; ++i) {
                EffLegacyMeshSlot slot;
                slot.index = r.i32("EFF mesh legacy slot index");
                if (slot.index != -1) {
                    slot.table_type = r.i32("EFF mesh legacy slot table type");
                    slot.track.expected_type = TrackType::Scale;
                    readTrack(r, slot.track, "EFF mesh legacy slot track");
                }
                e.legacy_slots.push_back(std::move(slot));
            }
        }
    } else if (e.type == EFF_TYPE_POINT_LIGHT) {
        if (version < 12) {
            e.default_range = r.i32("EFF point light defaultRange");
        }
    } else {
        throw ParseFailure{"unknown EFF element type " + std::to_string(e.type) + " at offset " +
                           hexOffset(elementOffset)};
    }
}

EffFile parseEffImpl(std::span<const std::uint8_t> bytes) {
    EffFile f;
    f.file_size = bytes.size();
    ByteReader r(bytes);

    if (bytes.size() < 260u) {
        throw ParseFailure{"EFF too short for banner/version (" + std::to_string(bytes.size()) + " bytes)"};
    }
    if (!banner_contains(bytes.first(256u), EFF_BANNER)) {
        throw ParseFailure{"not an EFF: banner \"" + std::string(EFF_BANNER) + "\" not found"};
    }

    f.magic = r.fixedString(256u, false, "EFF banner");
    f.version = r.i32("EFF version");
    r.seek(1024u, "EFF header padding");
    if (f.version < 12) {
        r.skip(528u, "EFF legacy header");
    }

    // Resource reference table.
    const std::int32_t refCountRaw = r.i32("EFF resource count");
    const std::size_t refCount = refCountRaw < 0 ? 0u : static_cast<std::size_t>(refCountRaw);
    const std::size_t minRefSize = f.version < 12 ? 80u : 68u; // 4-byte type + 76 / 64-byte name block
    if (refCount > r.remaining() / minRefSize) {
        throw ParseFailure{"EFF resource count " + std::to_string(refCountRaw) + " too large for remaining " +
                           std::to_string(r.remaining()) + " bytes (need at least " + std::to_string(minRefSize) +
                           " bytes per resource)"};
    }
    f.resources.resize(refCount);
    for (std::size_t i = 0; i < refCount; ++i) {
        EffResource& res = f.resources[i];
        res.type = r.i32("EFF resource type");
        if (f.version < 12) {
            res.file_name = r.fixedString(32u, true, "EFF resource name");
            r.skip(44u, "EFF resource legacy fields"); // desc[32] + colors[8] + initials/pad[4]
        } else {
            res.file_name = r.fixedString(64u, true, "EFF resource name");
        }
    }
    if (f.version < 12) {
        r.skip(32u, "EFF legacy top block");
    }

    f.total_frame = r.i32("EFF totalFrame");
    const std::int32_t elemCountRaw = r.i32("EFF element count");
    const std::size_t elemCount = elemCountRaw < 0 ? 0u : static_cast<std::size_t>(elemCountRaw);
    // Minimum element size: type + 2 name blocks + 4 ints + 5 empty-track counts.
    const std::size_t minElemSize = f.version < 12 ? 104u : 168u;
    if (elemCount > r.remaining() / minElemSize) {
        throw ParseFailure{"EFF element count " + std::to_string(elemCountRaw) + " too large for remaining " +
                           std::to_string(r.remaining()) + " bytes (need at least " + std::to_string(minElemSize) +
                           " bytes per element)"};
    }
    f.elements.resize(elemCount);
    for (std::size_t i = 0; i < elemCount; ++i) {
        readEffElement(r, f.elements[i], f.version);
    }
    f.bytes_consumed = r.pos();
    return f;
}

} // namespace

// ---------------------------------------------------------------------------------------
// Public helpers
// ---------------------------------------------------------------------------------------
bool banner_contains(std::span<const std::uint8_t> bytes, std::string_view banner) noexcept {
    const std::size_t n = std::min<std::size_t>(bytes.size(), 256u);
    std::size_t len = 0;
    while (len < n && bytes[len] != 0) {
        ++len;
    }
    if (len < banner.size()) {
        return false;
    }
    const std::string_view magic(reinterpret_cast<const char*>(bytes.data()), len);
    return magic.find(banner) != std::string_view::npos;
}

PtcParseResult parse_ptc(std::span<const std::uint8_t> bytes) {
    PtcParseResult result;
    try {
        result.file = parsePtcImpl(bytes);
    } catch (const ParseFailure& failure) {
        result.file.reset();
        result.error = failure.message;
    } catch (const std::exception& ex) {
        result.file.reset();
        result.error = std::string("PTC parse failed: ") + ex.what();
    } catch (...) {
        result.file.reset();
        result.error = "PTC parse failed: unknown error";
    }
    return result;
}

EffParseResult parse_eff(std::span<const std::uint8_t> bytes) {
    EffParseResult result;
    try {
        result.file = parseEffImpl(bytes);
    } catch (const ParseFailure& failure) {
        result.file.reset();
        result.error = failure.message;
    } catch (const std::exception& ex) {
        result.file.reset();
        result.error = std::string("EFF parse failed: ") + ex.what();
    } catch (...) {
        result.file.reset();
        result.error = "EFF parse failed: unknown error";
    }
    return result;
}

// ---------------------------------------------------------------------------------------
// EffectTrack sampling (float math kept in the same order)
// ---------------------------------------------------------------------------------------
std::optional<TrackValue> EffectTrack::sample(float t) const noexcept {
    const std::size_t n = keys.size();
    if (n == 0) {
        return std::nullopt;
    }
    if (n == 1 || t <= keys[0].time) {
        return valueOf(keys[0]);
    }
    if (t >= keys[n - 1].time) {
        return valueOf(keys[n - 1]);
    }
    std::size_t i = 0;
    while (i + 1 < n && keys[i + 1].time <= t) {
        ++i;
    }
    if (i + 1 >= n) {
        return valueOf(keys[n - 1]);
    }
    const TrackKey& a = keys[i];
    const TrackKey& b = keys[i + 1];
    const float k0 = a.time;
    const float k1 = b.time;
    const float u = k1 == k0 ? 0.0f : (t - k0) / (k1 - k0);

    TrackValue out;
    out.components = a.components;
    out.value = {0.0f, 0.0f, 0.0f};
    for (std::size_t c = 0; c < out.components; ++c) {
        const float av = a.value[c];
        const float bv = componentOr(b, c);
        out.value[c] = av + (bv - av) * u;
    }
    return out;
}

std::optional<TrackValue> EffectTrack::sample_step(float t) const noexcept {
    const std::size_t n = keys.size();
    if (n == 0) {
        return std::nullopt;
    }
    if (n == 1 || t <= keys[0].time) {
        return valueOf(keys[0]);
    }
    if (t >= keys[n - 1].time) {
        return valueOf(keys[n - 1]);
    }
    std::size_t i = 0;
    while (i + 1 < n && keys[i + 1].time <= t) {
        ++i;
    }
    return valueOf(keys[i]);
}

std::optional<TrackValue> EffectTrack::sample_catmull(float t) const noexcept {
    const std::size_t n = keys.size();
    if (n == 0) {
        return std::nullopt;
    }
    if (n == 1 || t <= keys[0].time) {
        return valueOf(keys[0]);
    }
    if (t >= keys[n - 1].time) {
        return valueOf(keys[n - 1]);
    }
    std::size_t i = 0;
    while (i + 1 < n && keys[i + 1].time <= t) {
        ++i;
    }
    if (i + 1 >= n) {
        return valueOf(keys[n - 1]);
    }
    const float k0 = keys[i].time;
    const float k1 = keys[i + 1].time;
    const float w = k1 == k0 ? 0.0f : (t - k0) / (k1 - k0);
    const TrackKey& p0 = keys[i];
    const TrackKey& p1 = keys[i + 1];
    const TrackKey& prev = i > 0 ? keys[i - 1] : p0;
    const TrackKey& next = i + 2 < n ? keys[i + 2] : p1;

    TrackValue out;
    out.components = p0.components;
    out.value = {0.0f, 0.0f, 0.0f};
    const float w2 = w * w;
    const float w3 = w2 * w;
    for (std::size_t c = 0; c < out.components; ++c) {
        const float a0 = p0.value[c];
        const float a1 = componentOr(p1, c);
        const float am = componentOr(prev, c);
        const float a2 = componentOr(next, c);
        out.value[c] = 0.5f * ((2.0f * a0) + (-am + a1) * w + (2.0f * am - 5.0f * a0 + 4.0f * a1 - a2) * w2 +
                               (-am + 3.0f * a0 - 3.0f * a1 + a2) * w3);
    }
    return out;
}

float EffectTrack::sample_scalar(float t, float def) const noexcept {
    const auto v = sample(t);
    return v ? v->value[0] : def;
}

std::array<float, 3> EffectTrack::sample_vec3(float t, std::array<float, 3> def) const noexcept {
    const auto v = sample(t);
    if (!v || v->components < 3) {
        return def;
    }
    return v->value;
}

std::array<float, 3> EffectTrack::sample_vec3_catmull(float t, std::array<float, 3> def) const noexcept {
    const auto v = sample_catmull(t);
    if (!v || v->components < 3) {
        return def;
    }
    return v->value;
}

} // namespace dnt::viewers
