#include "app_state.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <emmintrin.h>
#include <iterator>
#include <memory>
#include <thread>

namespace app {

namespace {

std::string toLowerAscii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::string_view baseOfPath(std::string_view p) {
    const std::size_t s = p.rfind('\\');
    return s == std::string_view::npos ? p : p.substr(s + 1);
}

// ASCII case-insensitive compare (byte-wise, like the previous per-call loops).
int ciCmp(std::string_view a, std::string_view b) {
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i) {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb) return ca < cb ? -1 : 1;
    }
    return a.size() < b.size() ? -1 : (a.size() > b.size() ? 1 : 0);
}

bool ciEndsWith(std::string_view s, std::string_view suffix) {
    if (s.size() < suffix.size()) return false;
    return ciCmp(s.substr(s.size() - suffix.size()), suffix) == 0;
}

inline unsigned char lowerAsciiByte(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c - 'A' + 'a') : c;
}

std::string normalizePath(std::string_view p) {
    std::size_t start = 0;
    while (start < p.size() && (p[start] == '\\' || p[start] == '/')) ++start;
    std::string out(p.substr(start));
    for (char& c : out) {
        if (c == '/') c = '\\';
    }
    return out;
}

bool isExtDntPath(std::string_view p, std::string& baseLower) {
    if (p.size() < 4) return false;
    auto byteAt = [&](std::size_t i) {
        char c = p[i];
        if (c == '/') c = '\\';
        return static_cast<char>(lowerAsciiByte(static_cast<unsigned char>(c)));
    };
    const std::size_t n = p.size();
    if (byteAt(n - 4) != '.' || byteAt(n - 3) != 'd' || byteAt(n - 2) != 'n' || byteAt(n - 1) != 't') return false;
    bool inExt = n >= 4 && byteAt(0) == 'e' && byteAt(1) == 'x' && byteAt(2) == 't' && byteAt(3) == '\\';
    if (!inExt) {
        for (std::size_t i = 0; i + 4 < n; ++i) {
            if (byteAt(i) == '\\' && byteAt(i + 1) == 'e' && byteAt(i + 2) == 'x' && byteAt(i + 3) == 't' &&
                byteAt(i + 4) == '\\') {
                inExt = true;
                break;
            }
        }
    }
    if (!inExt) return false;
    std::size_t slash = n;
    for (std::size_t i = n; i-- > 0;) {
        if (p[i] == '\\' || p[i] == '/') {
            slash = i;
            break;
        }
    }
    const std::size_t start = slash == n ? 0 : slash + 1;
    baseLower.resize(n - start);
    for (std::size_t i = start; i < n; ++i) {
        baseLower[i - start] = static_cast<char>(lowerAsciiByte(static_cast<unsigned char>(p[i])));
    }
    return true;
}

// Lemire-style SIMD byte scan: bulk-copy normalized paths and only run the scalar backslash
// replacement loop when a '/' is actually present (client PAK paths use '\' exclusively).
bool hasForwardSlash(std::string_view s) {
    const __m128i slash = _mm_set1_epi8('/');
    std::size_t j = 0;
    for (; j + 16 <= s.size(); j += 16) {
        const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(s.data() + j));
        if (_mm_movemask_epi8(_mm_cmpeq_epi8(v, slash)) != 0) return true;
    }
    for (; j < s.size(); ++j) {
        if (s[j] == '/') return true;
    }
    return false;
}

std::size_t hashKey(std::string_view key) {
    std::uint64_t h = 0x9E3779B97F4A7C15ull ^ static_cast<std::uint64_t>(key.size());
    std::size_t i = 0;
    for (; i + 8 <= key.size(); i += 8) {
        std::uint64_t w;
        std::memcpy(&w, key.data() + i, 8);
        h ^= w;
        h *= 0xBF58476D1CE4E5B9ull;
    }
    for (; i < key.size(); ++i) {
        h ^= static_cast<unsigned char>(key[i]);
        h *= 0x94D049BB133111EBull;
    }
    return static_cast<std::size_t>(h ^ (h >> 32));
}

// Case-insensitive glob match: '*' = any sequence (including '\'), '?' = any single char.
bool globMatch(std::string_view pat, std::string_view text) {
    std::size_t pi = 0, ti = 0;
    std::size_t star = std::string_view::npos, mark = 0;
    while (ti < text.size()) {
        if (pi < pat.size() && (pat[pi] == '?' ||
            (pat[pi] != '*' && lowerAsciiByte(static_cast<unsigned char>(pat[pi])) ==
                                   lowerAsciiByte(static_cast<unsigned char>(text[ti]))))) {
            ++pi;
            ++ti;
        } else if (pi < pat.size() && pat[pi] == '*') {
            star = pi++;
            mark = ti;
        } else if (star != std::string_view::npos) {
            pi = star + 1;
            ti = ++mark;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*') ++pi;
    return pi == pat.size();
}

bool ciContains(std::string_view hay, std::string_view needle) {
    if (needle.empty()) return true;
    if (hay.size() < needle.size()) return false;
    for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i) {
        bool ok = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (lowerAsciiByte(static_cast<unsigned char>(hay[i + j])) !=
                lowerAsciiByte(static_cast<unsigned char>(needle[j]))) {
                ok = false;
                break;
            }
        }
        if (ok) return true;
    }
    return false;
}

} // namespace

void Workspace::clear() {
    m_paks.clear();
    m_pakNames.clear();
    m_pakPaths.clear();
    m_paths.clear();
    m_refs.clear();
    m_fileSizes.clear();
    m_byLowerPath.clear();
    m_baseHead.clear();
    m_baseNext.clear();
    m_root.reset();
    m_extCounts.clear();
    m_dntByBase.clear();
    {
        std::lock_guard<std::mutex> lock(m_assetCacheMutex);
        m_assetCache.clear();
    }
    m_totalBytes = 0;
}

int Workspace::openPaks(const std::vector<std::string>& utf8Paths, std::string* error) {
    if (utf8Paths.empty()) {
        clear();
        return 0;
    }
    std::vector<std::filesystem::path> paths;
    paths.reserve(utf8Paths.size());
    for (const std::string& s : utf8Paths) paths.push_back(pak::utf8ToPath(s));

    // Open PAKs in parallel (bounded so the temporary index read buffers stay small); results
    // are assembled in input order and the first error in input order is reported, matching the
    // previous sequential loop.
    const std::size_t n = paths.size();
    std::vector<LoadedPak> slots(n);
    std::vector<std::uint8_t> slotOk(n, 0);
    std::vector<std::string> slotErrors(n);
    auto openOne = [&](std::size_t i) {
        try {
            pak::PakFile f = pak::PakFile::open(paths[i]);
            LoadedPak lp;
            lp.utf8Path = pak::pathToUtf8(paths[i]);
            lp.name = pak::pathToUtf8(paths[i].filename());
            lp.file = std::move(f);
            slots[i] = std::move(lp);
            slotOk[i] = 1;
        } catch (const std::exception& ex) {
            slotErrors[i] = ex.what();
        }
    };
    if (n <= 1) {
        openOne(0);
    } else {
        unsigned hw = std::thread::hardware_concurrency();
        if (hw == 0) hw = 1;
        const std::size_t workers = std::min<std::size_t>(n, std::min<unsigned>(hw, 8));
        std::atomic<std::size_t> next{0};
        std::vector<std::thread> threads;
        threads.reserve(workers);
        for (std::size_t t = 0; t < workers; ++t) {
            threads.emplace_back([&]() {
                for (;;) {
                    const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
                    if (i >= n) break;
                    openOne(i);
                }
            });
        }
        for (std::thread& t : threads) t.join();
    }

    std::vector<LoadedPak> loaded;
    loaded.reserve(n);
    int ok = 0;
    std::string firstError;
    for (std::size_t i = 0; i < n; ++i) {
        if (slotOk[i]) {
            loaded.push_back(std::move(slots[i]));
            ++ok;
        } else if (firstError.empty()) {
            firstError = slotErrors[i];
        }
    }
    if (ok == 0) {
        if (error) *error = firstError.empty() ? "No PAK files could be opened" : firstError;
        return 0;
    }
    m_paks = std::move(loaded);
    rebuildIndex();
    if (error) {
        *error = firstError.empty() ? std::string() : ("Some PAKs failed: " + firstError);
    }
    return ok;
}

int Workspace::openPakFolder(const std::string& utf8Dir, std::string* error) {
    std::error_code ec;
    std::filesystem::path dir = pak::utf8ToPath(utf8Dir);
    std::vector<std::string> paths;
    if (std::filesystem::is_directory(dir, ec)) {
        std::vector<std::filesystem::path> found;
        for (const auto& de : std::filesystem::directory_iterator(dir, ec)) {
            if (!de.is_regular_file(ec)) continue;
            std::string ext = toLowerAscii(pak::pathToUtf8(de.path().extension()));
            if (ext == ".pak") found.push_back(de.path());
        }
        std::sort(found.begin(), found.end());
        for (const auto& f : found) paths.push_back(pak::pathToUtf8(f));
    }
    if (paths.empty()) {
        if (error) *error = "No .pak files found in the selected folder";
        return 0;
    }
    return openPaks(paths, error);
}

#ifdef DNTOOL_PROFILE_WS
static double ws_ms(std::chrono::steady_clock::time_point t) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
}
#define WS_TICK(label) do { std::fprintf(stderr, "WS_PROF %-24s %.1f ms\n", label, ws_ms(ws_t0)); } while (0)
#define WS_STEP(label, t0) do { std::fprintf(stderr, "WS_PROF %-24s %.1f ms\n", label, ws_ms(t0)); } while (0)
#else
#define WS_TICK(label) do {} while (0)
#define WS_STEP(label, t0) do {} while (0)
#endif

void Workspace::rebuildIndex() {
    const auto ws_t0 = std::chrono::steady_clock::now();
    m_pakNames.clear();
    m_pakPaths.clear();
    m_paths.clear();
    m_refs.clear();
    m_fileSizes.clear();
    m_byLowerPath.clear();
    m_baseHead.clear();
    m_baseNext.clear();
    m_root.reset();
    m_extCounts.clear();
    m_dntByBase.clear();
    {
        std::lock_guard<std::mutex> lock(m_assetCacheMutex);
        m_assetCache.clear();
    }
    m_totalBytes = 0;

    m_pakNames.reserve(m_paks.size());
    m_pakPaths.reserve(m_paks.size());
    for (const LoadedPak& lp : m_paks) {
        m_pakNames.push_back(lp.name);
        m_pakPaths.push_back(lp.utf8Path);
        m_totalBytes += lp.file.fileCount();
    }

    struct RawEntry {
        std::string path;
        EntryRef ref;
    };
    WS_TICK("paks+setup");
    const auto ws_t1 = std::chrono::steady_clock::now();
    std::vector<std::vector<RawEntry>> perPak(m_paks.size());
    {
        std::atomic<std::size_t> next{0};
        constexpr int kWorkers = 4;
        std::vector<std::thread> workers;
        workers.reserve(kWorkers - 1);
        auto worker = [&]() {
            for (;;) {
                const std::size_t pi = next.fetch_add(1, std::memory_order_relaxed);
                if (pi >= m_paks.size()) break;
                const pak::PakFile& f = m_paks[pi].file;
                std::vector<RawEntry>& out = perPak[pi];
                out.reserve(f.uniqueFileCount());
                for (std::size_t idx : f.effectiveEntryIndices()) {
                    const pak::Entry& e = f.entry(idx);
                    if (e.isTombstone()) continue;
                    std::string_view p = e.fullPath;
                    while (!p.empty() && (p.front() == '\\' || p.front() == '/')) p.remove_prefix(1);
                    if (p.empty()) continue;
                    std::string path(p.size(), '\0');
                    std::memcpy(path.data(), p.data(), p.size());
                    if (hasForwardSlash(p)) {
                        for (char& c : path) {
                            if (c == '/') c = '\\';
                        }
                    }
                    out.push_back({std::move(path), EntryRef{static_cast<int>(pi), static_cast<std::uint32_t>(idx)}});
                }
            }
        };
        for (int w = 0; w + 1 < kWorkers; ++w) workers.emplace_back(worker);
        worker();
        for (auto& w : workers) w.join();
    }
    std::size_t rawTotal = 0;
    for (const auto& v : perPak) rawTotal += v.size();
    std::vector<RawEntry> raw;
    raw.reserve(rawTotal);
    for (auto& v : perPak) {
        raw.insert(raw.end(), std::make_move_iterator(v.begin()), std::make_move_iterator(v.end()));
    }
    std::vector<std::vector<RawEntry>>().swap(perPak);
    WS_STEP("collect raw", ws_t1);
    const auto ws_t2 = std::chrono::steady_clock::now();
    // 4-way parallel sort + merge: path comparisons dominate rebuildIndex (~46 ms single-threaded
    // on 32 client PAKs), and the chunks are disjoint so no locking is needed.
    {
        const auto cmp = [](const RawEntry& a, const RawEntry& b) { return a.path < b.path; };
        constexpr int kThreads = 4;
        if (raw.size() >= 32768) {
            std::size_t b[kThreads + 1] = {0};
            for (int t = 1; t < kThreads; ++t) b[t] = raw.size() * static_cast<std::size_t>(t) / kThreads;
            b[kThreads] = raw.size();
            std::vector<std::thread> workers;
            workers.reserve(kThreads - 1);
            for (int t = 0; t + 1 < kThreads; ++t) {
                workers.emplace_back([&, t]() { std::sort(raw.begin() + b[t], raw.begin() + b[t + 1], cmp); });
            }
            std::sort(raw.begin() + b[kThreads - 1], raw.end(), cmp);
            for (auto& w : workers) w.join();
            // Custom move-merge: std::merge copy-assigns std::string (allocating 313k buffers),
            // while moving already-sorted elements costs only pointer swaps.
            std::vector<RawEntry> buf(raw.size());
            std::vector<RawEntry>* src = &raw;
            std::vector<RawEntry>* dst = &buf;
            auto merge_move = [&](std::vector<RawEntry>& s, std::size_t a0, std::size_t a1,
                                  std::size_t c0, std::size_t c1, std::vector<RawEntry>& d,
                                  std::size_t d0) {
                std::size_t out = d0;
                while (a0 < a1 && c0 < c1) {
                    d[out++] = cmp(s[a0], s[c0]) ? std::move(s[a0++]) : std::move(s[c0++]);
                }
                while (a0 < a1) d[out++] = std::move(s[a0++]);
                while (c0 < c1) d[out++] = std::move(s[c0++]);
            };
            std::vector<std::size_t> bounds(b, b + kThreads + 1);
            while (bounds.size() > 2) {
                std::vector<std::size_t> next;
                next.push_back(0);
                for (std::size_t r = 0; r + 1 < bounds.size(); r += 2) {
                    merge_move(*src, bounds[r], bounds[r + 1], bounds[r + 1], bounds[r + 2], *dst, bounds[r]);
                    next.push_back(bounds[r + 2]);
                }
                if (bounds.size() % 2 == 0) {
                    // Odd trailing run: copy/move as-is into the same offset.
                    const std::size_t last = bounds.back();
                    for (std::size_t k = next.back(); k < last; ++k) (*dst)[k] = std::move((*src)[k]);
                    next.push_back(last);
                }
                bounds = std::move(next);
                std::swap(src, dst);
            }
            if (src != &raw) raw = std::move(buf);
        } else {
            std::sort(raw.begin(), raw.end(), cmp);
        }
    }
    WS_STEP("sort raw", ws_t2);
    const auto ws_t3 = std::chrono::steady_clock::now();
    m_paths.reserve(raw.size());
    m_refs.reserve(raw.size());
    m_fileSizes.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size();) {
        std::size_t j = i + 1;
        std::size_t best = i;
        while (j < raw.size() && raw[j].path == raw[i].path) {
            const EntryRef& r = raw[j].ref;
            const EntryRef& b = raw[best].ref;
            if (r.pak > b.pak || (r.pak == b.pak && r.entry > b.entry)) best = j;
            ++j;
        }
        const EntryRef bestRef = raw[best].ref;
        const pak::Entry* bestEntry = entry(bestRef);
        m_paths.push_back(std::move(raw[best].path));
        m_refs.push_back(bestRef);
        m_fileSizes.push_back(bestEntry ? bestEntry->decompressedSize : 0u);
        i = j;
    }
    std::vector<RawEntry>().swap(raw);

    WS_STEP("dedup", ws_t3);
    const auto ws_t4 = std::chrono::steady_clock::now();
    // Extension histogram table over the effective files: ".ext" (lower-case) or the file name
    // for extension-less files. Filled while the lowercase blob is built (the extension key is
    // just a slice of the already-lowercased path), so no per-file temporary string is needed.
    struct ExtSlot {
        std::string key;
        std::size_t count = 0;
    };
    std::vector<ExtSlot> slots(256);
    std::size_t usedExt = 0;
    auto addExt = [&](std::string_view key) {
        if ((usedExt + 1) * 2 >= slots.size()) {
            std::vector<ExtSlot> grown(slots.size() * 2);
            const std::size_t gmask = grown.size() - 1;
            for (ExtSlot& s : slots) {
                if (s.count == 0) continue;
                std::size_t gi = hashKey(s.key) & gmask;
                while (grown[gi].count != 0) gi = (gi + 1) & gmask;
                grown[gi] = std::move(s);
            }
            slots = std::move(grown);
        }
        const std::size_t mask = slots.size() - 1;
        std::size_t si = hashKey(key) & mask;
        while (slots[si].count != 0) {
            if (slots[si].key == key) {
                ++slots[si].count;
                return;
            }
            si = (si + 1) & mask;
        }
        slots[si].key.assign(key);
        slots[si].count = 1;
        ++usedExt;
    };

    const auto ws_t6 = std::chrono::steady_clock::now();
    // Lowercase-path index + basename hash chains (uint32 path indices).
    // Lowercase the paths once into a contiguous blob, sort the lowercase-path index with
    // std::string_view::compare (memcmp over the already-lowercased bytes), then build the
    // basename buckets by walking m_byLowerPath backwards and prepending: every chain is in
    // ascending (lowercase full path, path index) order, exactly the old m_byBase range order.
    {
        const std::size_t n = m_paths.size();
        m_byLowerPath.resize(n);
        std::size_t totalChars = 0;
        for (const std::string& p : m_paths) totalChars += p.size();
        std::unique_ptr<char[]> lower(new char[totalChars]);
        std::vector<std::uint32_t> lowerOff(n);
        std::vector<std::uint32_t> baseStart(n);
        std::size_t off = 0;
        for (std::size_t i = 0; i < n; ++i) {
            m_byLowerPath[i] = static_cast<std::uint32_t>(i);
            lowerOff[i] = static_cast<std::uint32_t>(off);
            const std::string& p = m_paths[i];
            const std::size_t len = p.size();
            char* dst = lower.get() + off;
            std::memcpy(dst, p.data(), len);
            // Client PAK paths are already lower-case; bulk-copy and use SSE2 to detect any
            // upper-case bytes or the last '\' (base-name start) 16 bytes at a time.
            const __m128i gtA = _mm_set1_epi8('A' - 1);
            const __m128i ltZ = _mm_set1_epi8('Z' + 1);
            const __m128i slash = _mm_set1_epi8('\\');
            bool hasUpper = false;
            std::uint32_t base = 0;
            std::size_t j = 0;
            for (; j + 16 <= len; j += 16) {
                const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p.data() + j));
                const __m128i up = _mm_and_si128(_mm_cmpgt_epi8(v, gtA), _mm_cmplt_epi8(v, ltZ));
                if (_mm_movemask_epi8(up)) hasUpper = true;
                const int sm = _mm_movemask_epi8(_mm_cmpeq_epi8(v, slash));
                if (sm != 0) base = static_cast<std::uint32_t>(j + 32 - __builtin_clz(static_cast<unsigned>(sm)));
            }
            for (; j < len; ++j) {
                const unsigned char c = static_cast<unsigned char>(p[j]);
                if (c >= 'A' && c <= 'Z') hasUpper = true;
                if (c == '\\') base = static_cast<std::uint32_t>(j + 1);
            }
            if (hasUpper) {
                for (std::size_t k = 0; k < len; ++k) {
                    unsigned char c = static_cast<unsigned char>(dst[k]);
                    if (c >= 'A' && c <= 'Z') dst[k] = static_cast<char>(c - 'A' + 'a');
                }
            }
            baseStart[i] = base;
            const std::string_view lowerBase(lower.get() + off + base, len - base);
            const std::size_t dot = lowerBase.rfind('.');
            if (dot == std::string_view::npos || dot == 0) {
                const std::string_view originalBase = std::string_view(p).substr(base);
                addExt(originalBase.empty() ? std::string_view("(no name)") : originalBase);
            } else {
                addExt(lowerBase.substr(dot));
            }
            off += p.size();
        }
        WS_STEP("lower blob+ext", ws_t4);
        const auto ws_t5 = std::chrono::steady_clock::now();
        std::sort(m_byLowerPath.begin(), m_byLowerPath.end(), [&](std::uint32_t a, std::uint32_t b) {
            const std::string_view la(lower.get() + lowerOff[a], m_paths[a].size());
            const std::string_view lb(lower.get() + lowerOff[b], m_paths[b].size());
            const int c = la.compare(lb);
            return c < 0 || (c == 0 && a < b);
        });
        WS_STEP("sort byLower", ws_t5);
        m_baseNext.assign(n, 0);
        std::size_t cap = 4;
        while (cap * 3 / 4 < n) cap <<= 1;
        m_baseHead.assign(cap, 0);
        const std::size_t bmask = cap - 1;
        auto lowerBaseOf = [&](std::uint32_t i) {
            return std::string_view(lower.get() + lowerOff[i] + baseStart[i], m_paths[i].size() - baseStart[i]);
        };
        for (std::size_t oi = n; oi-- > 0;) {
            const std::uint32_t idx = m_byLowerPath[oi];
            const std::string_view base = lowerBaseOf(idx);
            std::size_t slot = hashKey(base) & bmask;
            while (m_baseHead[slot] != 0) {
                if (lowerBaseOf(m_baseHead[slot] - 1) == base) break;
                slot = (slot + 1) & bmask;
            }
            m_baseNext[idx] = m_baseHead[slot];
            m_baseHead[slot] = idx + 1;
        }
    }

    WS_STEP("base chains", ws_t6);
    const auto ws_t7 = std::chrono::steady_clock::now();
    std::string baseBuf;
    for (std::size_t i = 0; i < m_paths.size(); ++i) {
        if (isExtDntPath(m_paths[i], baseBuf)) m_dntByBase[baseBuf].push_back(m_refs[i]);
    }

    WS_STEP("dntByBase", ws_t7);
    const auto ws_t8 = std::chrono::steady_clock::now();
    m_root = std::make_unique<DirNode>();
    m_root->name = "";
    std::size_t pos = 0;
    buildTree(*m_root, pos, {});

    WS_STEP("buildTree", ws_t8);
    const auto ws_t9 = std::chrono::steady_clock::now();
    m_extCounts.reserve(usedExt);
    for (ExtSlot& s : slots) {
        if (s.count != 0) m_extCounts.emplace_back(std::move(s.key), s.count);
    }
    std::sort(m_extCounts.begin(), m_extCounts.end(), [](const auto& a, const auto& b) {
        if (a.second != b.second) return a.second > b.second;
        const int c = ciCmp(a.first, b.first);
        if (c != 0) return c < 0;
        return a.first < b.first;
    });
    WS_TICK("extCounts");
}

void Workspace::buildTree(DirNode& dir, std::size_t& pos, std::string_view prefix) {
    const auto& paths = m_paths;
    while (pos < paths.size()) {
        const std::string& path = paths[pos];
        if (path.size() <= prefix.size() || std::string_view(path).substr(0, prefix.size()) != prefix) break;
        const std::size_t sep = path.find('\\', prefix.size());
        if (sep == std::string::npos) {
            // File directly in this directory. Files arrive in sorted path order, and all files
            // of one directory share `prefix`, so `dir.files` is already sorted by name.
            FileNode fn;
            fn.name.assign(path, prefix.size(), std::string::npos);
            fn.ref = m_refs[pos];
            fn.size = m_fileSizes[pos];
            fn.encrypted = false; // computed lazily if needed; avoids 16-byte read per entry
            dir.files.push_back(std::move(fn));
            ++pos;
            continue;
        }
        const std::string dirName = path.substr(prefix.size(), sep - prefix.size());
        auto child = std::make_unique<DirNode>();
        child->name = dirName;
        const std::size_t before = pos;
        // Prefix view points into the stable m_paths[pos] string: no per-directory prefix copy.
        buildTree(*child, pos, std::string_view(path).substr(0, sep + 1));
        if (pos == before) {
            // safety: avoid infinite loop on unexpected path shapes
            ++pos;
            continue;
        }
        // Directories are discovered in sorted path order, so child->dirs is already name-sorted.
        dir.dirs.push_back(std::move(child));
    }
}

const pak::Entry* Workspace::entry(const EntryRef& ref) const {
    if (ref.pak < 0 || ref.pak >= static_cast<int>(m_paks.size())) return nullptr;
    const pak::PakFile& f = m_paks[static_cast<std::size_t>(ref.pak)].file;
    if (ref.entry >= f.entries().size()) return nullptr;
    return &f.entry(ref.entry);
}

const std::string* Workspace::pakName(const EntryRef& ref) const {
    if (ref.pak < 0 || ref.pak >= static_cast<int>(m_paks.size())) return nullptr;
    return &m_paks[static_cast<std::size_t>(ref.pak)].name;
}

const pak::PakFile* Workspace::pakFile(int index) const {
    if (index < 0 || index >= static_cast<int>(m_paks.size())) return nullptr;
    return &m_paks[static_cast<std::size_t>(index)].file;
}

bool Workspace::read(const EntryRef& ref, std::vector<std::uint8_t>& out, std::string* error) const {
    const pak::Entry* e = entry(ref);
    if (!e) {
        if (error) *error = "Invalid PAK entry reference";
        return false;
    }
    try {
        m_paks[static_cast<std::size_t>(ref.pak)].file.readSubfile(*e, out);
        return true;
    } catch (const std::exception& ex) {
        if (error) *error = ex.what();
        return false;
    }
}

EntryRef Workspace::find(std::string_view fullPathNoLeadingSlash) const {
    const std::string key = normalizePath(fullPathNoLeadingSlash);
    auto it = std::lower_bound(m_paths.begin(), m_paths.end(), key);
    if (it == m_paths.end() || *it != key) return EntryRef{};
    return m_refs[static_cast<std::size_t>(it - m_paths.begin())];
}

EntryRef Workspace::findIgnoreCase(std::string_view fullPathNoLeadingSlash) const {
    const std::string needle = normalizePath(fullPathNoLeadingSlash);
    auto it = std::lower_bound(m_byLowerPath.begin(), m_byLowerPath.end(), needle, [this](std::uint32_t idx, const std::string& key) {
        return ciCmp(m_paths[idx], key) < 0;
    });
    for (; it != m_byLowerPath.end(); ++it) {
        const std::string& p = m_paths[*it];
        if (ciCmp(p, needle) != 0) break;
        return m_refs[*it];
    }
    return EntryRef{};
}

EntryRef Workspace::findAsset(std::string_view fileName, std::string_view preferDir) const {
    std::string name(fileName);
    // Trim ASCII whitespace, strip any path, convert '/' to '\', lowercase, strip trailing dots.
    auto isSpace = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\0'; };
    std::size_t a = 0, b = name.size();
    while (a < b && isSpace(name[a])) ++a;
    while (b > a && isSpace(name[b - 1])) --b;
    name = name.substr(a, b - a);
    for (char& c : name) {
        if (c == '/') c = '\\';
    }
    const std::size_t sl = name.rfind('\\');
    if (sl != std::string::npos) name = name.substr(sl + 1);
    while (!name.empty() && name.back() == '.') name.pop_back();
    if (name.empty()) return EntryRef{};
    const std::string fnLower = toLowerAscii(name);

    std::string dir;
    {
        std::string d(preferDir);
        for (char& c : d) {
            if (c == '/') c = '\\';
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        while (!d.empty() && d.front() == '\\') d.erase(d.begin());
        while (!d.empty() && d.back() == '\\') d.pop_back();
        dir = std::move(d);
    }
    const std::string cacheKey = dir + "\x1f" + fnLower;
    std::lock_guard<std::mutex> cacheLock(m_assetCacheMutex);
    auto cit = m_assetCache.find(cacheKey);
    if (cit != m_assetCache.end()) return cit->second;

    std::string parentDir;
    {
        const std::size_t cut = dir.rfind('\\');
        if (cut != std::string::npos) parentDir = dir.substr(0, cut);
    }
    std::string ext;
    {
        const std::size_t dot = fnLower.rfind('.');
        if (dot != std::string::npos) ext = fnLower.substr(dot + 1);
    }
    std::vector<std::string> preferred;
    if (ext == "ptc" || ext == "eff" || ext == "ptcc" || ext == "efff" || ext == "effff" || ext == "pt" || ext == "ef") {
        preferred = {"resource\\particle", "resource\\particle\\machina", "resource\\effect", "resource\\stateeffect",
                     "resource\\weapon\\effect_obj", "mapdata\\resource\\particle"};
    } else if (ext == "wav" || ext == "ogg" || ext == "mp3") {
        if (dir.rfind("mapdata\\resource\\prop", 0) == 0) preferred = {"mapdata\\resource\\sound", "resource\\sound"};
        else preferred = {"resource\\sound", "mapdata\\resource\\sound"};
    } else if (ext == "dds" || ext == "dxt" || ext == "tga") {
        preferred = {"resource\\particle", "resource\\effect", "resource\\char", "resource\\texture", "resource\\weapon",
                     "resource\\uitemplatetexture", "resource\\"};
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

    struct Cand {
        std::string pathLower;
        std::string dirLower;
        int score = 0;
        EntryRef ref;
    };
    auto commonPrefix = [](const std::string& x, const std::string& y) {
        const std::size_t n = std::min(x.size(), y.size());
        std::size_t i = 0;
        while (i < n && x[i] == y[i]) ++i;
        return static_cast<int>(i);
    };
    std::vector<Cand> cands;
    // O(1) hash-bucket lookup: only paths whose lowercase file name equals fnLower are considered.
    std::uint32_t baseLink = 0;
    if (!m_baseHead.empty()) {
        const std::size_t bmask = m_baseHead.size() - 1;
        std::size_t slot = hashKey(fnLower) & bmask;
        while (m_baseHead[slot] != 0) {
            if (ciCmp(baseOfPath(m_paths[m_baseHead[slot] - 1]), fnLower) == 0) break;
            slot = (slot + 1) & bmask;
        }
        baseLink = m_baseHead[slot];
    }
    for (; baseLink != 0; baseLink = m_baseNext[baseLink - 1]) {
        const std::uint32_t pidx = baseLink - 1;
        const std::string& p = m_paths[pidx];
        const std::size_t slash = p.rfind('\\');
        Cand c;
        c.pathLower = toLowerAscii(p);
        c.dirLower = slash == std::string::npos ? std::string() : c.pathLower.substr(0, slash);
        int baseScore;
        if (c.dirLower == dir) baseScore = 0;
        else if (c.dirLower == parentDir) baseScore = 1;
        else {
            baseScore = 100;
            for (std::size_t i = 0; i < preferred.size(); ++i) {
                const std::string& root = preferred[i];
                if (c.dirLower == root ||
                    (c.dirLower.size() > root.size() && c.dirLower.compare(0, root.size(), root) == 0 &&
                     c.dirLower[root.size()] == '\\')) {
                    baseScore = 2 + static_cast<int>(i);
                    break;
                }
            }
        }
        c.score = baseScore * 1000 - commonPrefix(c.dirLower, dir);
        c.ref = m_refs[pidx];
        cands.push_back(std::move(c));
    }
    EntryRef best;
    if (!cands.empty()) {
        std::stable_sort(cands.begin(), cands.end(), [](const Cand& x, const Cand& y) { return x.score < y.score; });
        best = cands.front().ref;
    }
    m_assetCache.emplace(cacheKey, best);
    return best;
}

std::vector<std::string> Workspace::listDirectory(std::string_view dir, std::string_view extLower) const {
    std::string d;
    d.reserve(dir.size());
    for (char c : dir) {
        if (c == '/') c = '\\';
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        d.push_back(c);
    }
    while (!d.empty() && d.front() == '\\') d.erase(d.begin());
    while (!d.empty() && d.back() == '\\') d.pop_back();
    const std::string ext = toLowerAscii(extLower);
    const std::string prefix = d.empty() ? std::string() : d + "\\";
    std::vector<std::string> out;
    // Lowercase-path index: all files in `dir` form one contiguous range starting at
    // lower_bound(prefix). Avoids the old O(all files) scan (~40 ms with 313k paths).
    auto it = prefix.empty() ? m_byLowerPath.begin()
                             : std::lower_bound(m_byLowerPath.begin(), m_byLowerPath.end(), prefix,
                                                [this](std::uint32_t idx, const std::string& key) {
                                                    return ciCmp(m_paths[idx], key) < 0;
                                                });
    for (; it != m_byLowerPath.end(); ++it) {
        const std::string& p = m_paths[*it];
        if (!prefix.empty()) {
            if (p.size() < prefix.size()) continue;
            if (ciCmp(std::string_view(p).substr(0, prefix.size()), prefix) != 0) break;
            // Direct children only: a further separator means the file is in a subdirectory.
            if (p.find('\\', prefix.size()) != std::string::npos) continue;
        } else if (p.find('\\') != std::string::npos) {
            continue; // root directory listing: files without any separator
        }
        if (!ciEndsWith(p, ext)) continue;
        out.push_back(p);
    }
    std::sort(out.begin(), out.end()); // preserve the previous case-sensitive sorted order
    return out;
}

bool Workspace::findFile(std::string_view pathOrNameIgnoreCase, EntryRef& out, std::string* foundPath) const {
    const std::string needle = normalizePath(pathOrNameIgnoreCase);
    // 1) exact full path (case-insensitive) via the lowercase-path index.
    {
        auto it = std::lower_bound(m_byLowerPath.begin(), m_byLowerPath.end(), needle,
                                   [this](std::uint32_t idx, const std::string& key) { return ciCmp(m_paths[idx], key) < 0; });
        for (; it != m_byLowerPath.end(); ++it) {
            const std::string& p = m_paths[*it];
            if (ciCmp(p, needle) != 0) break;
            out = m_refs[*it];
            if (foundPath) *foundPath = p;
            return true;
        }
    }
    // 2) file name match (prefer resource\\uistring\\uistring.xml, then shortest path) via the
    //    basename bucket chain.
    std::uint32_t bestIdx = static_cast<std::uint32_t>(m_paths.size());
    const std::string baseNeedle = toLowerAscii(baseOfPath(needle));
    if (!m_baseHead.empty()) {
        const std::size_t bmask = m_baseHead.size() - 1;
        std::size_t slot = hashKey(baseNeedle) & bmask;
        while (m_baseHead[slot] != 0) {
            if (ciCmp(baseOfPath(m_paths[m_baseHead[slot] - 1]), baseNeedle) == 0) break;
            slot = (slot + 1) & bmask;
        }
        for (std::uint32_t link = m_baseHead[slot]; link != 0; link = m_baseNext[link - 1]) {
            const std::uint32_t idx = link - 1;
            const std::string& p = m_paths[idx];
            if (bestIdx == m_paths.size() || p.size() < m_paths[bestIdx].size()) bestIdx = idx;
            if (p.find("\\uistring\\") != std::string::npos) {
                bestIdx = idx;
                break;
            }
        }
    }
    if (bestIdx != m_paths.size()) {
        out = m_refs[bestIdx];
        if (foundPath) *foundPath = m_paths[bestIdx];
        return true;
    }
    return false;
}

std::vector<std::pair<std::string, EntryRef>> Workspace::listPrefix(std::string_view folderPrefix) const {
    std::string prefix = toLowerAscii(folderPrefix);
    for (char& c : prefix) {
        if (c == '/') c = '\\';
    }
    while (!prefix.empty() && prefix.front() == '\\') prefix.erase(prefix.begin());
    if (!prefix.empty() && prefix.back() != '\\') prefix.push_back('\\');
    std::vector<std::pair<std::string, EntryRef>> out;
    // Lowercase-path index: all files under one folder form a contiguous range.
    auto it = prefix.empty() ? m_byLowerPath.begin()
                             : std::lower_bound(m_byLowerPath.begin(), m_byLowerPath.end(), prefix,
                                                [this](std::uint32_t idx, const std::string& key) {
                                                    return ciCmp(m_paths[idx], key) < 0;
                                                });
    for (; it != m_byLowerPath.end(); ++it) {
        const std::string& p = m_paths[*it];
        if (!prefix.empty()) {
            if (p.size() < prefix.size()) continue;
            if (ciCmp(std::string_view(p).substr(0, prefix.size()), prefix) != 0) break;
        }
        out.emplace_back(p, m_refs[*it]);
    }
    return out;
}

std::vector<std::pair<std::string, EntryRef>> Workspace::search(std::string_view query, std::size_t limit) const {
    std::vector<std::pair<std::string, EntryRef>> out;
    // Split on ';' or '|' into alternative patterns; each token is either a wildcard glob
    // (* / ?) or a plain case-insensitive substring. A glob without '\' matches the file name
    // only (so "*.skn" finds every .skn), a glob with '\' matches the full path.
    std::vector<std::string> tokens;
    {
        std::string cur;
        auto flush = [&]() {
            std::size_t a = 0, b = cur.size();
            while (a < b && (cur[a] == ' ' || cur[a] == '\t' || cur[a] == '\r' || cur[a] == '\n')) ++a;
            while (b > a && (cur[b - 1] == ' ' || cur[b - 1] == '\t' || cur[b - 1] == '\r' || cur[b - 1] == '\n')) --b;
            if (b > a) {
                std::string t = cur.substr(a, b - a);
                for (char& c : t) {
                    if (c == '/') c = '\\';
                }
                tokens.push_back(std::move(t));
            }
            cur.clear();
        };
        for (char c : query) {
            if (c == ';' || c == '|') flush();
            else cur.push_back(c);
        }
        flush();
    }
    if (tokens.empty()) return out;

    struct Token {
        std::string text;
        std::string lower;
        bool wildcard = false;
        bool hasSlash = false;
    };
    std::vector<Token> pats;
    pats.reserve(tokens.size());
    for (std::string& t : tokens) {
        Token tk;
        tk.wildcard = t.find('*') != std::string::npos || t.find('?') != std::string::npos;
        tk.hasSlash = t.find('\\') != std::string::npos;
        tk.lower = toLowerAscii(t);
        tk.text = std::move(t);
        pats.push_back(std::move(tk));
    }

    for (std::size_t i = 0; i < m_paths.size(); ++i) {
        const std::string& p = m_paths[i];
        bool match = false;
        for (const Token& tk : pats) {
            if (tk.wildcard) {
                const std::string_view target = tk.hasSlash ? std::string_view(p) : baseOfPath(p);
                if (globMatch(tk.text, target)) { match = true; break; }
            } else if (ciContains(p, tk.lower)) {
                match = true;
                break;
            }
        }
        if (!match) continue;
        out.emplace_back(p, m_refs[i]);
        if (out.size() >= limit) break;
    }
    return out;
}

dnt::FamilyProvider Workspace::familyProvider() const {
    return [this](const std::string& familyPrefixLower) {
        std::vector<dnt::DntSourceFile> result;
        std::string prefix = toLowerAscii(familyPrefixLower);
        if (!prefix.empty() && prefix.back() == '\\') prefix.pop_back();
        auto it = m_dntByBase.lower_bound(prefix);
        for (; it != m_dntByBase.end(); ++it) {
            if (it->first.compare(0, prefix.size(), prefix) != 0) break;
            if (it->first.size() < 4 || it->first.compare(it->first.size() - 4, 4, ".dnt") != 0) continue;
            // Read every matching table of this base name (usually one) in PAK order.
            for (const EntryRef& ref : it->second) {
                std::vector<std::uint8_t> bytes;
                if (!read(ref, bytes)) continue;
                if (bytes.empty()) continue;
                dnt::DntSourceFile f;
                f.baseName = it->first;
                f.bytes = std::move(bytes);
                result.push_back(std::move(f));
            }
        }
        return result;
    };
}

} // namespace app
