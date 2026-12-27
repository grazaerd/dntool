#ifndef PAK_CORE_HPP
#define PAK_CORE_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "pak_error.hpp"

namespace pak {

// Dragon Nest PAK format constants (little-endian).
inline constexpr std::size_t HEADER_SIZE = 1024;
inline constexpr std::size_t MAGIC_FIELD_SIZE = 256;
inline constexpr std::int32_t FORMAT_VERSION = 11;
inline constexpr std::size_t PATH_FIELD_SIZE = 256;
inline constexpr std::size_t INDEX_ENTRY_SIZE = 316; // 256 path + 5*u32 + 40 padding
inline constexpr std::size_t ENTRY_PADDING_SIZE = 40;
inline constexpr std::string_view PAK_MAGIC = "EyedentityGames Packing File 0.1";
inline constexpr std::size_t MAX_PAK_PATH_BYTES = 255; // 255 path bytes + NUL in the 256-byte field
inline constexpr std::uint64_t SPARSE_PAD_OFFSET = 0x20000000ull; // PakWriter.finish(pad = true)

// 1024-byte PAK file header.
struct Header {
    std::string magic;                     // NUL-terminated magic string ("EyedentityGames Packing File 0.1")
    std::int32_t version = FORMAT_VERSION; // must be 11
    std::uint32_t fileCount = 0;
    std::uint32_t indexOffset = 0; // fileIndexTableOffset, >= 1024
};

// One 316-byte PAK index record in parsed form.
struct Entry {
    // Full path WITHOUT the leading '\' (FileInfo convention, e.g. "mapdata\grid\x\trigger.ini").
    std::string fullPath;
    std::uint64_t diskSize = 0;         // rawSize: EXACT blob length on disk; the only length used for reads
    std::uint64_t decompressedSize = 0; // realSize: uncompressed payload size
    std::uint64_t compressedSize = 0;   // informational only; can be > diskSize in newer PAKs, never trust it
    std::uint64_t diskOffset = 0;       // absolute offset of the blob
    std::int32_t unknown = 0;

    // File name part of fullPath (text after the last '\'). Equivalent to FileInfo.getFileName().
    std::string_view fileName() const {
        const std::size_t pos = fullPath.rfind('\\');
        return pos == std::string::npos ? std::string_view(fullPath) : std::string_view(fullPath).substr(pos + 1);
    }

    // Zero-length tombstone (deleted file placeholder): diskSize == 0 || decompressedSize == 0.
    bool isTombstone() const { return diskSize == 0 || decompressedSize == 0; }
};

// --- Path helpers -------------------------------------------------------------------------------
// Ensures a leading '\' and converts '/' to '\' (the on-disk PAK index path convention).
std::string normalizePakPath(std::string_view path);
// Strips one leading '\' if present.
std::string stripLeadingBackslash(std::string_view path);
// Converts a filesystem path to UTF-8 for messages / PAK index paths.
std::string pathToUtf8(const std::filesystem::path& path);
// Converts UTF-8 text (e.g. a PAK entry path) to a filesystem path (UTF-8 -> UTF-16 on Windows).
std::filesystem::path utf8ToPath(std::string_view utf8);

// --- Small file helpers (used by PakFile::extract, PakWriter, PakRepacker) ------------------------
std::vector<std::uint8_t> readFileBytes(const std::filesystem::path& file);
void writeFileBytes(const std::filesystem::path& file, const std::uint8_t* data, std::size_t len,
                    bool createParents = true);

// Read-only PAK archive. The index is parsed once into compact Entry records; subfile bytes are
// read on demand with positional reads (no mmap, no caching of subfile data).
class PakFile {
public:
    PakFile();
    ~PakFile();
    PakFile(PakFile&& other) noexcept;
    PakFile& operator=(PakFile&& other) noexcept;
    PakFile(const PakFile&) = delete;
    PakFile& operator=(const PakFile&) = delete;

    // Opens `path`, validates the header and parses the full index. Throws PakError on failure.
    static PakFile open(const std::filesystem::path& path);
    void load(const std::filesystem::path& path);
    void close();
    bool isOpen() const { return mHandle != -1; }

    const std::filesystem::path& path() const { return mPath; }
    const Header& header() const { return mHeader; }
    std::size_t fileCount() const { return mEntries.size(); }
    const std::vector<Entry>& entries() const { return mEntries; }
    const Entry& entry(std::size_t index) const;

    // Lookups. A leading '\' in the query is ignored (both conventions accepted). When a PAK
    // contains duplicate paths, the LAST index record wins (HashMap/tree overwrite semantics;
    // real client PAKs append a zero-length tombstone to mark a file as deleted).
    const Entry* find(std::string_view fullPath) const;           // exact, case-sensitive
    const Entry* findIgnoreCase(std::string_view fullPath) const; // ASCII case-insensitive
    // Substring search over fullPath (or fileName only) across ALL index records. `ignoreCase`
    // folds ASCII A-Z. Returns entry indices.
    std::vector<std::size_t> findAll(std::string_view substring, bool ignoreCase = true,
                                     bool fileNameOnly = false) const;

    // Ascending indices of the effective entry for each distinct fullPath (last record wins).
    // Size == number of unique files, matching PakFile.getNumFiles() / entryMap.size()
    // (e.g. 44,177 for Resource04.pak out of 44,254 raw index records).
    std::vector<std::size_t> effectiveEntryIndices() const;
    std::size_t uniqueFileCount() const;

    // True when the 16 bytes at entry.diskOffset decrypt (master key) to an EwAF256 header.
    // Only the first 16 bytes are read. Like PakFile.isEncrypted this ignores diskSize, so
    // tombstones whose offset still points at an EwAF256 header report true (readSubfile still
    // returns empty bytes for them).
    bool isEncrypted(const Entry& entry) const;
    bool isEncrypted(std::size_t index) const { return isEncrypted(entry(index)); }
    // Batch version of isEncrypted for every index record: returns one flag per entry (1 == EwAF256).
    // Instead of one 16-byte read per entry it reads the file in coarse blocks (default 64 KiB)
    // sorted by offset that cover the entry offsets. Example: Resource10.pak's 21,834 headers are
    // covered by ~5.7k 64 KiB reads (~367 MiB) instead of 21.8k random 4 KiB page reads. Across the
    // 32 client PAKs the 313,646 headers live in 90,149 distinct 64 KiB blocks (~5.6 GiB), so for
    // whole-corpus scans prefer parallel calls per PAK (see tests).
    std::vector<std::uint8_t> encryptionFlags(std::size_t blockSize = 64u * 1024u) const;

    // Reads exactly entry.diskSize bytes at entry.diskOffset into `out` (resized to diskSize).
    void readRawData(const Entry& entry, std::vector<std::uint8_t>& out) const;
    std::vector<std::uint8_t> readRawData(const Entry& entry) const;
    std::vector<std::uint8_t> readRawData(std::size_t index) const { return readRawData(entry(index)); }

    // Reads a subfile: raw blob (exact diskSize bytes) -> EwAF256 decrypt if present -> zlib inflate
    // to exactly entry.decompressedSize bytes. Tombstones (diskSize == 0 || decompressedSize == 0)
    // yield an empty buffer without touching the file. `out` is reusable across calls to avoid
    // repeated allocations. Throws PakError on corrupt data.
    void readSubfile(const Entry& entry, std::vector<std::uint8_t>& out) const;
    std::vector<std::uint8_t> readSubfile(const Entry& entry) const;
    void readSubfile(std::size_t index, std::vector<std::uint8_t>& out) const { readSubfile(entry(index), out); }
    std::vector<std::uint8_t> readSubfile(std::size_t index) const { return readSubfile(entry(index)); }

    // Writes the decompressed bytes of an entry to destFile (creating parent directories).
    // Returns the number of bytes written (0 for tombstones).
    std::uint64_t extract(const Entry& entry, const std::filesystem::path& destFile) const;
    std::uint64_t extract(std::size_t index, const std::filesystem::path& destFile) const {
        return extract(entry(index), destFile);
    }

private:
    void readAt(std::uint64_t offset, void* dst, std::size_t len) const;
    void closeHandle();

    std::filesystem::path mPath;
    Header mHeader;
    std::vector<Entry> mEntries;
    std::uint64_t mFileSize = 0;
    std::intptr_t mHandle = -1; // Win32 HANDLE or POSIX fd; -1 == closed
};

// Opens several PAKs in parallel (threadCount == 0 -> hardware_concurrency), returning them in
// input order. The first exception (in input order) is rethrown after all workers finish.
std::vector<PakFile> loadPaks(const std::vector<std::filesystem::path>& paths, unsigned threadCount = 0);

} // namespace pak

#endif // PAK_CORE_HPP
