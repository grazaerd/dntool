#include "app_state.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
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

std::size_t hashKey(std::string_view key) {
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned char c : key) {
        h ^= c;
        h *= 1099511628211ull;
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

void Workspace::rebuildIndex() {
    m_pakNames.clear();
    m_pakPaths.clear();
    m_paths.clear();
    m_refs.clear();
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

    // Collect the effective entries of every PAK (last-wins within a PAK, tombstones hidden) and
    // deduplicate globally with last-PAK-wins. Instead of a string-keyed hash map plus a second
    // copy of every path in m_paths, the raw records are sorted once; (pak, entry) order is the
    // insertion order, so the greatest pair wins exactly like the previous map overwrite.
    struct RawEntry {
        std::string path;
        EntryRef ref;
    };
    std::vector<RawEntry> raw;
    raw.reserve(m_totalBytes);
    for (int pi = 0; pi < static_cast<int>(m_paks.size()); ++pi) {
        const pak::PakFile& f = m_paks[static_cast<std::size_t>(pi)].file;
        std::vector<std::size_t> eff = f.effectiveEntryIndices();
        for (std::size_t idx : eff) {
            const pak::Entry& e = f.entry(idx);
            if (e.isTombstone()) continue;
            std::string path = normalizePath(e.fullPath);
            if (path.empty()) continue;
            raw.push_back({std::move(path), EntryRef{pi, static_cast<std::uint32_t>(idx)}});
        }
    }
    std::sort(raw.begin(), raw.end(), [](const RawEntry& a, const RawEntry& b) { return a.path < b.path; });
    m_paths.reserve(raw.size());
    m_refs.reserve(raw.size());
    for (std::size_t i = 0; i < raw.size();) {
        std::size_t j = i + 1;
        std::size_t best = i;
        while (j < raw.size() && raw[j].path == raw[i].path) {
            const EntryRef& r = raw[j].ref;
            const EntryRef& b = raw[best].ref;
            if (r.pak > b.pak || (r.pak == b.pak && r.entry > b.entry)) best = j;
            ++j;
        }
        m_paths.push_back(std::move(raw[best].path));
        m_refs.push_back(raw[best].ref);
        i = j;
    }
    std::vector<RawEntry>().swap(raw);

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
            std::uint32_t base = 0;
            for (std::size_t j = 0; j < p.size(); ++j) {
                unsigned char c = static_cast<unsigned char>(p[j]);
                if (c >= 'A' && c <= 'Z') c = static_cast<unsigned char>(c - 'A' + 'a');
                lower[off + j] = static_cast<char>(c);
                if (c == '\\') base = static_cast<std::uint32_t>(j + 1);
            }
            baseStart[i] = base;
            const std::uint32_t len = static_cast<std::uint32_t>(p.size());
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
        std::sort(m_byLowerPath.begin(), m_byLowerPath.end(), [&](std::uint32_t a, std::uint32_t b) {
            const std::string_view la(lower.get() + lowerOff[a], m_paths[a].size());
            const std::string_view lb(lower.get() + lowerOff[b], m_paths[b].size());
            const int c = la.compare(lb);
            return c < 0 || (c == 0 && a < b);
        });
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

    std::string baseBuf;
    for (std::size_t i = 0; i < m_paths.size(); ++i) {
        if (isExtDntPath(m_paths[i], baseBuf)) m_dntByBase[baseBuf].push_back(m_refs[i]);
    }

    m_root = std::make_unique<DirNode>();
    m_root->name = "";
    std::size_t pos = 0;
    buildTree(*m_root, pos, "");
    std::sort(m_root->dirs.begin(), m_root->dirs.end(),
              [](const std::unique_ptr<DirNode>& a, const std::unique_ptr<DirNode>& b) { return a->name < b->name; });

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
}

void Workspace::buildTree(DirNode& dir, std::size_t& pos, const std::string& prefix) {
    const auto& paths = m_paths;
    while (pos < paths.size()) {
        const std::string& path = paths[pos];
        if (path.size() <= prefix.size() || path.compare(0, prefix.size(), prefix) != 0) break;
        const std::size_t sep = path.find('\\', prefix.size());
        if (sep == std::string::npos) {
            // File directly in this directory. Files arrive in sorted path order, and all files
            // of one directory share `prefix`, so `dir.files` is already sorted by name.
            FileNode fn;
            fn.name.assign(path, prefix.size(), std::string::npos);
            fn.ref = m_refs[pos];
            const pak::Entry* e = entry(fn.ref);
            fn.size = e ? e->decompressedSize : 0;
            fn.encrypted = false; // computed lazily if needed; avoids 16-byte read per entry
            dir.files.push_back(std::move(fn));
            ++pos;
            continue;
        }
        const std::string dirName = path.substr(prefix.size(), sep - prefix.size());
        const std::string childPrefix = prefix + dirName + "\\";
        auto child = std::make_unique<DirNode>();
        child->name = dirName;
        const std::size_t before = pos;
        buildTree(*child, pos, childPrefix);
        if (pos == before) {
            // safety: avoid infinite loop on unexpected path shapes
            ++pos;
            continue;
        }
        std::sort(child->dirs.begin(), child->dirs.end(),
                  [](const std::unique_ptr<DirNode>& a, const std::unique_ptr<DirNode>& b) { return a->name < b->name; });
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
