#include "pak_core.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <exception>
#include <limits>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_set>
#include <utility>

#include "ewaf256.hpp"
#include "zlib_codec.hpp"

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  define PAK_FSEEK _fseeki64
#  define PAK_FTELL _ftelli64
#else
#  include <cerrno>
#  include <fcntl.h>
#  include <sys/stat.h>
#  include <unistd.h>
#  define PAK_FSEEK fseeko
#  define PAK_FTELL ftello
#endif

namespace pak {
namespace {

inline std::uint32_t readU32LE(const std::uint8_t* p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

inline char asciiLower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (asciiLower(a[i]) != asciiLower(b[i])) {
            return false;
        }
    }
    return true;
}

bool containsIgnoreCase(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > haystack.size()) {
        return false;
    }
    const std::size_t last = haystack.size() - needle.size();
    for (std::size_t i = 0; i <= last; ++i) {
        bool match = true;
        for (std::size_t j = 0; j < needle.size(); ++j) {
            if (asciiLower(haystack[i + j]) != asciiLower(needle[j])) {
                match = false;
                break;
            }
        }
        if (match) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Platform file primitives
// ---------------------------------------------------------------------------------------------
#ifdef _WIN32

constexpr std::intptr_t kInvalidHandle = -1;

std::intptr_t openReadHandle(const std::filesystem::path& p) {
    HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_RANDOM_ACCESS, nullptr);
    return h == INVALID_HANDLE_VALUE ? kInvalidHandle : reinterpret_cast<std::intptr_t>(h);
}

void closeReadHandle(std::intptr_t h) {
    CloseHandle(reinterpret_cast<HANDLE>(h));
}

std::uint64_t handleSize(std::intptr_t h, const std::filesystem::path& p) {
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(reinterpret_cast<HANDLE>(h), &size)) {
        throw PakError("Unable to query size of '" + pathToUtf8(p) + "' (win32 error " + std::to_string(GetLastError()) + ")");
    }
    return static_cast<std::uint64_t>(size.QuadPart);
}

void preadExact(std::intptr_t h, std::uint64_t offset, void* dst, std::size_t len, const std::filesystem::path& p) {
    auto* out = static_cast<std::uint8_t*>(dst);
    while (len > 0) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len, 1u << 30));
        OVERLAPPED ov{};
        ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFull);
        ov.OffsetHigh = static_cast<DWORD>((offset >> 32) & 0xFFFFFFFFull);
        DWORD got = 0;
        if (!ReadFile(reinterpret_cast<HANDLE>(h), out, chunk, &got, &ov)) {
            throw PakError("Read failed at offset " + std::to_string(offset) + " in '" + pathToUtf8(p) + "' (win32 error " +
                           std::to_string(GetLastError()) + ")");
        }
        if (got == 0) {
            throw PakError("Unexpected EOF reading " + std::to_string(len) + " bytes at offset " + std::to_string(offset) +
                           " in '" + pathToUtf8(p) + "'");
        }
        out += got;
        offset += got;
        len -= got;
    }
}

std::FILE* openReadFile(const std::filesystem::path& p) {
    return _wfopen(p.c_str(), L"rb");
}

std::FILE* openWriteFile(const std::filesystem::path& p) {
    return _wfopen(p.c_str(), L"wb");
}

#else // POSIX

constexpr std::intptr_t kInvalidHandle = -1;

std::intptr_t openReadHandle(const std::filesystem::path& p) {
    int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC);
    return fd < 0 ? kInvalidHandle : static_cast<std::intptr_t>(fd);
}

void closeReadHandle(std::intptr_t h) {
    ::close(static_cast<int>(h));
}

std::uint64_t handleSize(std::intptr_t h, const std::filesystem::path& p) {
    struct stat st{};
    if (::fstat(static_cast<int>(h), &st) != 0) {
        throw PakError("Unable to query size of '" + pathToUtf8(p) + "' (" + std::strerror(errno) + ")");
    }
    return static_cast<std::uint64_t>(st.st_size);
}

void preadExact(std::intptr_t h, std::uint64_t offset, void* dst, std::size_t len, const std::filesystem::path& p) {
    auto* out = static_cast<std::uint8_t*>(dst);
    while (len > 0) {
        const ssize_t got = ::pread(static_cast<int>(h), out, len, static_cast<off_t>(offset));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            throw PakError("Read failed at offset " + std::to_string(offset) + " in '" + pathToUtf8(p) + "' (" +
                           std::strerror(errno) + ")");
        }
        if (got == 0) {
            throw PakError("Unexpected EOF reading " + std::to_string(len) + " bytes at offset " + std::to_string(offset) +
                           " in '" + pathToUtf8(p) + "'");
        }
        out += got;
        offset += static_cast<std::uint64_t>(got);
        len -= static_cast<std::size_t>(got);
    }
}

std::FILE* openReadFile(const std::filesystem::path& p) {
    return std::fopen(p.c_str(), "rb");
}

std::FILE* openWriteFile(const std::filesystem::path& p) {
    return std::fopen(p.c_str(), "wb");
}

#endif

} // namespace

// ---------------------------------------------------------------------------------------------
// Path helpers
// ---------------------------------------------------------------------------------------------
std::string normalizePakPath(std::string_view path) {
    std::size_t start = 0;
    if (!path.empty() && (path.front() == '\\' || path.front() == '/')) {
        start = 1;
    }
    std::string out;
    out.reserve(path.size() - start + 1);
    out.push_back('\\');
    for (std::size_t i = start; i < path.size(); ++i) {
        out.push_back(path[i] == '/' ? '\\' : path[i]);
    }
    return out;
}

std::string stripLeadingBackslash(std::string_view path) {
    if (!path.empty() && path.front() == '\\') {
        path.remove_prefix(1);
    }
    return std::string(path);
}

std::string pathToUtf8(const std::filesystem::path& path) {
#ifdef _WIN32
    const auto& w = path.native();
    if (w.empty()) {
        return {};
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
#else
    return path.string();
#endif
}

std::filesystem::path utf8ToPath(std::string_view utf8) {
#ifdef _WIN32
    if (utf8.empty()) {
        return std::filesystem::path();
    }
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    UINT flags = MB_ERR_INVALID_CHARS;
    if (n <= 0) { // invalid UTF-8: fall back to a lossy conversion instead of failing
        flags = 0;
        n = MultiByteToWideChar(CP_UTF8, flags, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (n <= 0) {
            return std::filesystem::path();
        }
    }
    std::wstring w(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, flags, utf8.data(), static_cast<int>(utf8.size()), w.data(), n);
    return std::filesystem::path(std::move(w));
#else
    return std::filesystem::path(std::string(utf8));
#endif
}

// ---------------------------------------------------------------------------------------------
// Small file helpers
// ---------------------------------------------------------------------------------------------
std::vector<std::uint8_t> readFileBytes(const std::filesystem::path& file) {
    std::FILE* fp = openReadFile(file);
    if (fp == nullptr) {
        throw PakError("Unable to open file: " + pathToUtf8(file));
    }
    struct Closer {
        std::FILE* f;
        ~Closer() { std::fclose(f); }
    } closer{fp};

    if (PAK_FSEEK(fp, 0, SEEK_END) != 0) {
        throw PakError("Unable to seek in file: " + pathToUtf8(file));
    }
    const auto endPos = static_cast<std::int64_t>(PAK_FTELL(fp));
    if (endPos < 0) {
        throw PakError("Unable to determine size of file: " + pathToUtf8(file));
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(endPos));
    if (!data.empty()) {
        if (PAK_FSEEK(fp, 0, SEEK_SET) != 0) {
            throw PakError("Unable to seek in file: " + pathToUtf8(file));
        }
        if (std::fread(data.data(), 1, data.size(), fp) != data.size()) {
            throw PakError("Failed to read file: " + pathToUtf8(file));
        }
    }
    return data;
}

void writeFileBytes(const std::filesystem::path& file, const std::uint8_t* data, std::size_t len, bool createParents) {
    if (createParents) {
        const auto parent = file.parent_path();
        if (!parent.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(parent, ec);
            if (ec && !std::filesystem::is_directory(parent)) {
                throw PakError("Unable to create directory '" + pathToUtf8(parent) + "': " + ec.message());
            }
        }
    }
    std::FILE* fp = openWriteFile(file);
    if (fp == nullptr) {
        throw PakError("Unable to create file: " + pathToUtf8(file));
    }
    bool ok = true;
    if (len != 0 && std::fwrite(data, 1, len, fp) != len) {
        ok = false;
    }
    if (std::fclose(fp) != 0) {
        ok = false;
    }
    if (!ok) {
        throw PakError("Failed to write file: " + pathToUtf8(file));
    }
}

// ---------------------------------------------------------------------------------------------
// PakFile
// ---------------------------------------------------------------------------------------------
PakFile::PakFile() = default;

PakFile::~PakFile() {
    closeHandle();
}

PakFile::PakFile(PakFile&& other) noexcept
    : mPath(std::move(other.mPath)),
      mHeader(std::move(other.mHeader)),
      mEntries(std::move(other.mEntries)),
      mFileSize(other.mFileSize),
      mHandle(other.mHandle) {
    other.mHandle = -1;
    other.mFileSize = 0;
}

PakFile& PakFile::operator=(PakFile&& other) noexcept {
    if (this != &other) {
        closeHandle();
        mPath = std::move(other.mPath);
        mHeader = std::move(other.mHeader);
        mEntries = std::move(other.mEntries);
        mFileSize = other.mFileSize;
        mHandle = other.mHandle;
        other.mHandle = -1;
        other.mFileSize = 0;
    }
    return *this;
}

PakFile PakFile::open(const std::filesystem::path& path) {
    PakFile pak;
    pak.load(path);
    return pak;
}

void PakFile::closeHandle() {
    if (mHandle != kInvalidHandle) {
        closeReadHandle(mHandle);
        mHandle = kInvalidHandle;
    }
}

void PakFile::close() {
    closeHandle();
}

void PakFile::load(const std::filesystem::path& path) {
    close();
    mPath = path;
    mHeader = Header{};
    mEntries.clear();
    mFileSize = 0;

    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) {
        throw PakError("PAK file does not exist: " + pathToUtf8(path));
    }
    if (std::filesystem::is_directory(path, ec)) {
        throw PakError("PAK path is a directory: " + pathToUtf8(path));
    }

    const std::intptr_t h = openReadHandle(path);
    if (h == kInvalidHandle) {
        throw PakError("Unable to open PAK file: " + pathToUtf8(path));
    }
    try {
        mFileSize = handleSize(h, path);
        if (mFileSize < HEADER_SIZE) {
            throw PakError("PAK file is too small (" + std::to_string(mFileSize) + " bytes): " + pathToUtf8(path));
        }

        std::uint8_t rawHeader[HEADER_SIZE];
        preadExact(h, 0, rawHeader, HEADER_SIZE, path);

        std::size_t magicLen = 0;
        while (magicLen < MAGIC_FIELD_SIZE && rawHeader[magicLen] != 0) {
            ++magicLen;
        }
        mHeader.magic.assign(reinterpret_cast<const char*>(rawHeader), magicLen);
        mHeader.version = static_cast<std::int32_t>(readU32LE(rawHeader + 256));
        mHeader.fileCount = readU32LE(rawHeader + 260);
        mHeader.indexOffset = readU32LE(rawHeader + 264);

        if (std::string_view(mHeader.magic) != PAK_MAGIC) {
            throw PakError("Not a Dragon Nest PAK file (bad magic): " + pathToUtf8(path));
        }
        if (mHeader.version != FORMAT_VERSION) {
            throw PakError("Unsupported PAK version " + std::to_string(mHeader.version) + " (expected " +
                           std::to_string(FORMAT_VERSION) + "): " + pathToUtf8(path));
        }
        if (mHeader.indexOffset < HEADER_SIZE) {
            throw PakError("Invalid PAK file table offset " + std::to_string(mHeader.indexOffset) + ": " +
                           pathToUtf8(path));
        }
        const std::uint64_t indexBytes = static_cast<std::uint64_t>(mHeader.fileCount) * INDEX_ENTRY_SIZE;
        if (mHeader.indexOffset > mFileSize || indexBytes > mFileSize - mHeader.indexOffset) {
            throw PakError("PAK index out of bounds (fileCount=" + std::to_string(mHeader.fileCount) +
                           ", indexOffset=" + std::to_string(mHeader.indexOffset) + ", fileSize=" +
                           std::to_string(mFileSize) + "): " + pathToUtf8(path));
        }

        // Read the whole index in one positional read, parse, then release the temporary buffer.
        std::vector<std::uint8_t> index(static_cast<std::size_t>(indexBytes));
        if (!index.empty()) {
            preadExact(h, mHeader.indexOffset, index.data(), index.size(), path);
        }

        mEntries.reserve(mHeader.fileCount);
        const std::uint8_t* rec = index.data();
        for (std::uint32_t i = 0; i < mHeader.fileCount; ++i, rec += INDEX_ENTRY_SIZE) {
            std::size_t len = 0;
            while (len < PATH_FIELD_SIZE && rec[len] != 0) {
                ++len;
            }
            Entry e;
            if (len > 0) {
                // FileInfo.load strips the first character (the leading '\' in PAK paths).
                e.fullPath.assign(reinterpret_cast<const char*>(rec + 1), len - 1);
            }
            e.diskSize = readU32LE(rec + 256);
            e.decompressedSize = readU32LE(rec + 260);
            e.compressedSize = readU32LE(rec + 264);
            e.diskOffset = readU32LE(rec + 268);
            e.unknown = static_cast<std::int32_t>(readU32LE(rec + 272));
            mEntries.push_back(std::move(e));
        }

        mHandle = h;
    } catch (...) {
        closeReadHandle(h);
        mHandle = kInvalidHandle;
        mEntries.clear();
        throw;
    }
}

const Entry& PakFile::entry(std::size_t index) const {
    if (index >= mEntries.size()) {
        throw PakError("PAK entry index " + std::to_string(index) + " out of range (count=" +
                       std::to_string(mEntries.size()) + ")");
    }
    return mEntries[index];
}

const Entry* PakFile::find(std::string_view fullPath) const {
    if (!fullPath.empty() && fullPath.front() == '\\') {
        fullPath.remove_prefix(1);
    }
    // Last record wins (a trailing duplicate / tombstone overrides an earlier record).
    for (std::size_t i = mEntries.size(); i-- > 0;) {
        if (std::string_view(mEntries[i].fullPath) == fullPath) {
            return &mEntries[i];
        }
    }
    return nullptr;
}

const Entry* PakFile::findIgnoreCase(std::string_view fullPath) const {
    if (!fullPath.empty() && fullPath.front() == '\\') {
        fullPath.remove_prefix(1);
    }
    for (std::size_t i = mEntries.size(); i-- > 0;) {
        if (equalsIgnoreCase(mEntries[i].fullPath, fullPath)) {
            return &mEntries[i];
        }
    }
    return nullptr;
}

namespace {

std::size_t hashPathBytes(std::string_view s) {
    // Word-at-a-time multiply-shift hash (8 bytes/iteration instead of FNV's 1 byte/iteration);
    // only used for open-addressed probing, so any uniform 64-bit hash preserves exact results.
    std::uint64_t h = 0x9E3779B97F4A7C15ull ^ static_cast<std::uint64_t>(s.size());
    std::size_t i = 0;
    for (; i + 8 <= s.size(); i += 8) {
        std::uint64_t w;
        std::memcpy(&w, s.data() + i, 8);
        h ^= w;
        h *= 0xBF58476D1CE4E5B9ull;
    }
    for (; i < s.size(); ++i) {
        h ^= static_cast<unsigned char>(s[i]);
        h *= 0x94D049BB133111EBull;
    }
    return static_cast<std::size_t>(h ^ (h >> 32));
}

} // namespace

std::vector<std::size_t> PakFile::effectiveEntryIndices() const {
    const std::size_t n = mEntries.size();
    std::vector<std::size_t> result;
    result.reserve(n);
    if (n == 0) return result;
    // Flat open-addressed hash set of entry indices (index+1 stored; 0 == empty). Avoids the
    // per-node allocations of std::unordered_set<string_view> when building the workspace index.
    std::size_t cap = 4;
    while (cap < n * 2) cap <<= 1;
    std::vector<std::uint32_t> table(cap, 0);
    const std::size_t mask = cap - 1;
    for (std::size_t i = n; i-- > 0;) {
        const std::string_view path = mEntries[i].fullPath;
        std::size_t slot = hashPathBytes(path) & mask;
        bool dup = false;
        while (table[slot] != 0) {
            if (mEntries[table[slot] - 1].fullPath == path) {
                dup = true;
                break;
            }
            slot = (slot + 1) & mask;
        }
        if (!dup) {
            table[slot] = static_cast<std::uint32_t>(i + 1);
            result.push_back(i);
        }
    }
    std::reverse(result.begin(), result.end());
    return result;
}

std::size_t PakFile::uniqueFileCount() const {
    const std::size_t n = mEntries.size();
    if (n == 0) return 0;
    std::size_t cap = 4;
    while (cap < n * 2) cap <<= 1;
    std::vector<std::uint32_t> table(cap, 0);
    const std::size_t mask = cap - 1;
    std::size_t count = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::string_view path = mEntries[i].fullPath;
        std::size_t slot = hashPathBytes(path) & mask;
        for (;;) {
            if (table[slot] == 0) {
                table[slot] = static_cast<std::uint32_t>(i + 1);
                ++count;
                break;
            }
            if (mEntries[table[slot] - 1].fullPath == path) break;
            slot = (slot + 1) & mask;
        }
    }
    return count;
}

std::vector<std::size_t> PakFile::findAll(std::string_view substring, bool ignoreCase, bool fileNameOnly) const {
    std::vector<std::size_t> hits;
    for (std::size_t i = 0; i < mEntries.size(); ++i) {
        const Entry& e = mEntries[i];
        const std::string_view hay = fileNameOnly ? e.fileName() : std::string_view(e.fullPath);
        bool match = false;
        if (ignoreCase) {
            match = containsIgnoreCase(hay, substring);
        } else if (substring.empty()) {
            match = true;
        } else {
            match = hay.find(substring) != std::string_view::npos;
        }
        if (match) {
            hits.push_back(i);
        }
    }
    return hits;
}

void PakFile::readAt(std::uint64_t offset, void* dst, std::size_t len) const {
    if (len == 0) {
        return;
    }
    if (mHandle == kInvalidHandle) {
        throw PakError("PAK file is closed: " + pathToUtf8(mPath));
    }
    if (offset > mFileSize || len > mFileSize - offset) {
        throw PakError("Read out of bounds (" + std::to_string(len) + " bytes at offset " + std::to_string(offset) +
                       ", file size " + std::to_string(mFileSize) + "): " + pathToUtf8(mPath));
    }
    preadExact(mHandle, offset, dst, len, mPath);
}

bool PakFile::isEncrypted(const Entry& e) const {
    // Matches PakFile.isEncrypted: always inspect the 16 bytes at diskOffset, without
    // looking at diskSize (short reads / out-of-range offsets report false). Tombstone records
    // whose offset still points at an EwAF256 header therefore report true, while
    // readSubfile() still returns empty bytes for every tombstone.
    if (mHandle == kInvalidHandle) {
        throw PakError("PAK file is closed: " + pathToUtf8(mPath));
    }
    if (e.diskOffset > mFileSize || mFileSize - e.diskOffset < ewaf::HEADER_SIZE) {
        return false;
    }
    std::uint8_t header[ewaf::HEADER_SIZE];
    readAt(e.diskOffset, header, sizeof(header));
    return ewaf::isEncrypted(header, sizeof(header));
}

std::vector<std::uint8_t> PakFile::encryptionFlags(std::size_t blockSize) const {
    if (mHandle == kInvalidHandle) {
        throw PakError("PAK file is closed: " + pathToUtf8(mPath));
    }
    if (blockSize < ewaf::HEADER_SIZE) {
        blockSize = ewaf::HEADER_SIZE;
    }
    std::vector<std::uint8_t> flags(mEntries.size(), 0);
    std::vector<std::size_t> order;
    order.reserve(mEntries.size());
    for (std::size_t i = 0; i < mEntries.size(); ++i) {
        const Entry& e = mEntries[i];
        if (e.diskOffset <= mFileSize && mFileSize - e.diskOffset >= ewaf::HEADER_SIZE) {
            order.push_back(i);
        }
    }
    std::sort(order.begin(), order.end(), [this](std::size_t a, std::size_t b) {
        return mEntries[a].diskOffset < mEntries[b].diskOffset;
    });

    std::vector<std::uint8_t> block;
    std::uint64_t loadedBlock = static_cast<std::uint64_t>(-1);
    for (std::size_t i : order) {
        const std::uint64_t off = mEntries[i].diskOffset;
        const std::uint64_t blockIndex = off / blockSize;
        if (blockIndex != loadedBlock) {
            const std::uint64_t start = blockIndex * blockSize;
            const std::uint64_t end = std::min<std::uint64_t>(mFileSize, start + blockSize);
            const std::size_t len = static_cast<std::size_t>(end - start);
            if (block.size() < len) {
                block.resize(len);
            }
            readAt(start, block.data(), len);
            loadedBlock = blockIndex;
        }
        const std::uint8_t* header = block.data() + static_cast<std::size_t>(off - blockIndex * blockSize);
        flags[i] = ewaf::isEncrypted(header, ewaf::HEADER_SIZE) ? 1 : 0;
    }
    return flags;
}

void PakFile::readRawData(const Entry& e, std::vector<std::uint8_t>& out) const {
    if (e.diskSize > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        throw PakError("Subfile too large: " + e.fullPath);
    }
    out.resize(static_cast<std::size_t>(e.diskSize));
    if (!out.empty()) {
        readAt(e.diskOffset, out.data(), out.size());
    }
}

std::vector<std::uint8_t> PakFile::readRawData(const Entry& e) const {
    std::vector<std::uint8_t> out;
    readRawData(e, out);
    return out;
}

void PakFile::readSubfile(const Entry& e, std::vector<std::uint8_t>& out) const {
    // Zero-length tombstone entries (deleted files) yield empty bytes without touching the file.
    if (e.diskSize == 0 || e.decompressedSize == 0) {
        out.clear();
        return;
    }
    std::vector<std::uint8_t> raw;
    try {
        // Read EXACTLY diskSize bytes; compressedSize may be larger and must never be used.
        readRawData(e, raw);
        ewaf::decryptIfEncrypted(raw); // no-op for plain zlib streams
        out.resize(static_cast<std::size_t>(e.decompressedSize));
        zlib::decompress(raw.data(), raw.size(), out.data(), out.size());
    } catch (const PakError& ex) {
        out.clear();
        throw PakError("Failed to read subfile '" + e.fullPath + "': " + ex.what());
    }
}

std::vector<std::uint8_t> PakFile::readSubfile(const Entry& e) const {
    std::vector<std::uint8_t> out;
    readSubfile(e, out);
    return out;
}

std::uint64_t PakFile::extract(const Entry& e, const std::filesystem::path& destFile) const {
    std::vector<std::uint8_t> data;
    readSubfile(e, data);
    writeFileBytes(destFile, data.data(), data.size(), true);
    return static_cast<std::uint64_t>(data.size());
}

std::vector<PakFile> loadPaks(const std::vector<std::filesystem::path>& paths, unsigned threadCount) {
    std::vector<PakFile> result(paths.size());
    if (paths.empty()) {
        return result;
    }
    unsigned threads = threadCount;
    if (threads == 0) {
        threads = std::thread::hardware_concurrency();
        if (threads == 0) {
            threads = 1;
        }
    }
    threads = std::min<unsigned>(threads, static_cast<unsigned>(paths.size()));

    std::vector<std::exception_ptr> errors(paths.size());
    std::atomic<std::size_t> next{0};
    auto worker = [&]() {
        for (;;) {
            const std::size_t i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= paths.size()) {
                break;
            }
            try {
                result[i].load(paths[i]);
            } catch (...) {
                errors[i] = std::current_exception();
            }
        }
    };

    if (threads <= 1) {
        worker();
    } else {
        std::vector<std::thread> pool;
        pool.reserve(threads);
        for (unsigned t = 0; t < threads; ++t) {
            pool.emplace_back(worker);
        }
        for (std::thread& t : pool) {
            t.join();
        }
    }
    for (const std::exception_ptr& err : errors) {
        if (err) {
            std::rethrow_exception(err);
        }
    }
    return result;
}

} // namespace pak
