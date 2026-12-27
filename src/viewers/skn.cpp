#include "viewers/skn.hpp"

#include <algorithm>
#include <cstring>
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

    std::uint8_t u8() {
        if (!need(1)) return 0;
        return data_[pos_++];
    }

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

    void bytes_raw(std::uint8_t* dst, std::size_t n) {
        if (!need(n)) return;
        std::memcpy(dst, data_.data() + pos_, n);
        pos_ += n;
    }

    // DNStringUtils.readFixedLengthNTString
    std::string fixed_nt(std::size_t size) {
        if (!need(size)) return {};
        const std::uint8_t* p = data_.data() + pos_;
        std::size_t len = 0;
        while (len < size && p[len] != 0) ++len;
        std::string s(reinterpret_cast<const char*>(p), len);
        pos_ += size;
        return s;
    }

    // DNStringUtils.readLPNTString: int32 length (includes trailing NUL), bytes.
    std::string lp_nt() {
        const std::int32_t len = i32();
        if (!ok()) return {};
        if (len < 0) {
            fail("negative LP string length at offset " + std::to_string(pos_ - 4));
            return {};
        }
        if (!need(static_cast<std::uint64_t>(len))) return {};
        if (len == 0) return {};
        // Always drops the last byte: UTF-8 string from buf[0 .. length - 2].
        std::string s(reinterpret_cast<const char*>(data_.data() + pos_),
                      static_cast<std::size_t>(len - 1));
        pos_ += static_cast<std::size_t>(len);
        return s;
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    bool ok_ = true;
    std::string problem_;
};

bool parse_param(Reader& r, SknParameter& p) {
    p = SknParameter{};
    p.name = r.lp_nt();
    if (!r.ok()) return false;
    const std::int32_t type_id = r.i32();
    if (!r.ok()) return false;
    switch (type_id) {
        case 1:
            p.type = SknParamType::Float;
            p.floatVal = r.f32();
            break;
        case 2:
            p.type = SknParamType::Vec4;
            for (float& f : p.vec4) f = r.f32();
            break;
        case 3:
            p.type = SknParamType::String;
            p.stringVal = r.lp_nt();
            break;
        default:
            r.fail("unknown SKN parameter type " + std::to_string(type_id) + " for '" + p.name + "'");
            return false;
    }
    return r.ok();
}

bool parse_entry(Reader& r, SknEntry& e) {
    e = SknEntry{};
    e.entryName = r.fixed_nt(256);
    e.fxFileName = r.fixed_nt(256);
    e.unknownA = r.f32();
    r.bytes_raw(e.unknownB.data(), SKN_ENTRY_UNKNOWN_B_SIZE);
    e.numParams = r.i32();
    if (!r.ok()) return false;
    if (e.numParams < 0) {
        r.fail("negative parameter count in SKN entry '" + e.entryName + "'");
        return false;
    }
    // Minimum encoded parameter size: 4 (name len) + 1 (name) + 4 (type) + 4 (value) = 13.
    const auto num_params = static_cast<std::size_t>(e.numParams);
    if (num_params > r.remaining() / 13 + 1) {
        r.fail("parameter count " + std::to_string(e.numParams) +
               " exceeds remaining input in SKN entry '" + e.entryName + "'");
        return false;
    }
    e.parameters.reserve(std::min<std::size_t>(num_params, 64));
    for (std::size_t i = 0; i < num_params; ++i) {
        SknParameter p;
        if (!parse_param(r, p)) return false;
        auto it = std::find_if(e.parameters.begin(), e.parameters.end(),
                               [&](const SknParameter& q) { return q.name == p.name; });
        if (it != e.parameters.end()) *it = std::move(p);
        else e.parameters.push_back(std::move(p));
    }
    return r.ok();
}

} // namespace

const SknParameter* SknEntry::findParam(std::string_view name) const {
    for (const SknParameter& p : parameters)
        if (p.name == name) return &p;
    return nullptr;
}

bool parse_skn(std::span<const std::uint8_t> bytes, Skn& out, std::string* error) {
    out = Skn{};
    auto fail = [&](std::string msg) {
        out = Skn{};
        if (error) *error = std::move(msg);
        return false;
    };

    if (bytes.empty()) return fail("SKN: empty input");
    if (bytes.size() < SKN_HEADER_SIZE)
        return fail("SKN: truncated header (" + std::to_string(bytes.size()) + " bytes, need " +
                    std::to_string(SKN_HEADER_SIZE) + ")");

    Reader r(bytes);
    Skn skn;
    skn.header = r.fixed_nt(256);
    skn.mshFileName = r.fixed_nt(256);
    skn.unknownA = r.i32();
    skn.numEntries = r.i32();
    r.bytes_raw(skn.unknownB.data(), SKN_HEADER_UNKNOWN_B_SIZE);
    if (!r.ok()) return fail("SKN: " + r.problem());
    if (skn.numEntries < 0)
        return fail("SKN: negative entry count " + std::to_string(skn.numEntries));

    const auto num_entries = static_cast<std::size_t>(skn.numEntries);
    // Each entry has 1028 fixed bytes plus params; a conservative minimum is 1028 bytes.
    if (num_entries > r.remaining() / SKN_ENTRY_FIXED_SIZE)
        return fail("SKN: entry count " + std::to_string(skn.numEntries) + " exceeds input size");

    skn.entries.reserve(num_entries);
    for (std::size_t i = 0; i < num_entries; ++i) {
        SknEntry e;
        if (!parse_entry(r, e))
            return fail("SKN: entry " + std::to_string(i) + ": " + r.problem());
        skn.entries.push_back(std::move(e));
    }

    skn.consumed = r.pos();
    out = std::move(skn);
    if (error) error->clear();
    return true;
}

} // namespace dnt::viewers
