#include "dnt_table.hpp"

#include "dnt_util.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace dnt {

namespace {

inline uint16_t rdU16(const uint8_t* d, size_t p) {
    return uint16_t(uint16_t(d[p]) | (uint16_t(d[p + 1]) << 8));
}

inline int32_t rdS32(const uint8_t* d, size_t p) {
    return int32_t(uint32_t(d[p]) | (uint32_t(d[p + 1]) << 8) | (uint32_t(d[p + 2]) << 16) | (uint32_t(d[p + 3]) << 24));
}

inline uint32_t rdU32(const uint8_t* d, size_t p) { return uint32_t(rdS32(d, p)); }

inline int64_t rdS64(const uint8_t* d, size_t p) {
    uint64_t lo = rdU32(d, p);
    uint64_t hi = rdU32(d, p + 4);
    return int64_t(lo | (hi << 32));
}

inline float rdF32(const uint8_t* d, size_t p) {
    uint32_t bits = rdU32(d, p);
    float f;
    std::memcpy(&f, &bits, sizeof(f));
    return f;
}

constexpr int64_t MAX_DNT_ROWS = 50000000LL;

} // namespace

std::string DntTable::decodeString(const uint8_t* p, size_t len) { return util::decodeDntString(p, len); }

DntTable DntTable::parse(const uint8_t* data, size_t len, std::optional<bool> extHint) {
    std::vector<uint8_t> copy;
    if (data && len) copy.assign(data, data + len);
    return parse(std::move(copy), extHint);
}

DntTable DntTable::parse(std::vector<uint8_t> bytes, std::optional<bool> extHint) {
    if (extHint.has_value()) return parseImpl(bytes, *extHint);
    try {
        return parseImpl(bytes, false);
    } catch (const DntFormatException& dntErr) {
        try {
            return parseImpl(bytes, true);
        } catch (const DntFormatException&) {
            throw dntErr;
        }
    }
}

DntTable DntTable::parseDnt(std::vector<uint8_t>& d) {
    const size_t len = d.size();
    const uint8_t* base = d.data();
    if (len < 10) throw DntFormatException("too short for DNT header");
    int version = int16_t(rdU16(base, 0));
    int reversion = int16_t(rdU16(base, 2));
    int fieldCount = int16_t(rdU16(base, 4));
    int64_t dataCountL = rdS32(base, 6);
    if (fieldCount < 0 || fieldCount > 4096) throw DntFormatException("bad field count " + std::to_string(fieldCount));
    if (dataCountL < 0 || dataCountL > MAX_DNT_ROWS) throw DntFormatException("bad row count " + std::to_string(dataCountL));
    size_t dataCount = size_t(dataCountL);
    size_t p = 10;
    if (reversion > 0) {
        if (size_t(reversion) > len) throw DntFormatException("reversion length too big");
        p += size_t(reversion);
    }
    if (p > len) throw DntFormatException("truncated header");

    std::vector<Column> columns;
    columns.reserve(size_t(fieldCount));
    for (int i = 0; i < fieldCount; ++i) {
        if (p + 2 > len) throw DntFormatException("truncated column " + std::to_string(i));
        size_t nameLen = rdU16(base, p);
        p += 2;
        if (p + nameLen + 1 > len) throw DntFormatException("truncated column name " + std::to_string(i));
        Column col;
        col.name.assign(reinterpret_cast<const char*>(base + p), nameLen);
        p += nameLen;
        uint8_t type = base[p++];
        if (type > TYPE_INT64) throw DntFormatException("bad column type " + std::to_string(type));
        col.type = type;
        columns.push_back(std::move(col));
    }

    DntTable t;
    t.ext_ = false;
    t.version_ = version;
    t.reversionLen_ = reversion;
    t.columns_ = std::move(columns);
    t.rowIds_.resize(dataCount);
    t.rowOffsets_.resize(dataCount);

    for (size_t r = 0; r < dataCount; ++r) {
        if (p + 4 > len) throw DntFormatException("truncated row " + std::to_string(r));
        t.rowIds_[r] = rdS32(base, p);
        t.rowOffsets_[r] = uint32_t(p);
        p += 4;
        for (size_t c = 0; c < t.columns_.size(); ++c) {
            uint8_t type = t.columns_[c].type;
            if (type == TYPE_STRING) {
                if (p + 2 > len)
                    throw DntFormatException("truncated string length row " + std::to_string(r) + " col " + std::to_string(c));
                size_t sl = rdU16(base, p);
                p += 2 + sl;
                if (p > len) throw DntFormatException("truncated string row " + std::to_string(r) + " col " + std::to_string(c));
            } else {
                p += (type == TYPE_INT64) ? 8 : 4;
                if (p > len) throw DntFormatException("truncated field row " + std::to_string(r) + " col " + std::to_string(c));
            }
        }
    }
    t.rowsEnd_ = p;
    size_t remaining = len - p;
    bool trailer = false;
    if (remaining == TRAILER_LEN && base[p] == 5 && std::memcmp(base + p + 1, "THEND", 5) == 0) trailer = true;
    if (!trailer && remaining != 0) throw DntFormatException("unexpected trailing data (" + std::to_string(remaining) + " bytes) after rows");
    t.trailerOk_ = trailer;
    return t;
}

DntTable DntTable::parseExt(std::vector<uint8_t>& d) {
    const size_t len = d.size();
    const uint8_t* base = d.data();
    if (len < 12) throw DntFormatException("too short for EXT header");
    int version = rdS32(base, 0);
    int fieldCount = rdS32(base, 4);
    int64_t dataCountL = int64_t(rdU32(base, 8));
    if (fieldCount < 0 || fieldCount > 4096) throw DntFormatException("bad EXT field count " + std::to_string(fieldCount));
    if (dataCountL < 0 || dataCountL > MAX_DNT_ROWS) throw DntFormatException("bad EXT row count " + std::to_string(dataCountL));
    size_t dataCount = size_t(dataCountL);
    size_t p = 12;

    std::vector<Column> columns;
    columns.reserve(size_t(fieldCount));
    for (int i = 0; i < fieldCount; ++i) {
        if (p + 68 > len) throw DntFormatException("truncated EXT column " + std::to_string(i));
        size_t n = 0;
        while (n < 64 && base[p + n] != 0) ++n;
        Column col;
        col.name.assign(reinterpret_cast<const char*>(base + p), n);
        p += 64;
        int type = rdS32(base, p);
        p += 4;
        if (type < 0 || type > TYPE_INT64) throw DntFormatException("bad EXT column type " + std::to_string(type));
        col.type = uint8_t(type);
        columns.push_back(std::move(col));
    }

    DntTable t;
    t.ext_ = true;
    t.version_ = version;
    t.reversionLen_ = 0;
    t.columns_ = std::move(columns);
    t.rowIds_.resize(dataCount);
    t.rowOffsets_.resize(dataCount);

    for (size_t r = 0; r < dataCount; ++r) {
        if (p + 4 > len) throw DntFormatException("truncated row " + std::to_string(r));
        t.rowIds_[r] = rdS32(base, p);
        t.rowOffsets_[r] = uint32_t(p);
        p += 4;
        for (size_t c = 0; c < t.columns_.size(); ++c) {
            uint8_t type = t.columns_[c].type;
            if (type == TYPE_STRING) {
                if (p + 2 > len)
                    throw DntFormatException("truncated string length row " + std::to_string(r) + " col " + std::to_string(c));
                size_t sl = rdU16(base, p);
                p += 2 + sl;
                if (p > len) throw DntFormatException("truncated string row " + std::to_string(r) + " col " + std::to_string(c));
            } else {
                p += (type == TYPE_INT64) ? 8 : 4;
                if (p > len) throw DntFormatException("truncated field row " + std::to_string(r) + " col " + std::to_string(c));
            }
        }
    }
    t.rowsEnd_ = p;
    size_t remaining = len - p;
    bool trailer = false;
    if (remaining == TRAILER_LEN && base[p] == 5 && std::memcmp(base + p + 1, "THEND", 5) == 0) trailer = true;
    if (!trailer && remaining != 0) throw DntFormatException("unexpected trailing data (" + std::to_string(remaining) + " bytes) after rows");
    t.trailerOk_ = trailer;
    return t;
}

DntTable DntTable::parseImpl(std::vector<uint8_t>& d, bool ext) {
    DntTable t = ext ? parseExt(d) : parseDnt(d);

    // Finalize column lookup maps + type cache.
    t.types_.resize(t.columns_.size());
    t.columnIndex_.reserve(t.columns_.size() * 2 + 16);
    for (size_t i = 0; i < t.columns_.size(); ++i) {
        t.types_[i] = t.columns_[i].type;
        t.columnIndex_.emplace(util::asciiLower(t.columns_[i].name), int(i));
    }

    // Row id ordering: sorted tables need no extra index; unsorted tables get a sorted order array.
    const size_t n = t.rowIds_.size();
    bool sorted = true;
    for (size_t i = 1; i < n; ++i) {
        if (t.rowIds_[i] < t.rowIds_[i - 1]) {
            sorted = false;
            break;
        }
    }
    t.rowIdSorted_ = sorted;
    if (!sorted && n > 1) {
        t.rowOrder_.resize(n);
        for (size_t i = 0; i < n; ++i) t.rowOrder_[i] = uint32_t(i);
        std::stable_sort(t.rowOrder_.begin(), t.rowOrder_.end(),
                         [&t](uint32_t a, uint32_t b) { return t.rowIds_[a] < t.rowIds_[b]; });
    }

    // Transfer ownership of the bytes last so a failed parse leaves the caller's buffer intact
    // (DntTable.parse tries the .dnt layout first, then the .ext layout on the same buffer).
    t.data_ = std::move(d);
    return t;
}

int DntTable::columnIndex(std::string_view name) const {
    std::string low = util::asciiLower(name);
    auto it = columnIndex_.find(low);
    if (it != columnIndex_.end()) return it->second;
    if (!low.empty() && low[0] == '_') {
        it = columnIndex_.find(low.substr(1));
        if (it != columnIndex_.end()) return it->second;
    }
    low.insert(low.begin(), '_');
    it = columnIndex_.find(low);
    return it == columnIndex_.end() ? -1 : it->second;
}

int DntTable::indexOfRowId(int32_t rowId) const {
    const size_t n = rowIds_.size();
    if (n == 0) return -1;
    if (rowIdSorted_) {
        auto it = std::lower_bound(rowIds_.begin(), rowIds_.end(), rowId);
        if (it != rowIds_.end() && *it == rowId) return int(it - rowIds_.begin());
        return -1;
    }
    auto it = std::lower_bound(rowOrder_.begin(), rowOrder_.end(), rowId,
                               [this](uint32_t idx, int32_t v) { return rowIds_[idx] < v; });
    if (it != rowOrder_.end() && rowIds_[*it] == rowId) return int(*it);
    return -1;
}

bool DntTable::sameSchema(const DntTable& other) const {
    if (columns_.size() != other.columns_.size()) return false;
    for (size_t i = 0; i < columns_.size(); ++i) {
        if (columns_[i].type != other.columns_[i].type) return false;
        if (columns_[i].name != other.columns_[i].name) return false;
    }
    return true;
}

size_t DntTable::cellOffset(size_t row, size_t col) const {
    size_t p = size_t(rowOffsets_[row]) + 4;
    const uint8_t* d = data_.data();
    for (size_t c = 0; c < col; ++c) {
        uint8_t type = types_[c];
        if (type == TYPE_STRING) {
            p += 2 + size_t(rdU16(d, p));
        } else {
            p += (type == TYPE_INT64) ? 8 : 4;
        }
    }
    return p;
}

const uint8_t* DntTable::rawStringData(size_t row, size_t col, size_t* lenOut) const {
    if (lenOut) *lenOut = 0;
    if (types_[col] != TYPE_STRING) return nullptr;
    size_t p = cellOffset(row, col);
    size_t l = rdU16(data_.data(), p);
    if (lenOut) *lenOut = l;
    return data_.data() + p + 2;
}

std::string DntTable::getString(size_t row, size_t col) const {
    if (types_[col] != TYPE_STRING) return format(row, col);
    size_t l = 0;
    const uint8_t* p = rawStringData(row, col, &l);
    return l == 0 ? std::string() : util::decodeDntString(p, l);
}

long long DntTable::getLong(size_t row, size_t col) const {
    uint8_t type = types_[col];
    if (type == TYPE_STRING) return 0;
    size_t p = cellOffset(row, col);
    if (type == TYPE_INT64) return rdS64(data_.data(), p);
    return rdS32(data_.data(), p);
}

double DntTable::getDouble(size_t row, size_t col) const {
    uint8_t type = types_[col];
    size_t p = cellOffset(row, col);
    if (type == TYPE_PER || type == TYPE_FLOAT) return double(rdF32(data_.data(), p));
    if (type == TYPE_INT64) return double(rdS64(data_.data(), p));
    return double(getLong(row, col));
}

std::string DntTable::format(size_t row, size_t col) const {
    uint8_t type = types_[col];
    if (type == TYPE_STRING) return getString(row, col);
    size_t p = cellOffset(row, col);
    const uint8_t* d = data_.data();
    switch (type) {
        case TYPE_BOOL: return rdS32(d, p) != 0 ? "true" : "false";
        case TYPE_INT64: return std::to_string(rdS64(d, p));
        case TYPE_INT:
        case TYPE_NA: return std::to_string(rdS32(d, p));
        case TYPE_PER:
        case TYPE_FLOAT: {
            float f = rdF32(d, p);
            if (std::isfinite(f) && f == float(int(f)) && std::fabs(f) < 1e7f) return std::to_string(int(f));
            if (std::isnan(f)) return "NaN";
            if (std::isinf(f)) return f < 0 ? "-Infinity" : "Infinity";
            return util::formatG6(f);
        }
        default: return {};
    }
}

bool DntTable::cellContains(size_t row, size_t col, std::string_view needleLower) const {
    if (types_[col] == TYPE_STRING) {
        size_t l = 0;
        const uint8_t* p = rawStringData(row, col, &l);
        if (l == 0) return false;
        // ASCII-only fast path: lowercase bytes directly without decoding when needle is ASCII.
        bool ascii = true;
        for (size_t i = 0; i < l; ++i)
            if (p[i] >= 0x80) { ascii = false; break; }
        if (ascii && needleLower.size() <= l) {
            std::string low(reinterpret_cast<const char*>(p), l);
            util::asciiLowerInPlace(low);
            return low.find(needleLower) != std::string::npos;
        }
        std::string s = util::decodeDntString(p, l);
        util::asciiLowerInPlace(s);
        return s.find(needleLower) != std::string::npos;
    }
    std::string s = format(row, col);
    util::asciiLowerInPlace(s);
    return s.find(needleLower) != std::string::npos;
}

} // namespace dnt
