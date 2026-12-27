#include "zlib_codec.hpp"

#include <algorithm>
#include <string>

#include "libdeflate.h"
#include "pak_error.hpp"

namespace pak::zlib {

int clampLevel(int level) {
    return std::clamp(level, MIN_LEVEL, MAX_LEVEL);
}

Compressor::Compressor(int level) {
    mLevel = clampLevel(level);
    mCompressor = libdeflate_alloc_compressor(mLevel);
    if (mCompressor == nullptr) {
        throw PakError("libdeflate: failed to allocate compressor");
    }
}

Compressor::~Compressor() {
    if (mCompressor != nullptr) {
        libdeflate_free_compressor(mCompressor);
    }
}

void Compressor::compress(const std::uint8_t* data, std::size_t len, std::vector<std::uint8_t>& out) {
    static const std::uint8_t kDummy = 0; // libdeflate must not receive a null input pointer
    const void* in = (len != 0 && data != nullptr) ? static_cast<const void*>(data) : static_cast<const void*>(&kDummy);
    const std::size_t bound = libdeflate_zlib_compress_bound(mCompressor, len);
    const std::size_t oldSize = out.size();
    out.resize(oldSize + bound);
    std::size_t written = libdeflate_zlib_compress(mCompressor, in, len, out.data() + oldSize, bound);
    if (written == 0) {
        out.resize(oldSize);
        throw PakError("libdeflate: zlib compression failed");
    }
    out.resize(oldSize + written);
}

std::vector<std::uint8_t> Compressor::compress(const std::uint8_t* data, std::size_t len) {
    std::vector<std::uint8_t> out;
    compress(data, len, out);
    return out;
}

int Compressor::level() const {
    return mLevel;
}

std::vector<std::uint8_t> compress(const std::uint8_t* data, std::size_t len, int level) {
    Compressor compressor(level);
    return compressor.compress(data, len);
}

std::vector<std::uint8_t> compress(const std::vector<std::uint8_t>& data, int level) {
    return compress(data.data(), data.size(), level);
}

void decompress(const std::uint8_t* data, std::size_t len, std::uint8_t* out, std::size_t outSize) {
    if (data == nullptr || len == 0) {
        throw PakError("inflate failed: empty input");
    }
    if (outSize == 0) {
        throw PakError("inflate failed: expected output size is 0");
    }
    if (out == nullptr) {
        throw PakError("inflate failed: null output buffer");
    }

    // libdeflate decompressors are cheap to keep around but not thread-safe, so one per thread.
    struct Holder {
        libdeflate_decompressor* decompressor = nullptr;
        ~Holder() {
            if (decompressor != nullptr) {
                libdeflate_free_decompressor(decompressor);
            }
        }
    };
    thread_local Holder holder;
    if (holder.decompressor == nullptr) {
        holder.decompressor = libdeflate_alloc_decompressor();
        if (holder.decompressor == nullptr) {
            throw PakError("libdeflate: failed to allocate decompressor");
        }
    }

    std::size_t actual = 0;
    const libdeflate_result result =
        libdeflate_zlib_decompress(holder.decompressor, data, len, out, outSize, &actual);
    if (result == LIBDEFLATE_SUCCESS) {
        if (actual != outSize) {
            throw PakError("inflate failed: decompressed " + std::to_string(actual) + " bytes, expected " +
                           std::to_string(outSize));
        }
        return;
    }
    if (result == LIBDEFLATE_BAD_DATA) {
        throw PakError("inflate failed: invalid or corrupt zlib data");
    }
    if (result == LIBDEFLATE_INSUFFICIENT_SPACE) {
        throw PakError("inflate failed: decompressed data exceeds declared size " + std::to_string(outSize));
    }
    if (result == LIBDEFLATE_SHORT_OUTPUT) {
        throw PakError("inflate failed: decompressed data is shorter than expected size " + std::to_string(outSize));
    }
    throw PakError("inflate failed: libdeflate error " + std::to_string(static_cast<int>(result)));
}

std::vector<std::uint8_t> decompress(const std::uint8_t* data, std::size_t len, std::size_t outSize) {
    std::vector<std::uint8_t> out(outSize);
    decompress(data, len, out.data(), outSize);
    return out;
}

} // namespace pak::zlib
