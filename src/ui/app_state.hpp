// app_state.hpp - loaded PAK workspace (index, directory tree, file lookup, DNT family provider).
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "dnt/dnt_relations.hpp"
#include "pak/pak_core.hpp"

namespace app {

struct EntryRef {
    int pak = -1;
    std::uint32_t entry = 0;
};

struct FileNode {
    std::string name;
    EntryRef ref;
    std::uint64_t size = 0;
    bool encrypted = false;
};

struct DirNode {
    std::string name;
    std::vector<std::unique_ptr<DirNode>> dirs;
    std::vector<FileNode> files;
};

// Owns the loaded PAK files and a merged, effective view of their entries (last PAK wins on
// duplicate paths; tombstones are hidden, matching the PakHandler/effective index rules).
class Workspace {
public:
    Workspace() = default;
    Workspace(const Workspace&) = delete;
    Workspace& operator=(const Workspace&) = delete;

    void clear();

    // Opens the given PAK files (replacing the current workspace). Returns the number loaded.
    int openPaks(const std::vector<std::string>& utf8Paths, std::string* error = nullptr);
    // Opens every *.pak inside a directory (sorted). Returns the number loaded.
    int openPakFolder(const std::string& utf8Dir, std::string* error = nullptr);

    bool empty() const { return m_paks.empty(); }
    std::size_t pakCount() const { return m_paks.size(); }
    std::size_t fileCount() const { return m_paths.size(); }
    const std::vector<std::string>& pakNames() const { return m_pakNames; }
    const std::vector<std::string>& pakPaths() const { return m_pakPaths; }
    const DirNode* root() const { return m_root.get(); }
    // Counts per extension over the effective files: key is lower-case ".ext"; extension-less
    // files are keyed by their file name. Sorted by count descending, then key.
    const std::vector<std::pair<std::string, std::size_t>>& extensionCounts() const { return m_extCounts; }

    const pak::Entry* entry(const EntryRef& ref) const;
    const std::string* pakName(const EntryRef& ref) const;
    const pak::PakFile* pakFile(int index) const;

    bool read(const EntryRef& ref, std::vector<std::uint8_t>& out, std::string* error = nullptr) const;

    EntryRef find(std::string_view fullPathNoLeadingSlash) const;
    // Case-insensitive exact full-path lookup (e.g. sibling .skn/.ani next to an .msh).
    EntryRef findIgnoreCase(std::string_view fullPathNoLeadingSlash) const;
    // Scattered-asset lookup by bare file name with the same ranking as ViewerUtils.findAssetBytes:
    // same dir -> parent dir -> extension-specific known roots -> any (prefix tie-break). Returns
    // an invalid EntryRef when not found.
    EntryRef findAsset(std::string_view fileName, std::string_view preferDir) const;
    // Effective entries directly inside `dir` (with or without trailing '\') whose lower-case
    // file name ends with `extLower` (e.g. ".msh"), sorted by path.
    std::vector<std::string> listDirectory(std::string_view dir, std::string_view extLower) const;
    // Finds an effective entry by lower-case full path first, else by lower-case file name.
    bool findFile(std::string_view pathOrNameIgnoreCase, EntryRef& out, std::string* foundPath = nullptr) const;

    // Case-insensitive substring search over full paths. Returns up to `limit` (path, ref) pairs.
    std::vector<std::pair<std::string, EntryRef>> search(std::string_view query, std::size_t limit = 5000) const;
    // All effective entries under `folderPrefix` (recursive; prefix is normalised to a folder
    // with a trailing '\'; empty prefix = every file). Used by Files panel folder extraction.
    std::vector<std::pair<std::string, EntryRef>> listPrefix(std::string_view folderPrefix) const;

    // DNT family provider backed by this workspace: all effective resource\ext\<prefix>*.dnt
    // files, sorted by lower-case basename. Caller must keep this Workspace alive.
    dnt::FamilyProvider familyProvider() const;

    std::size_t totalBytes() const { return m_totalBytes; }

private:
    struct LoadedPak {
        std::string utf8Path;
        std::string name;
        pak::PakFile file;
    };
    void rebuildIndex();
    void buildTree(DirNode& dir, std::size_t& pos, std::string_view prefix);

    std::vector<LoadedPak> m_paks;
    std::vector<std::string> m_pakNames;
    std::vector<std::string> m_pakPaths;
    std::vector<std::string> m_paths;   // sorted unique paths (binary-search lookup)
    std::vector<EntryRef> m_refs;       // parallel to m_paths: effective entry for each path
    std::vector<std::uint32_t> m_fileSizes; // parallel to m_paths: decompressedSize (avoids per-file PAK lookup in buildTree)
    std::unique_ptr<DirNode> m_root;
    std::vector<std::pair<std::string, std::size_t>> m_extCounts;
    std::map<std::string, std::vector<EntryRef>> m_dntByBase; // lower basename -> refs (resource\ext\*.dnt)
    // Lookup indexes into m_paths (built once in rebuildIndex):
    //   m_byLowerPath sorted by ASCII-lowercase full path (findIgnoreCase/findFile/listDirectory)
    //   m_baseHead/m_baseNext: open-addressed hash table of lowercase basenames -> chain of path
    //     indexes in m_byLowerPath order (findAsset/findFile basename lookup); replaces the old
    //     sorted m_byBase vector whose comparator dominated initial PAK load (~350 ms).
    // They replace the O(files) linear scans in findAsset/findIgnoreCase/findFile/listDirectory
    // (with 313k merged files a linear findAsset scan cost ~13 ms per uncached asset, causing the
    // first-play ACT stutter: 1.2 s of provider time over 150 frames of Skill_TerminusEdge).
    std::vector<std::uint32_t> m_byLowerPath;
    std::vector<std::uint32_t> m_baseHead; // bucket slots: 0 empty, else head path index + 1
    std::vector<std::uint32_t> m_baseNext; // parallel to m_paths: next path index + 1 in bucket chain
    mutable std::mutex m_assetCacheMutex; // findAsset may be called from audio/prefetch threads
    mutable std::unordered_map<std::string, EntryRef> m_assetCache; // (dir + NUL + lower name) -> resolved ref
    std::size_t m_totalBytes = 0;
};

} // namespace app
