#ifndef PAK_WRITER_HPP
#define PAK_WRITER_HPP

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string_view>
#include <vector>

#include "ewaf256.hpp"
#include "pak_core.hpp"
#include "zlib_codec.hpp"

namespace pak {

// Sequential PAK writer. Layout: 1024-byte header, blobs from offset 1024, then the index table
// (fileCount * 316-byte records). Each blob is a zlib stream, optionally wrapped in EwAF256.
// Paths are normalized to the PAK convention (leading '\', backslash separators) on write.
class PakWriter {
public:
    explicit PakWriter(const std::filesystem::path& outputPath, int level = zlib::DEFAULT_LEVEL);
    ~PakWriter();
    PakWriter(const PakWriter&) = delete;
    PakWriter& operator=(const PakWriter&) = delete;

    // Creates/truncates the output file and writes a zeroed header placeholder (blobs start at 1024).
    void create();

    // Adds raw bytes compressed with zlib (writer level, or levelOverride clamped to 0..12 when >= 0).
    void add(const std::uint8_t* data, std::size_t len, std::string_view pakPath, int levelOverride = -1);
    void add(std::string_view data, std::string_view pakPath, int levelOverride = -1);
    void add(const std::vector<std::uint8_t>& data, std::string_view pakPath, int levelOverride = -1);
    // Reads the file into memory, then add().
    void addFile(const std::filesystem::path& file, std::string_view pakPath, int levelOverride = -1);

    // Adds raw bytes compressed with zlib and then encrypted in the EwAF256 format.
    void addEncrypted(const std::uint8_t* data, std::size_t len, std::string_view pakPath,
                      std::uint32_t keyId = ewaf::DEFAULT_KEY_ID);
    void addEncrypted(std::string_view data, std::string_view pakPath, std::uint32_t keyId = ewaf::DEFAULT_KEY_ID);
    void addEncrypted(const std::vector<std::uint8_t>& data, std::string_view pakPath,
                      std::uint32_t keyId = ewaf::DEFAULT_KEY_ID);
    void addFileEncrypted(const std::filesystem::path& file, std::string_view pakPath,
                          std::uint32_t keyId = ewaf::DEFAULT_KEY_ID);

    // Appends an already-compressed (and optionally EwAF256-wrapped) blob verbatim, recording the
    // original uncompressed size `realSize`. Used by parallel repack workers so compression can
    // happen off the sequential write path while diskOffset/index order stays exact.
    void addPrepared(const std::uint8_t* blob, std::size_t blobLen, std::string_view pakPath,
                     std::uint32_t realSize);

    // Writes the real header and the index table and closes the file. When padSparse is true and
    // the data ends before 0x20000000, a single 0x01 byte is written at 0x20000000 (the gap is not
    // marked sparse; use fsutil if needed).
    void finish(bool padSparse = false);

    bool isCreated() const;
    bool isFinished() const;
    std::size_t entryCount() const;
    std::uint64_t dataEnd() const; // offset at which the index is / will be written
    int level() const;
    const std::filesystem::path& outputPath() const;

private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace pak

#endif // PAK_WRITER_HPP
