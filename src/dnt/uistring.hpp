// Compact, dependency-free index of the client's resource/uistring/uistring.xml
// (<messages><message mid="N"><![CDATA[text]]></message>...).
//
// Memory layout: sorted int32 mids + uint32 offsets + one UTF-8 byte pool (~19.5 MB for the
// 30 MB / 252,360-message file) and a small decoded-string LRU cache. Lookup is O(log n).
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dnt {

class UiStringLookup {
public:
    static constexpr int MAX_MID = 1000233095; // highest mid in the client uistring.xml

    UiStringLookup();
    ~UiStringLookup();
    UiStringLookup(UiStringLookup&&) noexcept;
    UiStringLookup& operator=(UiStringLookup&&) noexcept;
    UiStringLookup(const UiStringLookup&) = delete;
    UiStringLookup& operator=(const UiStringLookup&) = delete;

    /** Streaming scanner over uistring.xml bytes (never throws on malformed XML; keeps what it parsed). */
    static UiStringLookup loadFromBytes(const uint8_t* data, size_t len);
    static UiStringLookup loadFromBytes(std::vector<uint8_t> bytes);
    static UiStringLookup loadFromFile(const std::string& path);
    static UiStringLookup loadFromFile(const std::filesystem::path& path);

    bool empty() const { return mids_.empty(); }
    bool loaded() const { return !mids_.empty(); }
    size_t size() const { return mids_.size(); }
    bool contains(int mid) const;
    /** Looks up uistring message id `mid`; nullopt when unknown. Thread-safe. */
    std::optional<std::string> lookup(int mid) const;
    /** Zero-copy lookup into the pool (view valid while this object is alive and not moved). */
    std::optional<std::string_view> lookupView(int mid) const;

    /** Bytes held by mids + offsets + pool + LRU cache (capacity based). */
    size_t memoryBytes() const;
    size_t indexBytes() const; // mids + offsets only
    size_t poolBytes() const;
    void setCacheCapacity(size_t entries);

    /** Access to the raw sorted arrays (tests / diagnostics). */
    const std::vector<int32_t>& mids() const { return mids_; }
    const std::vector<uint32_t>& offsets() const { return offsets_; }
    const std::string& pool() const { return pool_; }

private:
    struct Lru;
    static UiStringLookup parseBytes(const uint8_t* data, size_t len);
    size_t findIndex(int mid) const; // SIZE_MAX when missing

    std::vector<int32_t> mids_;
    std::vector<uint32_t> offsets_; // size = mids_.size() + 1
    std::string pool_;
    mutable std::unique_ptr<Lru> lru_;
};

} // namespace dnt
