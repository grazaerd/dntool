#include "viewers/ani.hpp"

#include <cstring>
#include <limits>
#include <utility>

namespace dnt::viewers {
namespace {

class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : data_(bytes) {}

    std::size_t pos() const noexcept { return pos_; }
    std::size_t remaining() const noexcept { return data_.size() - pos_; }
    bool ok() const noexcept { return ok_; }
    const std::string& problem() const noexcept { return problem_; }

    void fail(std::string msg) {
        if (ok_) {
            ok_ = false;
            problem_ = std::move(msg);
        }
    }

    bool need(std::uint64_t n) {
        if (!ok_) return false;
        if (n > remaining()) {
            fail("unexpected end of input at offset " + std::to_string(pos_));
            return false;
        }
        return true;
    }

    bool skip(std::uint64_t n) {
        if (!need(n)) return false;
        pos_ += static_cast<std::size_t>(n);
        return true;
    }

    std::uint16_t u16() {
        if (!need(2)) return 0;
        const std::uint16_t v = static_cast<std::uint16_t>(data_[pos_]) |
                                static_cast<std::uint16_t>(static_cast<std::uint16_t>(data_[pos_ + 1]) << 8);
        pos_ += 2;
        return v;
    }

    std::int16_t i16() { return static_cast<std::int16_t>(u16()); }

    std::int32_t i32() {
        if (!need(4)) return 0;
        const std::uint32_t v = static_cast<std::uint32_t>(data_[pos_]) |
                                (static_cast<std::uint32_t>(data_[pos_ + 1]) << 8) |
                                (static_cast<std::uint32_t>(data_[pos_ + 2]) << 16) |
                                (static_cast<std::uint32_t>(data_[pos_ + 3]) << 24);
        pos_ += 4;
        return static_cast<std::int32_t>(v);
    }

    float f32() {
        const std::int32_t bits = i32();
        float f = 0.0f;
        std::memcpy(&f, &bits, sizeof f);
        return f;
    }

    // DNStringUtils.readFixedLengthString: full `size` bytes, then String.trim()
    // (removes leading/trailing chars <= U+0020, incl. NUL padding).
    std::string fixed_trim(std::size_t size) {
        if (!need(size)) return {};
        const char* p = reinterpret_cast<const char*>(data_.data() + pos_);
        std::size_t begin = 0;
        std::size_t end = size;
        while (begin < end && static_cast<unsigned char>(p[begin]) <= 0x20u) ++begin;
        while (end > begin && static_cast<unsigned char>(p[end - 1]) <= 0x20u) --end;
        std::string s(p + begin, end - begin);
        pos_ += size;
        return s;
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
    std::string problem_;
};

bool parse_ani_data(Reader& r, int version, AniBoneDataAniData& d) {
    for (float& f : d.initialPosition) f = r.f32();
    for (float& f : d.initialRotation) f = r.f32();
    for (float& f : d.initialScaling) f = r.f32();
    if (!r.ok()) return false;
    // NOTE: reads these 10 floats via ByteBuffer.asFloatBuffer() (which does not advance the
    // ByteBuffer) and then calls BufferUtils.fskip(byteBuffer, 10). The ByteBuffer therefore advances
    // by 40 bytes total for this initial block; there is no extra padding block.

    const auto read_count = [&](std::int32_t& n) {
        n = r.i32();
        if (!r.ok()) return false;
        if (n < 0) {
            r.fail("negative keyframe count at offset " + std::to_string(r.pos() - 4));
            return false;
        }
        return true;
    };
    const auto check_keys = [&](std::size_t count, std::size_t key_bytes) {
        if (count > r.remaining() / key_bytes) {
            r.fail("keyframe count " + std::to_string(count) + " exceeds remaining input");
            return false;
        }
        return true;
    };

    std::int32_t n = 0;

    // Transforms: translation (x,y,z)
    if (!read_count(n)) return false;
    if (!check_keys(static_cast<std::size_t>(n), version == 11 ? 14 : 16)) return false;
    d.translationFrames.reserve(static_cast<std::size_t>(n));
    d.translationTransformations.reserve(static_cast<std::size_t>(n));
    for (std::int32_t i = 0; i < n; ++i) {
        const std::uint32_t frame = version == 11 ? static_cast<std::uint32_t>(r.u16())
                                                  : static_cast<std::uint32_t>(r.i32());
        std::array<float, 3> v{};
        for (float& f : v) f = r.f32();
        if (!r.ok()) return false;
        d.translationFrames.push_back(frame);
        d.translationTransformations.push_back(v);
    }

    // Rotations
    if (!read_count(n)) return false;
    if (!check_keys(static_cast<std::size_t>(n), version == 11 ? 10 : 20)) return false;
    d.rotationFrames.reserve(static_cast<std::size_t>(n));
    d.rotationTransformations.reserve(static_cast<std::size_t>(n));
    for (std::int32_t i = 0; i < n; ++i) {
        const std::uint32_t frame = version == 11 ? static_cast<std::uint32_t>(r.u16())
                                                  : static_cast<std::uint32_t>(r.i32());
        std::array<float, 4> q{};
        if (version == 11) {
            for (float& f : q) f = static_cast<float>(r.i16()) / 32767.0f;
        } else {
            for (float& f : q) f = r.f32();
        }
        if (!r.ok()) return false;
        d.rotationFrames.push_back(frame);
        d.rotationTransformations.push_back(q);
    }

    // Scales
    if (!read_count(n)) return false;
    if (!check_keys(static_cast<std::size_t>(n), version == 11 ? 14 : 16)) return false;
    d.scalingFrames.reserve(static_cast<std::size_t>(n));
    d.scalingTransformations.reserve(static_cast<std::size_t>(n));
    for (std::int32_t i = 0; i < n; ++i) {
        const std::uint32_t frame = version == 11 ? static_cast<std::uint32_t>(r.u16())
                                                  : static_cast<std::uint32_t>(r.i32());
        std::array<float, 3> v{};
        for (float& f : v) f = r.f32();
        if (!r.ok()) return false;
        d.scalingFrames.push_back(frame);
        d.scalingTransformations.push_back(v);
    }
    return r.ok();
}

bool parse_compound(std::span<const std::uint8_t> bytes, Ani& out) {
    // resets the buffer to position 0 and reads the WHOLE file as UTF-8, then
    // s.split("\\r?\\n"). The first 24 bytes checked for the magic are part of the playlist text.
    // String.split drops trailing empty strings; interior empty lines are kept.
    std::string s(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::vector<std::string> parts;
    std::string cur;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\n') {
            if (!cur.empty() && cur.back() == '\r') cur.pop_back();
            parts.push_back(std::move(cur));
            cur.clear();
        } else {
            cur.push_back(s[i]);
        }
    }
    if (!cur.empty() && cur.back() == '\r') cur.pop_back();
    parts.push_back(std::move(cur));
    while (!parts.empty() && parts.back().empty()) parts.pop_back();
    // Special case: the reference's "".split(...) yields [""]; we drop that empty name too.
    if (parts.size() == 1 && parts[0].empty()) parts.clear();

    out = Ani{};
    out.compound = true;
    out.childAnis = std::move(parts);
    out.consumed = bytes.size();
    return true;
}

} // namespace

bool parse_ani(std::span<const std::uint8_t> bytes, Ani& out, std::string* error) {
    out = Ani{};
    auto fail = [&](std::string msg) {
        out = Ani{};
        if (error) *error = std::move(msg);
        return false;
    };

    if (bytes.empty()) return fail("ANI: empty input");
    if (bytes.size() < ANI_MAGIC_PREFIX.size())
        return fail("ANI: truncated header (" + std::to_string(bytes.size()) + " bytes, need at least " +
                    std::to_string(ANI_MAGIC_PREFIX.size()) + ")");

    if (std::memcmp(bytes.data(), ANI_MAGIC_PREFIX.data(), ANI_MAGIC_PREFIX.size()) != 0) {
        parse_compound(bytes, out);
        if (error) error->clear();
        return true;
    }

    Reader r(bytes);
    Ani ani;
    ani.magicString = r.fixed_trim(ANI_MAGIC_SIZE);
    ani.header.version = r.i32();
    ani.header.numBones = r.i32();
    ani.header.numAnimations = r.i32();
    if (!r.ok()) return fail("ANI: truncated header: " + r.problem());
    // Header block is 768 bytes TOTAL: 12 bytes of version/numBones/numAnimations + padding.
    if (!r.skip(ANI_HEADER_BLOCK_SIZE - 12)) return fail("ANI: truncated header: " + r.problem());

    const int version = ani.header.version;
    if (version != 10 && version != 11)
        return fail("ANI: unsupported version " + std::to_string(version) + " (supported: 10, 11)");
    if (ani.header.numBones < 0)
        return fail("ANI: negative bone count " + std::to_string(ani.header.numBones));
    if (ani.header.numAnimations < 0)
        return fail("ANI: negative animation count " + std::to_string(ani.header.numAnimations));

    const auto num_anims = static_cast<std::size_t>(ani.header.numAnimations);
    const auto num_bones = static_cast<std::size_t>(ani.header.numBones);
    if (num_anims > std::numeric_limits<std::size_t>::max() / ANI_MAGIC_SIZE)
        return fail("ANI: animation count overflow");
    if (!r.need(static_cast<std::uint64_t>(num_anims) * ANI_MAGIC_SIZE))
        return fail("ANI: animation name table (" + std::to_string(num_anims) + ") exceeds input");
    if (!r.need(static_cast<std::uint64_t>(num_anims) * 4))
        return fail("ANI: animation frame count table exceeds input");

    // Conservative minimum bytes per bone: 256 + 768 names + 40 bytes per animation block
    // (initial pose only: 3 + 4 + 3 floats).
    const std::uint64_t per_bone = 256u + 768u + static_cast<std::uint64_t>(num_anims) * 40u;
    if (per_bone == 0 || num_bones > r.remaining() / per_bone)
        return fail("ANI: bone table (" + std::to_string(num_bones) + " bones) exceeds input size");

    ani.animations.reserve(num_anims);
    for (std::size_t i = 0; i < num_anims; ++i) {
        AniAnimation a;
        a.name = r.fixed_trim(ANI_MAGIC_SIZE);
        if (!r.ok()) return fail("ANI: truncated animation name " + std::to_string(i));
        ani.animations.push_back(std::move(a));
    }
    for (std::size_t i = 0; i < num_anims; ++i) {
        ani.animations[i].numFrames = r.i32();
        if (!r.ok()) return fail("ANI: truncated frame count " + std::to_string(i));
        if (ani.animations[i].numFrames < 0)
            return fail("ANI: negative frame count for animation '" + ani.animations[i].name + "'");
    }

    ani.animationData.reserve(num_bones);
    for (std::size_t bi = 0; bi < num_bones; ++bi) {
        AniBoneData b;
        b.boneName = r.fixed_trim(ANI_BONE_NAME_SIZE);
        b.parentBone = r.fixed_trim(ANI_PARENT_NAME_SIZE);
        if (!r.ok()) return fail("ANI: truncated bone " + std::to_string(bi) + " header");
        b.aniData.reserve(num_anims);
        for (std::size_t ai = 0; ai < num_anims; ++ai) {
            AniBoneDataAniData d;
            if (!parse_ani_data(r, version, d))
                return fail("ANI: bone " + std::to_string(bi) + " ('" + b.boneName + "') animation " +
                            std::to_string(ai) + ": " + r.problem());
            b.aniData.push_back(std::move(d));
        }
        ani.animationData.push_back(std::move(b));
    }

    ani.consumed = r.pos();
    out = std::move(ani);
    if (error) error->clear();
    return true;
}

} // namespace dnt::viewers
