#include "pak_writer.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <system_error>

#include "pak_error.hpp"

#ifdef _WIN32
#  define PAK_FSEEK _fseeki64
#else
#  define PAK_FSEEK fseeko
#endif

namespace pak {
namespace {

inline void putU32LE(std::uint8_t* p, std::uint32_t v) {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

std::FILE* openWriteBinary(const std::filesystem::path& p) {
#ifdef _WIN32
    return _wfopen(p.c_str(), L"wb");
#else
    return std::fopen(p.c_str(), "wb");
#endif
}

void writeAll(std::FILE* fp, const void* data, std::size_t len, const std::filesystem::path& path) {
    if (len != 0 && std::fwrite(data, 1, len, fp) != len) {
        throw PakError("Failed to write PAK file: " + pathToUtf8(path));
    }
}

void seekAbs(std::FILE* fp, std::uint64_t offset, const std::filesystem::path& path) {
    if (PAK_FSEEK(fp, static_cast<std::int64_t>(offset), SEEK_SET) != 0) {
        throw PakError("Failed to seek in PAK file: " + pathToUtf8(path));
    }
}

} // namespace

struct PakWriter::Impl {
    std::filesystem::path path;
    int level;
    std::FILE* fp = nullptr;
    std::vector<char> ioBuffer;
    bool created = false;
    bool finished = false;
    std::uint64_t pos = 0;
    zlib::Compressor compressor;
    std::vector<Entry> entries;
    std::vector<std::uint8_t> compressed;
    std::vector<std::uint8_t> encrypted;

    Impl(const std::filesystem::path& p, int lvl) : path(p), level(zlib::clampLevel(lvl)), compressor(zlib::clampLevel(lvl)) {}

    ~Impl() {
        if (fp != nullptr) {
            std::fclose(fp);
            fp = nullptr;
        }
    }

    void writeBlob(const std::uint8_t* blob, std::size_t blobLen, std::string_view pakPath, std::uint64_t realSize) {
        if (!created || finished) {
            throw PakError("PakWriter is not open for writing: " + pathToUtf8(path));
        }
        if (blob == nullptr || blobLen == 0) {
            throw PakError("PakWriter: internal error: empty blob");
        }
        if (entries.size() >= 0xFFFFFFFFull) {
            throw PakError("PakWriter: too many entries (PAK file count is 32-bit)");
        }
        if (pos > 0xFFFFFFFFull) {
            throw PakError("PakWriter: output exceeds the 4 GiB PAK offset limit");
        }
        const std::string normalized = normalizePakPath(pakPath);
        if (normalized.size() > MAX_PAK_PATH_BYTES) {
            throw PakError("PAK path is too long (" + std::to_string(normalized.size()) + " bytes, max " +
                           std::to_string(MAX_PAK_PATH_BYTES) + "): " + normalized);
        }

        Entry e;
        e.diskOffset = pos;
        e.diskSize = blobLen;
        e.decompressedSize = realSize;
        e.compressedSize = blobLen; // PakWriter writes compressedSize == rawSize == diskSize
        e.unknown = 0;
        e.fullPath = stripLeadingBackslash(normalized);

        writeAll(fp, blob, blobLen, path);
        pos += blobLen;
        if (pos > 0xFFFFFFFFull) {
            throw PakError("PakWriter: output exceeds the 4 GiB PAK offset limit");
        }
        entries.push_back(std::move(e));
    }
};

PakWriter::PakWriter(const std::filesystem::path& outputPath, int level) : mImpl(std::make_unique<Impl>(outputPath, level)) {}

PakWriter::~PakWriter() = default;

void PakWriter::create() {
    Impl& d = *mImpl;
    if (d.created) {
        throw PakError("PakWriter::create() was already called: " + pathToUtf8(d.path));
    }
    const auto parent = d.path.parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
        if (ec && !std::filesystem::is_directory(parent)) {
            throw PakError("Unable to create directory '" + pathToUtf8(parent) + "': " + ec.message());
        }
    }
    d.fp = openWriteBinary(d.path);
    if (d.fp == nullptr) {
        throw PakError("Unable to create PAK file: " + pathToUtf8(d.path));
    }
    d.ioBuffer.resize(1u << 20);
    std::setvbuf(d.fp, d.ioBuffer.data(), _IOFBF, d.ioBuffer.size());

    // Header placeholder; the real header is written by finish().
    const std::array<std::uint8_t, HEADER_SIZE> zeros{};
    writeAll(d.fp, zeros.data(), zeros.size(), d.path);
    d.pos = HEADER_SIZE;
    d.created = true;
}

void PakWriter::add(const std::uint8_t* data, std::size_t len, std::string_view pakPath, int levelOverride) {
    Impl& d = *mImpl;
    if (len != 0 && data == nullptr) {
        throw PakError("PakWriter::add: null data");
    }
    if (levelOverride >= 0 && zlib::clampLevel(levelOverride) != d.level) {
        zlib::Compressor local(zlib::clampLevel(levelOverride));
        d.compressed.clear();
        local.compress(data, len, d.compressed);
    } else {
        d.compressed.clear();
        d.compressor.compress(data, len, d.compressed);
    }
    d.writeBlob(d.compressed.data(), d.compressed.size(), pakPath, len);
}

void PakWriter::add(std::string_view data, std::string_view pakPath, int levelOverride) {
    add(reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), pakPath, levelOverride);
}

void PakWriter::add(const std::vector<std::uint8_t>& data, std::string_view pakPath, int levelOverride) {
    add(data.data(), data.size(), pakPath, levelOverride);
}

void PakWriter::addFile(const std::filesystem::path& file, std::string_view pakPath, int levelOverride) {
    const std::vector<std::uint8_t> bytes = readFileBytes(file);
    add(bytes.data(), bytes.size(), pakPath, levelOverride);
}

void PakWriter::addEncrypted(const std::uint8_t* data, std::size_t len, std::string_view pakPath, std::uint32_t keyId) {
    Impl& d = *mImpl;
    if (len != 0 && data == nullptr) {
        throw PakError("PakWriter::addEncrypted: null data");
    }
    d.compressed.clear();
    d.compressor.compress(data, len, d.compressed);
    d.encrypted = ewaf::encrypt(d.compressed.data(), d.compressed.size(), keyId);
    d.writeBlob(d.encrypted.data(), d.encrypted.size(), pakPath, len);
}

void PakWriter::addEncrypted(std::string_view data, std::string_view pakPath, std::uint32_t keyId) {
    addEncrypted(reinterpret_cast<const std::uint8_t*>(data.data()), data.size(), pakPath, keyId);
}

void PakWriter::addEncrypted(const std::vector<std::uint8_t>& data, std::string_view pakPath, std::uint32_t keyId) {
    addEncrypted(data.data(), data.size(), pakPath, keyId);
}

void PakWriter::addFileEncrypted(const std::filesystem::path& file, std::string_view pakPath, std::uint32_t keyId) {
    const std::vector<std::uint8_t> bytes = readFileBytes(file);
    addEncrypted(bytes.data(), bytes.size(), pakPath, keyId);
}

void PakWriter::addPrepared(const std::uint8_t* blob, std::size_t blobLen, std::string_view pakPath,
                            std::uint32_t realSize) {
    if (blob == nullptr || blobLen == 0) {
        throw PakError("PakWriter::addPrepared: empty blob (tombstones are skipped by repack)");
    }
    mImpl->writeBlob(blob, blobLen, pakPath, realSize);
}

void PakWriter::finish(bool padSparse) {
    Impl& d = *mImpl;
    if (!d.created) {
        throw PakError("PakWriter::create() was not called: " + pathToUtf8(d.path));
    }
    if (d.finished) {
        throw PakError("PakWriter::finish() was already called: " + pathToUtf8(d.path));
    }
    const std::uint64_t indexOffset = d.pos;
    if (indexOffset > 0xFFFFFFFFull) {
        throw PakError("PakWriter: index offset exceeds the 4 GiB PAK offset limit");
    }

    std::array<std::uint8_t, HEADER_SIZE> header{};
    std::memcpy(header.data(), PAK_MAGIC.data(), PAK_MAGIC.size());
    putU32LE(header.data() + 256, static_cast<std::uint32_t>(FORMAT_VERSION));
    putU32LE(header.data() + 260, static_cast<std::uint32_t>(d.entries.size()));
    putU32LE(header.data() + 264, static_cast<std::uint32_t>(indexOffset));

    seekAbs(d.fp, 0, d.path);
    writeAll(d.fp, header.data(), header.size(), d.path);
    seekAbs(d.fp, indexOffset, d.path);

    std::array<std::uint8_t, INDEX_ENTRY_SIZE> rec{};
    for (const Entry& e : d.entries) {
        rec.fill(0);
        const std::string normalized = normalizePakPath(e.fullPath);
        std::memcpy(rec.data(), normalized.data(), std::min(normalized.size(), MAX_PAK_PATH_BYTES));
        putU32LE(rec.data() + 256, static_cast<std::uint32_t>(e.diskSize));
        putU32LE(rec.data() + 260, static_cast<std::uint32_t>(e.decompressedSize));
        putU32LE(rec.data() + 264, static_cast<std::uint32_t>(e.compressedSize));
        putU32LE(rec.data() + 268, static_cast<std::uint32_t>(e.diskOffset));
        putU32LE(rec.data() + 272, static_cast<std::uint32_t>(e.unknown));
        writeAll(d.fp, rec.data(), rec.size(), d.path);
    }

    if (padSparse && indexOffset < SPARSE_PAD_OFFSET) {
        seekAbs(d.fp, SPARSE_PAD_OFFSET, d.path);
        const std::uint8_t one = 1;
        writeAll(d.fp, &one, 1, d.path);
    }

    if (std::fflush(d.fp) != 0) {
        throw PakError("Failed to flush PAK file: " + pathToUtf8(d.path));
    }
    std::FILE* fp = d.fp;
    d.fp = nullptr;
    if (std::fclose(fp) != 0) {
        throw PakError("Failed to close PAK file: " + pathToUtf8(d.path));
    }
    d.finished = true;
}

bool PakWriter::isCreated() const { return mImpl->created; }
bool PakWriter::isFinished() const { return mImpl->finished; }
std::size_t PakWriter::entryCount() const { return mImpl->entries.size(); }
std::uint64_t PakWriter::dataEnd() const { return mImpl->pos; }
int PakWriter::level() const { return mImpl->level; }
const std::filesystem::path& PakWriter::outputPath() const { return mImpl->path; }

} // namespace pak
