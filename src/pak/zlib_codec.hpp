#ifndef PAK_ZLIB_CODEC_HPP
#define PAK_ZLIB_CODEC_HPP

#include <cstddef>
#include <cstdint>
#include <vector>

struct libdeflate_compressor; // libdeflate.h

namespace pak::zlib {

// libdeflate levels: 0 (stored) .. 12 (slowest / best ratio). ZlibCodec defaults to 12.
inline constexpr int MIN_LEVEL = 0;
inline constexpr int MAX_LEVEL = 12;
inline constexpr int DEFAULT_LEVEL = 12;

int clampLevel(int level);

// Reusable zlib (RFC 1950) compressor backed by libdeflate. Instances are NOT thread-safe.
class Compressor {
public:
    explicit Compressor(int level = DEFAULT_LEVEL);
    ~Compressor();
    Compressor(const Compressor&) = delete;
    Compressor& operator=(const Compressor&) = delete;

    // Appends the zlib stream to `out` (existing content is preserved). Throws PakError on failure.
    void compress(const std::uint8_t* data, std::size_t len, std::vector<std::uint8_t>& out);
    std::vector<std::uint8_t> compress(const std::uint8_t* data, std::size_t len);
    int level() const;

private:
    libdeflate_compressor* mCompressor = nullptr;
    int mLevel = MIN_LEVEL;
};

// One-shot zlib compression (allocates a temporary compressor).
std::vector<std::uint8_t> compress(const std::uint8_t* data, std::size_t len, int level = DEFAULT_LEVEL);
std::vector<std::uint8_t> compress(const std::vector<std::uint8_t>& data, int level = DEFAULT_LEVEL);

// Inflates a zlib stream into exactly `outSize` bytes. Trailing bytes after the end of the zlib
// stream are ignored (required for 32-byte EwAF256 blobs whose single ciphertext block is not
// PKCS#7-unpadded). Throws PakError on corrupt data, a size mismatch, or (outSize == 0).
void decompress(const std::uint8_t* data, std::size_t len, std::uint8_t* out, std::size_t outSize);

// Convenience wrapper returning a buffer of exactly `outSize` bytes.
std::vector<std::uint8_t> decompress(const std::uint8_t* data, std::size_t len, std::size_t outSize);

} // namespace pak::zlib

#endif // PAK_ZLIB_CODEC_HPP
