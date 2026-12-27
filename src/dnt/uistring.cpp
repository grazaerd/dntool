#include "uistring.hpp"

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <list>
#include <mutex>
#include <unordered_map>

namespace dnt {

struct UiStringLookup::Lru {
    using Item = std::pair<int32_t, std::string>;
    using List = std::list<Item>;
    std::mutex mutex;
    size_t capacity = 256;
    List items; // most recent first
    std::unordered_map<int32_t, List::iterator> map;
};

namespace {

constexpr size_t NPOS = size_t(-1);

inline bool isXmlSpace(uint8_t c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

inline bool at(const uint8_t* d, size_t len, size_t pos, const char* s, size_t n) {
    return pos <= len && n <= len - pos && std::memcmp(d + pos, s, n) == 0;
}

size_t findSeq(const uint8_t* d, size_t len, size_t pos, const char* s, size_t n) {
    if (pos > len || len - pos < n) return NPOS;
    const uint8_t* p = d + pos;
    const uint8_t* last = d + len - n; // last possible start
    while (p <= last) {
        const uint8_t* q = static_cast<const uint8_t*>(std::memchr(p, s[0], size_t(last - p) + 1));
        if (!q) return NPOS;
        if (std::memcmp(q, s, n) == 0) return size_t(q - d);
        p = q + 1;
    }
    return NPOS;
}

size_t findTagEnd(const uint8_t* d, size_t len, size_t pos) {
    uint8_t quote = 0;
    for (size_t i = pos + 1; i < len; ++i) {
        uint8_t c = d[i];
        if (quote) {
            if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            return i;
        }
    }
    return NPOS;
}

/** Extracts a decimal `mid` attribute from the tag body [a, b); returns -1 when missing/invalid. */
int64_t parseMidAttr(const uint8_t* d, size_t a, size_t b) {
    size_t i = a;
    while (i < b) {
        while (i < b && isXmlSpace(d[i])) ++i;
        size_t ns = i;
        while (i < b && !isXmlSpace(d[i]) && d[i] != '=' && d[i] != '/' && d[i] != '>') ++i;
        size_t ne = i;
        while (i < b && isXmlSpace(d[i])) ++i;
        if (i < b && d[i] == '=') {
            ++i;
            while (i < b && isXmlSpace(d[i])) ++i;
            uint8_t q = 0;
            if (i < b && (d[i] == '"' || d[i] == '\'')) q = d[i++];
            size_t vs = i;
            if (q) {
                while (i < b && d[i] != q) ++i;
            } else {
                while (i < b && !isXmlSpace(d[i]) && d[i] != '>') ++i;
            }
            size_t ve = i;
            if (q && i < b) ++i;
            if (ne - ns == 3 && std::memcmp(d + ns, "mid", 3) == 0) {
                size_t k = vs;
                while (k < ve && isXmlSpace(d[k])) ++k;
                if (k >= ve) return -1;
                int64_t v = 0;
                size_t digits = 0;
                for (; k < ve; ++k) {
                    if (d[k] < '0' || d[k] > '9') return -1;
                    v = v * 10 + (d[k] - '0');
                    if (++digits > 10) return -1;
                }
                return v <= INT32_MAX ? v : -1;
            }
        } else if (i == ns) {
            ++i;
        }
    }
    return -1;
}

inline void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back(char(cp));
    } else if (cp < 0x800) {
        out.push_back(char(0xC0 | (cp >> 6)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(char(0xE0 | (cp >> 12)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back(char(0xF0 | (cp >> 18)));
        out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(char(0x80 | (cp & 0x3F)));
    }
}

/** Appends XML character data [a, b) to `pool`, decoding the five predefined entities and numeric refs. */
void appendCharData(std::string& pool, const uint8_t* d, size_t a, size_t b) {
    size_t pos = a;
    while (pos < b) {
        const uint8_t* amp = static_cast<const uint8_t*>(std::memchr(d + pos, '&', b - pos));
        if (!amp) {
            pool.append(reinterpret_cast<const char*>(d + pos), b - pos);
            return;
        }
        size_t ap = size_t(amp - d);
        pool.append(reinterpret_cast<const char*>(d + pos), ap - pos);
        size_t semi = ap + 1;
        while (semi < b && semi - ap <= 12 && d[semi] != ';') ++semi;
        bool ok = false;
        if (semi < b && d[semi] == ';') {
            size_t n = semi - (ap + 1);
            const uint8_t* s = d + ap + 1;
            if (n == 3 && std::memcmp(s, "amp", 3) == 0) { pool.push_back('&'); ok = true; }
            else if (n == 2 && std::memcmp(s, "lt", 2) == 0) { pool.push_back('<'); ok = true; }
            else if (n == 2 && std::memcmp(s, "gt", 2) == 0) { pool.push_back('>'); ok = true; }
            else if (n == 4 && std::memcmp(s, "quot", 4) == 0) { pool.push_back('"'); ok = true; }
            else if (n == 4 && std::memcmp(s, "apos", 4) == 0) { pool.push_back('\''); ok = true; }
            else if (n >= 2 && s[0] == '#') {
                uint32_t cp = 0;
                bool hex = (s[1] == 'x' || s[1] == 'X');
                size_t k = hex ? 2 : 1;
                bool valid = k < n;
                for (; k < n; ++k) {
                    uint8_t c = s[k];
                    uint32_t digit;
                    if (c >= '0' && c <= '9') digit = uint32_t(c - '0');
                    else if (hex && c >= 'a' && c <= 'f') digit = uint32_t(c - 'a' + 10);
                    else if (hex && c >= 'A' && c <= 'F') digit = uint32_t(c - 'A' + 10);
                    else { valid = false; break; }
                    cp = cp * (hex ? 16 : 10) + digit;
                    if (cp > 0x10FFFF) { valid = false; break; }
                }
                if (valid && cp != 0) {
                    appendUtf8(pool, cp);
                    ok = true;
                }
            }
        }
        if (ok) {
            pos = semi + 1;
        } else {
            pool.push_back('&');
            pos = ap + 1;
        }
    }
}

} // namespace

UiStringLookup::UiStringLookup() : lru_(std::make_unique<Lru>()) {}
UiStringLookup::~UiStringLookup() = default;
UiStringLookup::UiStringLookup(UiStringLookup&&) noexcept = default;
UiStringLookup& UiStringLookup::operator=(UiStringLookup&&) noexcept = default;

UiStringLookup UiStringLookup::loadFromBytes(const uint8_t* data, size_t len) {
    UiStringLookup out = parseBytes(data, len);
    return out;
}

UiStringLookup UiStringLookup::loadFromBytes(std::vector<uint8_t> bytes) {
    return loadFromBytes(bytes.data(), bytes.size());
}

UiStringLookup UiStringLookup::loadFromFile(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return UiStringLookup();
    in.seekg(0, std::ios::end);
    std::streamoff sz = in.tellg();
    if (sz <= 0) return UiStringLookup();
    in.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes;
    bytes.resize(size_t(sz));
    in.read(reinterpret_cast<char*>(bytes.data()), sz);
    if (!in) bytes.resize(size_t(in.gcount()));
    return loadFromBytes(bytes.data(), bytes.size());
}

UiStringLookup UiStringLookup::loadFromFile(const std::string& path) { return loadFromFile(std::filesystem::path(path)); }

UiStringLookup UiStringLookup::parseBytes(const uint8_t* d, size_t len) {
    UiStringLookup out;
    if (!d || len == 0) return out;

    struct Tmp {
        int32_t mid;
        uint32_t off;
        uint32_t len;
    };
    std::string pool;
    pool.reserve(len / 2 + len / 8); // ~0.625 * xml size: avoids reallocation for CDATA-only files
    std::vector<Tmp> tmp;
    tmp.reserve(1 << 17);

    size_t pos = 0;
    if (len >= 3 && d[0] == 0xEF && d[1] == 0xBB && d[2] == 0xBF) pos = 3;

    while (pos < len) {
        const uint8_t* lt = static_cast<const uint8_t*>(std::memchr(d + pos, '<', len - pos));
        if (!lt) break;
        size_t p = size_t(lt - d);
        if (at(d, len, p, "<!--", 4)) {
            size_t e = findSeq(d, len, p + 4, "-->", 3);
            pos = e == NPOS ? len : e + 3;
            continue;
        }
        if (at(d, len, p, "<![CDATA[", 9)) {
            size_t e = findSeq(d, len, p + 9, "]]>", 3);
            pos = e == NPOS ? len : e + 3;
            continue;
        }
        if (at(d, len, p, "<?", 2)) {
            size_t e = findSeq(d, len, p + 2, "?>", 2);
            pos = e == NPOS ? len : e + 2;
            continue;
        }
        if (at(d, len, p, "<!", 2) || at(d, len, p, "</", 2)) {
            size_t e = findSeq(d, len, p + 2, ">", 1);
            pos = e == NPOS ? len : e + 1;
            continue;
        }

        size_t te = findTagEnd(d, len, p);
        if (te == NPOS) break;
        size_t ns = p + 1;
        size_t ne = ns;
        while (ne < te && !isXmlSpace(d[ne]) && d[ne] != '/' && d[ne] != '>') ++ne;
        bool isMessage = (ne - ns == 7) && std::memcmp(d + ns, "message", 7) == 0;
        if (!isMessage) {
            pos = te + 1;
            continue;
        }

        int64_t mid = parseMidAttr(d, ns, te);
        size_t k = te;
        while (k > p && isXmlSpace(d[k - 1])) --k;
        bool selfClose = (k > p && d[k - 1] == '/');
        bool closed = selfClose;
        size_t after = te + 1;
        size_t startOff = pool.size();
        if (!selfClose) {
            size_t q = te + 1;
            while (q < len) {
                const uint8_t* lt2 = static_cast<const uint8_t*>(std::memchr(d + q, '<', len - q));
                if (!lt2) break;
                size_t r = size_t(lt2 - d);
                if (at(d, len, r, "</message", 9)) {
                    appendCharData(pool, d, q, r);
                    size_t e = findSeq(d, len, r + 2, ">", 1);
                    after = e == NPOS ? len : e + 1;
                    closed = true;
                    break;
                }
                if (at(d, len, r, "<![CDATA[", 9)) {
                    appendCharData(pool, d, q, r);
                    size_t e = findSeq(d, len, r + 9, "]]>", 3);
                    size_t ce = e == NPOS ? len : e;
                    if (ce > r + 9) pool.append(reinterpret_cast<const char*>(d + r + 9), ce - (r + 9));
                    q = e == NPOS ? len : e + 3;
                    continue;
                }
                if (at(d, len, r, "<!--", 4)) {
                    appendCharData(pool, d, q, r);
                    size_t e = findSeq(d, len, r + 4, "-->", 3);
                    q = e == NPOS ? len : e + 3;
                    continue;
                }
                // Nested markup inside <message>: keep the text around it, ignore the tags themselves.
                appendCharData(pool, d, q, r);
                size_t e = findTagEnd(d, len, r);
                q = e == NPOS ? len : e + 1;
            }
        }
        if (closed) {
            if (mid >= 0) tmp.push_back({int32_t(mid), uint32_t(startOff), uint32_t(pool.size() - startOff)});
            pos = after;
        } else {
            // Unterminated message: drop partial text (the reference streaming parser only stores on END_ELEMENT).
            pool.resize(startOff);
            if (selfClose) pos = after; else break;
        }
    }

    bool sortedUnique = true;
    for (size_t i = 1; i < tmp.size(); ++i) {
        if (tmp[i].mid <= tmp[i - 1].mid) {
            sortedUnique = false;
            break;
        }
    }
    if (sortedUnique) {
        out.mids_.resize(tmp.size());
        out.offsets_.resize(tmp.size() + 1);
        for (size_t i = 0; i < tmp.size(); ++i) {
            out.mids_[i] = tmp[i].mid;
            out.offsets_[i] = tmp[i].off;
        }
        out.offsets_[tmp.size()] = uint32_t(pool.size());
        out.pool_ = std::move(pool);
    } else {
        std::stable_sort(tmp.begin(), tmp.end(), [](const Tmp& a, const Tmp& b) { return a.mid < b.mid; });
        // Later entries overwrite earlier ones for duplicate mids (HashMap.put semantics).
        std::string np;
        np.reserve(pool.size());
        out.mids_.reserve(tmp.size());
        out.offsets_.reserve(tmp.size() + 1);
        for (size_t i = 0; i < tmp.size();) {
            size_t j = i + 1;
            while (j < tmp.size() && tmp[j].mid == tmp[i].mid) ++j;
            const Tmp& keep = tmp[j - 1];
            out.mids_.push_back(keep.mid);
            out.offsets_.push_back(uint32_t(np.size()));
            np.append(pool, keep.off, keep.len);
            i = j;
        }
        out.offsets_.push_back(uint32_t(np.size()));
        out.pool_ = std::move(np);
    }
    out.pool_.shrink_to_fit();
    out.mids_.shrink_to_fit();
    out.offsets_.shrink_to_fit();
    return out;
}

size_t UiStringLookup::findIndex(int mid) const {
    auto it = std::lower_bound(mids_.begin(), mids_.end(), int32_t(mid));
    if (it == mids_.end() || *it != mid) return NPOS;
    return size_t(it - mids_.begin());
}

bool UiStringLookup::contains(int mid) const { return findIndex(mid) != NPOS; }

std::optional<std::string_view> UiStringLookup::lookupView(int mid) const {
    size_t idx = findIndex(mid);
    if (idx == NPOS) return std::nullopt;
    uint32_t a = offsets_[idx];
    uint32_t b = offsets_[idx + 1];
    return std::string_view(pool_.data() + a, b - a);
}

std::optional<std::string> UiStringLookup::lookup(int mid) const {
    if (lru_) {
        std::lock_guard<std::mutex> lock(lru_->mutex);
        auto it = lru_->map.find(int32_t(mid));
        if (it != lru_->map.end()) {
            lru_->items.splice(lru_->items.begin(), lru_->items, it->second);
            return it->second->second;
        }
    }
    size_t idx = findIndex(mid);
    if (idx == NPOS) return std::nullopt;
    uint32_t a = offsets_[idx];
    uint32_t b = offsets_[idx + 1];
    std::string s(pool_.data() + a, b - a);
    if (lru_) {
        std::lock_guard<std::mutex> lock(lru_->mutex);
        auto it = lru_->map.find(int32_t(mid));
        if (it != lru_->map.end()) {
            lru_->items.splice(lru_->items.begin(), lru_->items, it->second);
            return it->second->second;
        }
        lru_->items.emplace_front(int32_t(mid), s);
        lru_->map.emplace(int32_t(mid), lru_->items.begin());
        while (lru_->items.size() > lru_->capacity) {
            auto last = std::prev(lru_->items.end());
            lru_->map.erase(last->first);
            lru_->items.pop_back();
        }
    }
    return s;
}

void UiStringLookup::setCacheCapacity(size_t entries) {
    if (!lru_) return;
    std::lock_guard<std::mutex> lock(lru_->mutex);
    lru_->capacity = entries;
    while (lru_->items.size() > lru_->capacity) {
        auto last = std::prev(lru_->items.end());
        lru_->map.erase(last->first);
        lru_->items.pop_back();
    }
}

size_t UiStringLookup::indexBytes() const { return mids_.capacity() * sizeof(int32_t) + offsets_.capacity() * sizeof(uint32_t); }
size_t UiStringLookup::poolBytes() const { return pool_.capacity(); }

size_t UiStringLookup::memoryBytes() const {
    size_t bytes = indexBytes() + poolBytes();
    if (lru_) {
        bytes += lru_->items.size() * (sizeof(std::pair<int32_t, std::string>) + 2 * sizeof(void*) + 32);
        bytes += lru_->map.bucket_count() * sizeof(void*) + lru_->map.size() * (sizeof(int32_t) + sizeof(void*) + 16);
    }
    return bytes;
}

} // namespace dnt
