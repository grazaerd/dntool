#include "zlib_codec.hpp"

#include <algorithm>
#include <cstring>
#include <string>

#include "pak_error.hpp"
#include "zlib.h"

namespace pak::zlib {

int clampLevel(int level) {
    return std::clamp(level, MIN_LEVEL, MAX_LEVEL);
}

namespace {

void checkZlib(int ret, const char* what) {
    if (ret == Z_OK || ret == Z_STREAM_END || ret == Z_BUF_ERROR) return;
    throw PakError(std::string("zlib-turbo: ") + what + " failed (" + std::to_string(ret) + ")");
}

} // namespace

Compressor::Compressor(int level) {
    mLevel = clampLevel(level);
    z_stream* zs = new z_stream{};
    mCompressor = zs;
    // MAX_WBITS (15) emits the zlib wrapper (RFC 1950) required by Dragon Nest PAK subfiles.
    const int ret = deflateInit2(zs, mLevel, Z_DEFLATED, MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
    if (ret != Z_OK) {
        delete zs;
        mCompressor = nullptr;
        throw PakError("zlib-turbo: deflateInit2 failed (" + std::to_string(ret) + ")");
    }
}

Compressor::~Compressor() {
    if (mCompressor != nullptr) {
        z_stream* zs = static_cast<z_stream*>(mCompressor);
        deflateEnd(zs);
        delete zs;
    }
}

void Compressor::compress(const std::uint8_t* data, std::size_t len, std::vector<std::uint8_t>& out) {
    z_stream& zs = *static_cast<z_stream*>(mCompressor);
    const std::uint8_t dummy = 0;
    const Bytef* in = (len != 0 && data != nullptr) ? reinterpret_cast<const Bytef*>(data) : &dummy;
    const uLong bound = deflateBound(&zs, static_cast<uLong>(len));
    const std::size_t oldSize = out.size();
    out.resize(oldSize + static_cast<std::size_t>(bound));
    zs.next_in = const_cast<Bytef*>(in);
    zs.avail_in = static_cast<uInt>(len);
    zs.next_out = reinterpret_cast<Bytef*>(out.data() + oldSize);
    zs.avail_out = static_cast<uInt>(bound);
    const int ret = deflate(&zs, Z_FINISH);
    const std::size_t written = static_cast<std::size_t>(zs.total_out);
    deflateReset(&zs);
    if (ret != Z_STREAM_END) {
        out.resize(oldSize);
        throw PakError("zlib-turbo: deflate failed (" + std::to_string(ret) + ")");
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

    // One reusable inflater per thread (z_stream is not thread-safe). Z_FINISH stops at the end
    // of the zlib stream and tolerates trailing bytes, as required by 32-byte EwAF256 blocks.
    struct Holder {
        z_stream zs{};
        bool ready = false;
        ~Holder() {
            if (ready) inflateEnd(&zs);
        }
    };
    thread_local Holder holder;
    if (!holder.ready) {
        const int ret = inflateInit2(&holder.zs, MAX_WBITS);
        if (ret != Z_OK) {
            throw PakError("zlib-turbo: inflateInit2 failed (" + std::to_string(ret) + ")");
        }
        holder.ready = true;
    }
    z_stream& zs = holder.zs;
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data));
    zs.avail_in = static_cast<uInt>(len);
    zs.next_out = reinterpret_cast<Bytef*>(out);
    zs.avail_out = static_cast<uInt>(outSize);
    const int ret = inflate(&zs, Z_FINISH);
    const std::size_t actual = static_cast<std::size_t>(zs.total_out);
    if (ret != Z_STREAM_END || actual != outSize) {
        // Any malformed/short/oversized stream can leave zlib's internal state unusable; drop
        // and recreate the thread_local inflater on the next call instead of reusing it.
        inflateEnd(&zs);
        holder.ready = false;
        if (ret == Z_DATA_ERROR || ret == Z_MEM_ERROR || ret == Z_NEED_DICT || ret == Z_STREAM_ERROR) {
            checkZlib(ret, "inflate");
        }
        throw PakError("inflate failed: decompressed " + std::to_string(actual) + " bytes, expected " +
                       std::to_string(outSize) + " (ret " + std::to_string(ret) + ")");
    }
    inflateReset(&zs);
}

std::vector<std::uint8_t> decompress(const std::uint8_t* data, std::size_t len, std::size_t outSize) {
    std::vector<std::uint8_t> out(outSize);
    decompress(data, len, out.data(), outSize);
    return out;
}

} // namespace pak::zlib
