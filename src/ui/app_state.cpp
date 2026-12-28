#include "app_state.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>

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

std::string normalizePath(std::string_view p) {
    std::string out(p);
    for (char& c : out) {
        if (c == '/') c = '\\';
    }
    while (!out.empty() && out.front() == '\\') out.erase(out.begin());
    return out;
}

bool isExtDntPath(std::string_view p, std::string& baseLower) {
    std::string low = toLowerAscii(p);
    if (low.size() < 4 || low.compare(low.size() - 4, 4, ".dnt") != 0) return false;
    std::string norm = low;
    for (char& c : norm) {
        if (c == '/') c = '\\';
    }
    const bool inExt = norm.find("\\ext\\") != std::string::npos || norm.rfind("ext\\", 0) == 0;
    if (!inExt) return false;
    const std::size_t slash = norm.rfind('\\');
    baseLower = slash == std::string::npos ? norm : norm.substr(slash + 1);
    return true;
}

} // namespace

void Workspace::clear() {
    m_paks.clear();
    m_pakNames.clear();
    m_pakPaths.clear();
    m_entries.clear();
    m_paths.clear();
    m_byBase.clear();
    m_byLowerPath.clear();
    m_root.reset();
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

    std::vector<LoadedPak> loaded;
    loaded.reserve(paths.size());
    int ok = 0;
    std::string firstError;
    for (const auto& p : paths) {
        try {
            pak::PakFile f = pak::PakFile::open(p);
            LoadedPak lp;
            lp.utf8Path = pak::pathToUtf8(p);
            lp.name = pak::pathToUtf8(p.filename());
            lp.file = std::move(f);
            loaded.push_back(std::move(lp));
            ++ok;
        } catch (const std::exception& ex) {
            if (firstError.empty()) firstError = ex.what();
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
    const auto t0 = std::chrono::steady_clock::now();
    m_entries.clear();
    m_pakNames.clear();
    m_pakPaths.clear();
    m_paths.clear();
    m_byBase.clear();
    m_byLowerPath.clear();
    m_root.reset();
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

    // Effective entries (last-wins within a PAK), later PAKs overwrite earlier ones.
    for (int pi = 0; pi < static_cast<int>(m_paks.size()); ++pi) {
        const pak::PakFile& f = m_paks[static_cast<std::size_t>(pi)].file;
        std::vector<std::size_t> eff = f.effectiveEntryIndices();
        for (std::size_t idx : eff) {
            const pak::Entry& e = f.entry(idx);
            if (e.isTombstone()) continue;
            std::string path = normalizePath(e.fullPath);
            if (path.empty()) continue;
            m_entries[path] = EntryRef{pi, static_cast<std::uint32_t>(idx)};
        }
    }

    m_paths.reserve(m_entries.size());
    for (const auto& kv : m_entries) m_paths.push_back(kv.first);
    std::sort(m_paths.begin(), m_paths.end());

    // Basename + lowercase-path lookup indexes (uint32 indices into m_paths, 2 x 4 bytes/file).
    {
        const std::size_t n = m_paths.size();
        m_byBase.resize(n);
        m_byLowerPath.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            m_byBase[i] = static_cast<std::uint32_t>(i);
            m_byLowerPath[i] = static_cast<std::uint32_t>(i);
        }
        std::sort(m_byBase.begin(), m_byBase.end(), [this](std::uint32_t ia, std::uint32_t ib) {
            const std::string& a = m_paths[ia];
            const std::string& b = m_paths[ib];
            int c = ciCmp(baseOfPath(a), baseOfPath(b));
            if (c != 0) return c < 0;
            c = ciCmp(a, b);
            if (c != 0) return c < 0;
            return ia < ib;
        });
        std::sort(m_byLowerPath.begin(), m_byLowerPath.end(), [this](std::uint32_t ia, std::uint32_t ib) {
            const int c = ciCmp(m_paths[ia], m_paths[ib]);
            if (c != 0) return c < 0;
            return ia < ib;
        });
    }

    for (const std::string& path : m_paths) {
        std::string base;
        if (isExtDntPath(path, base)) {
            auto it = m_entries.find(path);
            if (it != m_entries.end()) m_dntByBase[base].push_back(it->second);
        }
    }

    m_root = std::make_unique<DirNode>();
    m_root->name = "";
    std::size_t pos = 0;
    buildTree(*m_root, m_paths, pos, "");
    std::sort(m_root->dirs.begin(), m_root->dirs.end(),
              [](const std::unique_ptr<DirNode>& a, const std::unique_ptr<DirNode>& b) { return a->name < b->name; });
    std::sort(m_root->files.begin(), m_root->files.end(),
              [](const FileNode& a, const FileNode& b) { return a.name < b.name; });

    const auto dt = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    (void)dt;
}

void Workspace::buildTree(DirNode& dir, const std::vector<std::string>& paths, std::size_t& pos, const std::string& prefix) {
    while (pos < paths.size()) {
        const std::string& path = paths[pos];
        if (path.size() <= prefix.size() || path.compare(0, prefix.size(), prefix) != 0) break;
        const std::size_t sep = path.find('\\', prefix.size());
        if (sep == std::string::npos) {
            // file directly in this directory
            auto it = m_entries.find(path);
            if (it != m_entries.end()) {
                const pak::Entry* e = entry(it->second);
                FileNode fn;
                fn.name = path.substr(prefix.size());
                fn.ref = it->second;
                fn.size = e ? e->decompressedSize : 0;
                fn.encrypted = false; // computed lazily if needed; avoids 16-byte read per entry
                dir.files.push_back(std::move(fn));
            }
            ++pos;
            continue;
        }
        const std::string dirName = path.substr(prefix.size(), sep - prefix.size());
        const std::string childPrefix = prefix + dirName + "\\";
        auto child = std::make_unique<DirNode>();
        child->name = dirName;
        std::size_t before = pos;
        buildTree(*child, paths, pos, childPrefix);
        if (pos == before) {
            // safety: avoid infinite loop on unexpected path shapes
            ++pos;
            continue;
        }
        std::sort(child->dirs.begin(), child->dirs.end(),
                  [](const std::unique_ptr<DirNode>& a, const std::unique_ptr<DirNode>& b) { return a->name < b->name; });
        std::sort(child->files.begin(), child->files.end(),
                  [](const FileNode& a, const FileNode& b) { return a.name < b.name; });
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
    std::string key = normalizePath(fullPathNoLeadingSlash);
    auto it = m_entries.find(key);
    if (it == m_entries.end()) return EntryRef{};
    return it->second;
}

EntryRef Workspace::findIgnoreCase(std::string_view fullPathNoLeadingSlash) const {
    const std::string needle = normalizePath(fullPathNoLeadingSlash);
    auto it = std::lower_bound(m_byLowerPath.begin(), m_byLowerPath.end(), needle, [this](std::uint32_t idx, const std::string& key) {
        return ciCmp(m_paths[idx], key) < 0;
    });
    for (; it != m_byLowerPath.end(); ++it) {
        const std::string& p = m_paths[*it];
        if (ciCmp(p, needle) != 0) break;
        auto e = m_entries.find(p);
        if (e != m_entries.end()) return e->second;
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
    // O(log n) lookup: only paths whose lowercase file name equals fnLower are considered.
    auto bit = std::lower_bound(m_byBase.begin(), m_byBase.end(), fnLower, [this](std::uint32_t idx, const std::string& key) {
        return ciCmp(baseOfPath(m_paths[idx]), key) < 0;
    });
    for (; bit != m_byBase.end(); ++bit) {
        const std::string& p = m_paths[*bit];
        if (ciCmp(baseOfPath(p), fnLower) != 0) break;
        const std::size_t slash = p.rfind('\\');
        auto it = m_entries.find(p);
        if (it == m_entries.end()) continue;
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
        c.ref = it->second;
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
            auto e = m_entries.find(p);
            if (e != m_entries.end()) {
                out = e->second;
                if (foundPath) *foundPath = p;
                return true;
            }
        }
    }
    // 2) file name match (prefer resource\\uistring\\uistring.xml, then shortest path) via the
    //    basename index.
    std::string bestPath;
    const std::string baseNeedle(baseOfPath(needle));
    auto it = std::lower_bound(m_byBase.begin(), m_byBase.end(), std::string_view(baseNeedle),
                               [this](std::uint32_t idx, std::string_view key) { return ciCmp(baseOfPath(m_paths[idx]), key) < 0; });
    for (; it != m_byBase.end(); ++it) {
        const std::string& p = m_paths[*it];
        if (ciCmp(baseOfPath(p), baseNeedle) != 0) break;
        if (bestPath.empty() || p.size() < bestPath.size()) bestPath = p;
        if (p.find("\\uistring\\") != std::string::npos) {
            bestPath = p;
            break;
        }
    }
    if (!bestPath.empty()) {
        auto e = m_entries.find(bestPath);
        if (e != m_entries.end()) {
            out = e->second;
            if (foundPath) *foundPath = bestPath;
            return true;
        }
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
        auto eit = m_entries.find(p);
        if (eit == m_entries.end()) continue;
        out.emplace_back(p, eit->second);
    }
    return out;
}

std::vector<std::pair<std::string, EntryRef>> Workspace::search(std::string_view query, std::size_t limit) const {
    std::vector<std::pair<std::string, EntryRef>> out;
    std::string q = toLowerAscii(query);
    if (q.empty()) return out;
    for (const std::string& p : m_paths) {
        if (p.size() < q.size()) continue;
        bool match = false;
        // ASCII case-insensitive substring search (no extra lower-case copy retained in memory)
        for (std::size_t i = 0; i + q.size() <= p.size(); ++i) {
            bool ok = true;
            for (std::size_t j = 0; j < q.size(); ++j) {
                unsigned char a = static_cast<unsigned char>(p[i + j]);
                if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
                if (a != static_cast<unsigned char>(q[j])) { ok = false; break; }
            }
            if (ok) { match = true; break; }
        }
        if (!match) continue;
        auto it = m_entries.find(p);
        if (it == m_entries.end()) continue;
        out.emplace_back(p, it->second);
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
