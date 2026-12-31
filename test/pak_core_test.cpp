// Standalone tests for the C++20 PAK core (J:\dntool\src\pak).
//
// Build (from PowerShell):
//   & "J:\clang\bin\clang++.exe" -std=c++20 -O2 -I "J:\dntool\lib\zlib-turbo" -I "J:\dntool\build-release\lib\zlib-turbo" -I "J:\dntool\build-release\lib\zlib-turbo" -I "J:\dntool\src" ^
//       "J:\dntool\test\pak_core_test.cpp" "J:\dntool\src\pak\aes256.cpp" "J:\dntool\src\pak\ewaf256.cpp" ^
//       "J:\dntool\src\pak\zlib_codec.cpp" "J:\dntool\src\pak\pak_io.cpp" "J:\dntool\src\pak\pak_writer.cpp" ^
//       "J:\dntool\src\pak\pak_repacker.cpp" "J:\dntool\src\pak\pak_tool.cpp" ^
//       "J:\dntool\build-release\lib\zlib-turbo\libzs.a" -o "J:\dntool\test\pak_core_test.exe"
//
// Usage: pak_core_test.exe [--full-scan] [--full]
//   --full-scan  additionally scans EwAF256 headers of all 32 client PAKs (313,646 effective entries)
//                to validate the 52,955 encrypted / 201 tombstone totals. This reads ~5.6 GiB of
//                64 KiB blocks, so a cold run takes 40-80 s on this machine.
//   --full       implies --full-scan and additionally runs strip-enc / re-encrypt at level 12 on the
//                whole Patch00001004.pak (about 3-4 minutes; the default run uses level 6 for the
//                full-patch roundtrip and level 12 only on a small real subset PAK).
//
// The real-PAK tests require L:\DragonNest\Resource00.pak .. Resource31.pak and
// J:\DNresource\Datamine\00001004\Patch00001004.pak; they are skipped (with a message) if absent.

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#ifdef _WIN32
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <psapi.h>
#endif

#include "zlib.h"

#include "pak/aes256.hpp"
#include "pak/ewaf256.hpp"
#include "pak/pak_core.hpp"
#include "pak/pak_repacker.hpp"
#include "pak/pak_tool.hpp"
#include "pak/pak_writer.hpp"
#include "pak/zlib_codec.hpp"

namespace {

// ------------------------------------------------------------------------------------------------
// Tiny test harness
// ------------------------------------------------------------------------------------------------
int gChecks = 0;
int gFailures = 0;

void reportFail(const std::string& what, const char* file, int line, const std::string& detail = {}) {
    ++gFailures;
    std::cout << "  [FAIL] " << file << ":" << line << ": " << what;
    if (!detail.empty()) {
        std::cout << " -- " << detail;
    }
    std::cout << "\n";
}

#define CHECK(expr)                                                                  \
    do {                                                                             \
        ++gChecks;                                                                   \
        if (!(expr)) {                                                               \
            reportFail(#expr, __FILE__, __LINE__);                                   \
        }                                                                            \
    } while (0)

template <typename A, typename B>
bool valuesEqual(const A& a, const B& b) {
    if constexpr (std::is_integral_v<A> && std::is_integral_v<B> && !std::is_same_v<A, bool> && !std::is_same_v<B, bool>) {
        return std::cmp_equal(a, b); // safe for mixed signed/unsigned
    } else {
        return a == b;
    }
}

template <typename A, typename B>
void checkEq(const A& a, const B& b, const char* ea, const char* eb, const char* file, int line) {
    ++gChecks;
    if (!valuesEqual(a, b)) {
        std::ostringstream os;
        os << "lhs=" << a << " rhs=" << b;
        reportFail(std::string(ea) + " == " + eb, file, line, os.str());
    }
}
#define CHECK_EQ(a, b) checkEq((a), (b), #a, #b, __FILE__, __LINE__)

#define CHECK_THROWS(expr)                                                           \
    do {                                                                             \
        ++gChecks;                                                                   \
        bool threw_ = false;                                                         \
        try {                                                                        \
            (void)(expr);                                                            \
        } catch (const pak::PakError&) {                                             \
            threw_ = true;                                                           \
        } catch (const std::exception&) {                                            \
            threw_ = true;                                                           \
        }                                                                            \
        if (!threw_) {                                                               \
            reportFail("expected exception: " #expr, __FILE__, __LINE__);            \
        }                                                                            \
    } while (0)

// Like CHECK_THROWS but requires pak::PakError specifically.
#define CHECK_THROWS_PAK(expr)                                                       \
    do {                                                                             \
        ++gChecks;                                                                   \
        bool threw_ = false;                                                         \
        try {                                                                        \
            (void)(expr);                                                            \
        } catch (const pak::PakError&) {                                             \
            threw_ = true;                                                           \
        } catch (...) {                                                              \
        }                                                                            \
        if (!threw_) {                                                               \
            reportFail("expected pak::PakError: " #expr, __FILE__, __LINE__);        \
        }                                                                            \
    } while (0)

using Clock = std::chrono::steady_clock;

long long msSince(Clock::time_point t0) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - t0).count();
}

void section(const char* name) {
    std::cout << "\n=== " << name << " ===\n";
}

// ------------------------------------------------------------------------------------------------
// Helpers
// ------------------------------------------------------------------------------------------------
const std::filesystem::path kWork = "J:\\Temp\\opencode\\pak_core_test_work";
const std::filesystem::path kResourceDir = "L:\\DragonNest";
const std::filesystem::path kPatchPak = "J:\\DNresource\\Datamine\\00001004\\Patch00001004.pak";

std::string toHex(const std::uint8_t* data, std::size_t len) {
    static const char* digits = "0123456789abcdef";
    std::string s;
    s.reserve(len * 2);
    for (std::size_t i = 0; i < len; ++i) {
        s.push_back(digits[data[i] >> 4]);
        s.push_back(digits[data[i] & 0x0F]);
    }
    return s;
}
std::string toHex(const std::vector<std::uint8_t>& v) {
    return toHex(v.data(), v.size());
}

std::vector<std::uint8_t> fromHex(std::string_view hex) {
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return 0;
    };
    std::vector<std::uint8_t> out;
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i + 1 < hex.size(); i += 2) {
        out.push_back(static_cast<std::uint8_t>((nibble(hex[i]) << 4) | nibble(hex[i + 1])));
    }
    return out;
}

std::vector<std::uint8_t> bytesOf(std::string_view s) {
    return std::vector<std::uint8_t>(s.begin(), s.end());
}

std::string stringOf(const std::vector<std::uint8_t>& v) {
    return std::string(v.begin(), v.end());
}

std::vector<std::uint8_t> makePattern(std::size_t size, std::uint32_t seed) {
    std::vector<std::uint8_t> out(size);
    std::uint32_t state = seed ? seed : 1;
    for (std::size_t i = 0; i < size; ++i) {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        out[i] = static_cast<std::uint8_t>(state >> 24);
    }
    return out;
}

void writeBytesFile(const std::filesystem::path& p, const std::vector<std::uint8_t>& data, bool createParents = true) {
    pak::writeFileBytes(p, data.empty() ? nullptr : data.data(), data.size(), createParents);
}

void writeU32(std::vector<std::uint8_t>& buf, std::size_t off, std::uint32_t v) {
    buf[off] = static_cast<std::uint8_t>(v & 0xFF);
    buf[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFF);
    buf[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFF);
    buf[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFF);
}

std::uint32_t readU32(const std::vector<std::uint8_t>& buf, std::size_t off) {
    return static_cast<std::uint32_t>(buf[off]) | (static_cast<std::uint32_t>(buf[off + 1]) << 8) |
           (static_cast<std::uint32_t>(buf[off + 2]) << 16) | (static_cast<std::uint32_t>(buf[off + 3]) << 24);
}

struct MemInfo {
    double workingSetMB = 0;
    double privateMB = 0;
};

MemInfo currentMem() {
    MemInfo info;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc))) {
        info.workingSetMB = static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
        info.privateMB = static_cast<double>(pmc.PrivateUsage) / (1024.0 * 1024.0);
    }
#endif
    return info;
}

// Hand-built index record (raw on-disk path must already include the leading '\').
std::vector<std::uint8_t> makeIndexRecord(const std::string& rawPath, std::uint32_t diskSize,
                                          std::uint32_t decompressedSize, std::uint32_t compressedSize,
                                          std::uint32_t diskOffset, std::int32_t unknown) {
    std::vector<std::uint8_t> rec(pak::INDEX_ENTRY_SIZE, 0);
    std::memcpy(rec.data(), rawPath.data(), std::min(rawPath.size(), pak::PATH_FIELD_SIZE));
    writeU32(rec, 256, diskSize);
    writeU32(rec, 260, decompressedSize);
    writeU32(rec, 264, compressedSize);
    writeU32(rec, 268, diskOffset);
    writeU32(rec, 272, static_cast<std::uint32_t>(unknown));
    return rec;
}

void writeHeader(std::vector<std::uint8_t>& pak, std::uint32_t fileCount, std::uint32_t indexOffset,
                 std::int32_t version = 11, std::string_view magic = pak::PAK_MAGIC) {
    std::memset(pak.data(), 0, pak::HEADER_SIZE);
    std::memcpy(pak.data(), magic.data(), std::min(magic.size(), pak::MAGIC_FIELD_SIZE));
    writeU32(pak, 256, static_cast<std::uint32_t>(version));
    writeU32(pak, 260, fileCount);
    writeU32(pak, 264, indexOffset);
}

// ------------------------------------------------------------------------------------------------
// 1. AES-256
// ------------------------------------------------------------------------------------------------
void testAes256() {
    section("AES-256 (self-contained, FIPS-197 / SP 800-38A vectors)");
    using pak::Aes256;

    // FIPS-197 Appendix C.3 (AES-256)
    {
        const auto key = fromHex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f");
        const auto pt = fromHex("00112233445566778899aabbccddeeff");
        Aes256 aes(key.data());
        std::uint8_t ct[16];
        std::uint8_t back[16];
        aes.encryptBlock(pt.data(), ct);
        CHECK_EQ(toHex(ct, 16), "8ea2b7ca516745bfeafc49904b496089");
        aes.decryptBlock(ct, back);
        CHECK(std::memcmp(back, pt.data(), 16) == 0);
        // in-place block operation
        std::uint8_t block[16];
        std::memcpy(block, pt.data(), 16);
        aes.encryptBlock(block, block);
        CHECK(std::memcmp(block, ct, 16) == 0);
        aes.decryptBlock(block, block);
        CHECK(std::memcmp(block, pt.data(), 16) == 0);
    }

    // NIST SP 800-38A F.1.5 / F.1.6 ECB-AES256 (4 blocks)
    {
        const auto key = fromHex("603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4");
        const auto pt = fromHex("6bc1bee22e409f96e93d7e117393172a"
                                "ae2d8a571e03ac9c9eb76fac45af8e51"
                                "30c81c46a35ce411e5fbc1191a0a52ef"
                                "f69f2445df4f9b17ad2b417be66c3710");
        const auto expected = fromHex("f3eed1bdb5d2a03c064b5a7e3db181f8"
                                      "591ccb10d410ed26dc5ba74a31362870"
                                      "b6ed21b99ca6f4f9f153e7b1beafed1d"
                                      "23304b7a39f9f3ff067d8d8f9e24ecc7");
        Aes256 aes(key.data());
        std::vector<std::uint8_t> ct(pt.size());
        aes.encryptEcb(pt.data(), ct.data(), pt.size());
        CHECK(ct == expected);
        std::vector<std::uint8_t> back(pt.size());
        aes.decryptEcb(ct.data(), back.data(), ct.size());
        CHECK(back == pt);
        // in-place multi-block roundtrip
        std::vector<std::uint8_t> buf = pt;
        aes.encryptEcb(buf.data(), buf.size());
        CHECK(buf == expected);
        aes.decryptEcb(buf.data(), buf.size());
        CHECK(buf == pt);
        // wrong length rejected
        CHECK_THROWS_PAK(aes.encryptEcb(pt.data(), ct.data(), 20));
        CHECK_THROWS_PAK(aes.decryptEcb(pt.data(), ct.data(), 17));
    }

    // Unkeyed cipher throws
    {
        Aes256 empty;
        std::uint8_t in[16] = {};
        std::uint8_t out[16] = {};
        CHECK(!empty.hasKey());
        CHECK_THROWS_PAK(empty.encryptBlock(in, out));
        CHECK_THROWS_PAK(empty.decryptBlock(in, out));
    }
    std::cout << "  AES-256 vectors OK\n";
}

// ------------------------------------------------------------------------------------------------
// 2. EwAF256
// ------------------------------------------------------------------------------------------------
void testEwaf256() {
    section("EwAF256 key table / header / encrypt-decrypt roundtrip");
    namespace ewaf = pak::ewaf;

    // --- Key table sanity ---
    CHECK_EQ(ewaf::keyTable().size(), 41);
    CHECK_EQ(ewaf::KEY_COUNT, 41);
    CHECK_EQ(ewaf::keyTable().front().id, ewaf::MASTER_KEY_ID);
    CHECK_EQ(ewaf::MASTER_KEY_ID, 0x8992FD01u);
    CHECK_EQ(ewaf::DEFAULT_KEY_ID, 0x9BA1A303u);
    for (std::size_t i = 0; i < ewaf::keyTable().size(); ++i) {
        const ewaf::KeyEntry& k = ewaf::keyTable()[i];
        CHECK_EQ(k.ascii.size(), 31);
        CHECK_EQ(static_cast<int>(k.key[31]), 0); // 31 ASCII chars + NUL
        CHECK(std::memcmp(k.key.data(), k.ascii.data(), 31) == 0);
        CHECK(ewaf::findKey(k.id) == &k);
        if (i > 0) {
            CHECK(ewaf::keyTable()[i - 1].id < k.id); // sorted ascending
        }
    }
    CHECK_EQ(std::string(ewaf::findKey(ewaf::MASTER_KEY_ID)->ascii), "fTD6kNYM6vECvYVc3pUutQJ9ZiPoKxQ");
    CHECK_EQ(std::string(ewaf::findKey(ewaf::DEFAULT_KEY_ID)->ascii), "v4K2jD1GzHMIfNM52KOX2wb4r6xOv3H");
    CHECK_EQ(std::string(ewaf::findKey(0x89CF9131u)->ascii), "M7KaljQDaJer1otikwySCfUs2u72sZQ");
    CHECK(ewaf::findKey(0x00000000u) == nullptr);
    CHECK(ewaf::findKey(0xDEADBEEFu) == nullptr);

    // --- Known header / payload vectors (cross-checked against AES/ECB/NoPadding) ---
    {
        const auto plain = ewaf::makeHeaderPlaintext(ewaf::DEFAULT_KEY_ID);
        CHECK_EQ(toHex(plain.data(), plain.size()), "45774146323536394241314133303300"); // "EwAF2569BA1A303\0"
        const auto header = ewaf::makeHeader(ewaf::DEFAULT_KEY_ID);
        CHECK_EQ(toHex(header.data(), header.size()), "a09b84019bb422a04e89b0147968a5cc");
        std::uint32_t id = 0;
        CHECK(ewaf::parseHeader(plain.data(), id));
        CHECK_EQ(id, ewaf::DEFAULT_KEY_ID);
        // master key header for another id
        CHECK_EQ(toHex(ewaf::makeHeaderPlaintext(0x89CF9131u).data(), 16), "45774146323536383943463931333100");
        std::array<std::uint8_t, 16> bad1 = plain;
        bad1[0] = 'X';
        CHECK(!ewaf::parseHeader(bad1.data(), id));
        std::array<std::uint8_t, 16> bad2 = plain;
        bad2[9] = 'Z';
        CHECK(!ewaf::parseHeader(bad2.data(), id));
        CHECK(!ewaf::parseHeader(nullptr, id));

        // encrypt() of a 36-byte payload with the default key: header + 48-byte ciphertext
        const std::string sample = "DragonNest PAK EwAF256 test payload!";
        CHECK_EQ(sample.size(), 36);
        const auto blob = ewaf::encrypt(sample, ewaf::DEFAULT_KEY_ID);
        CHECK_EQ(blob.size(), 16 + 48);
        CHECK_EQ(toHex(blob), std::string("a09b84019bb422a04e89b0147968a5cc") +
                                  "4acfde7a354bb6eaa6b36ee4ba1306fe0629c9931053ceaf54d498e90ebc43230a486fa35cf43177b5cbbcda43f7f442");
        CHECK(ewaf::isEncrypted(blob.data(), blob.size()));
        CHECK(ewaf::isEncrypted(blob));
        auto copy = blob;
        CHECK(ewaf::decryptIfEncrypted(copy));
        CHECK(copy == bytesOf(sample));
    }

    // --- Roundtrip through all 41 keys and a range of payload lengths ---
    {
        const std::size_t sizes[] = {0, 1, 15, 16, 17, 31, 32, 33, 64, 1000};
        std::uint64_t cases = 0;
        for (const ewaf::KeyEntry& k : ewaf::keyTable()) {
            for (std::size_t len : sizes) {
                const auto payload = makePattern(len, static_cast<std::uint32_t>(k.id ^ len));
                const auto blob = ewaf::encrypt(payload.data(), payload.size(), k.id);
                // 16-byte header + PKCS#7 padded payload (1..16 bytes of padding)
                CHECK_EQ(blob.size(), 16 + len + (16 - len % 16));
                CHECK_EQ(blob.size() % 16, 0);
                std::uint8_t hdrPlain[16];
                pak::Aes256 master(ewaf::findKey(ewaf::MASTER_KEY_ID)->key.data());
                master.decryptBlock(blob.data(), hdrPlain);
                std::uint32_t parsedId = 0;
                CHECK(ewaf::parseHeader(hdrPlain, parsedId));
                CHECK_EQ(parsedId, k.id);
                CHECK(ewaf::isEncrypted(blob));
                auto out = blob;
                CHECK(ewaf::decryptIfEncrypted(out));
                // Single 16-byte ciphertext blocks (rawSize == 32: payload len 0..15) are passed
                // through whole WITHOUT PKCS#7 unpadding, matching the client; anything larger
                // is unpadded back to the exact original payload.
                std::vector<std::uint8_t> expected = payload;
                if (blob.size() == 32) {
                    const std::uint8_t pad = static_cast<std::uint8_t>(16 - (len % 16));
                    expected.assign(16, pad);
                    std::memcpy(expected.data(), payload.data(), len);
                }
                CHECK(out == expected);
                ++cases;
            }
        }
        std::cout << "  roundtrips: " << cases << " (41 keys x " << (sizeof(sizes) / sizeof(sizes[0])) << " sizes)\n";
    }

    // --- Non-encrypted data is left untouched ---
    {
        auto plain = pak::zlib::compress(bytesOf("plain zlib payload"), 6);
        const auto original = plain;
        CHECK(!ewaf::isEncrypted(plain));
        CHECK(!ewaf::decryptIfEncrypted(plain));
        CHECK(plain == original);
        // Short / misaligned blobs are never treated as encrypted
        auto shortBlob = plain;
        shortBlob.resize(16, 0);
        CHECK(!ewaf::decryptIfEncrypted(shortBlob));
        auto misaligned = bytesOf(std::string(33, '\0'));
        CHECK(!ewaf::decryptIfEncrypted(misaligned));
    }

    // --- Encrypt compressed data and decrypt + inflate ---
    {
        const auto data = makePattern(5000, 777);
        const auto z = pak::zlib::compress(data, 9);
        const auto blob = ewaf::encrypt(z.data(), z.size(), 0x89CF9131u);
        CHECK(ewaf::isEncrypted(blob));
        auto working = blob;
        CHECK(ewaf::decryptIfEncrypted(working));
        CHECK(working == z);
        const auto inflated = pak::zlib::decompress(working.data(), working.size(), data.size());
        CHECK(inflated == data);
    }

    // --- Single 16-byte ciphertext block (rawSize == 32): no PKCS#7 unpad, zlib ignores trailing bytes ---
    {
        const std::string text = "A"; // zlib stream fits in one 16-byte block
        const auto z = pak::zlib::compress(bytesOf(text), 6);
        CHECK(z.size() <= 16);
        std::array<std::uint8_t, 16> block{};
        block.fill(0xA5); // trailing garbage after the zlib stream
        std::memcpy(block.data(), z.data(), z.size());
        const auto header = ewaf::makeHeader(ewaf::DEFAULT_KEY_ID);
        const ewaf::KeyEntry* ke = ewaf::findKey(ewaf::DEFAULT_KEY_ID);
        pak::Aes256 cipher(ke->key.data());
        cipher.encryptBlock(block.data(), block.data());
        std::vector<std::uint8_t> raw(32);
        std::memcpy(raw.data(), header.data(), 16);
        std::memcpy(raw.data() + 16, block.data(), 16);
        CHECK(ewaf::isEncrypted(raw));
        auto copy = raw;
        CHECK(ewaf::decryptIfEncrypted(copy));
        CHECK_EQ(copy.size(), 16); // passed through whole, NOT unpadded
        const auto inflated = pak::zlib::decompress(copy.data(), copy.size(), text.size());
        CHECK(inflated == bytesOf(text));
    }

    // --- Malformed inputs ---
    {
        // Unknown payload key id in an otherwise valid-looking header
        {
            const auto header = ewaf::makeHeader(0xDEADBEEFu);
            std::vector<std::uint8_t> blob(48);
            std::memcpy(blob.data(), header.data(), 16);
            for (std::size_t i = 16; i < blob.size(); ++i) blob[i] = static_cast<std::uint8_t>(i);
            CHECK(ewaf::isEncrypted(blob));
            auto copy = blob;
            CHECK_THROWS_PAK(ewaf::decryptIfEncrypted(copy));
        }
        // Invalid PKCS#7 padding: pad byte 0
        {
            std::vector<std::uint8_t> padded(32, 'x');
            padded[31] = 0x00;
            const auto header = ewaf::makeHeader(ewaf::DEFAULT_KEY_ID);
            pak::Aes256 cipher(ewaf::findKey(ewaf::DEFAULT_KEY_ID)->key.data());
            cipher.encryptEcb(padded.data(), padded.size());
            std::vector<std::uint8_t> blob(16 + 32);
            std::memcpy(blob.data(), header.data(), 16);
            std::memcpy(blob.data() + 16, padded.data(), 32);
            auto copy = blob;
            CHECK_THROWS_PAK(ewaf::decryptIfEncrypted(copy));
        }
        // Invalid PKCS#7 padding: pad length 3 but only the last byte is 3
        {
            std::vector<std::uint8_t> padded(32, 'x');
            padded[30] = 'y';
            padded[31] = 3;
            const auto header = ewaf::makeHeader(ewaf::DEFAULT_KEY_ID);
            pak::Aes256 cipher(ewaf::findKey(ewaf::DEFAULT_KEY_ID)->key.data());
            cipher.encryptEcb(padded.data(), padded.size());
            std::vector<std::uint8_t> blob(16 + 32);
            std::memcpy(blob.data(), header.data(), 16);
            std::memcpy(blob.data() + 16, padded.data(), 32);
            auto copy = blob;
            CHECK_THROWS_PAK(ewaf::decryptIfEncrypted(copy));
        }
        // Invalid key id text in the decrypted header ("EwAF256" + "ZZZZZZZZ" + NUL)
        {
            std::array<std::uint8_t, 16> hdrPlain{};
            std::memcpy(hdrPlain.data(), "EwAF256", 7);
            std::memcpy(hdrPlain.data() + 7, "ZZZZZZZZ", 8);
            pak::Aes256 master(ewaf::findKey(ewaf::MASTER_KEY_ID)->key.data());
            std::array<std::uint8_t, 16> hdr{};
            master.encryptBlock(hdrPlain.data(), hdr.data());
            std::vector<std::uint8_t> blob(48, 0x11);
            std::memcpy(blob.data(), hdr.data(), 16);
            auto copy = blob;
            CHECK(ewaf::isEncrypted(blob)); // magic alone is enough for isEncrypted
            CHECK_THROWS_PAK(ewaf::decryptIfEncrypted(copy));
        }
        // Encrypting with an unknown key id throws
        CHECK_THROWS_PAK(ewaf::encrypt(reinterpret_cast<const std::uint8_t*>("data"), 4, 0xDEADBEEFu));
    }
    std::cout << "  EwAF256 key table, vectors, padding edge cases and errors OK\n";
}

// ------------------------------------------------------------------------------------------------
// 3. zlib codec
// ------------------------------------------------------------------------------------------------
void testZlibCodec() {
    section("zlib codec (zlib-turbo wrapper)");
    namespace zlib = pak::zlib;

    for (int level : {0, 1, 6, 9, 12}) {
        for (std::size_t size : {1u, 10u, 1000u, 100000u}) {
            const auto data = makePattern(size, static_cast<std::uint32_t>(size * 31 + level));
            const auto compressed = zlib::compress(data.data(), data.size(), level);
            CHECK(!compressed.empty());
            const auto inflated = zlib::decompress(compressed.data(), compressed.size(), data.size());
            CHECK(inflated == data);
        }
    }
    // Reusable compressor appends to a buffer
    {
        zlib::Compressor compressor(6);
        CHECK_EQ(compressor.level(), 6);
        std::vector<std::uint8_t> out = {'H', 'I'};
        const auto data = bytesOf("some data to compress");
        compressor.compress(data.data(), data.size(), out);
        CHECK_EQ(out.size() > 2, true);
        CHECK(out[0] == 'H' && out[1] == 'I');
        const auto inflated = zlib::decompress(out.data() + 2, out.size() - 2, data.size());
        CHECK(inflated == data);
    }
    // Empty input compresses to a valid non-empty zlib stream
    {
        const auto emptyCompressed = zlib::compress(static_cast<const std::uint8_t*>(nullptr), 0, 6);
        CHECK(!emptyCompressed.empty());
        CHECK(emptyCompressed.size() <= 16); // small valid zlib stream (header + empty block + adler32)
        CHECK_EQ(emptyCompressed[0], static_cast<std::uint8_t>(0x78)); // zlib header
        CHECK_THROWS_PAK(zlib::decompress(emptyCompressed.data(), emptyCompressed.size(), 0));
    }
    // Level clamping
    {
        const auto data = bytesOf("clamp");
        const auto l0 = zlib::compress(data.data(), data.size(), -5);
        const auto l12 = zlib::compress(data.data(), data.size(), 99);
        CHECK(zlib::decompress(l0.data(), l0.size(), data.size()) == data);
        CHECK(zlib::decompress(l12.data(), l12.size(), data.size()) == data);
        zlib::Compressor c0(-3);
        zlib::Compressor c13(50);
        CHECK_EQ(c0.level(), zlib::MIN_LEVEL);
        CHECK_EQ(c13.level(), zlib::MAX_LEVEL);
    }
    // Trailing bytes after the zlib stream are ignored (needed for 32-byte EwAF256 blobs)
    {
        const auto data = makePattern(777, 5);
        auto compressed = zlib::compress(data.data(), data.size(), 6);
        compressed.insert(compressed.end(), 10, 0xEE);
        CHECK(zlib::decompress(compressed.data(), compressed.size(), data.size()) == data);
    }
    // Corrupt data / wrong expected size throw
    {
        const auto data = makePattern(1000, 9);
        auto compressed = zlib::compress(data.data(), data.size(), 6);
        compressed[compressed.size() / 2] ^= 0xFF;
        CHECK_THROWS_PAK(zlib::decompress(compressed.data(), compressed.size(), data.size()));
        const auto good = zlib::compress(data.data(), data.size(), 6);
        CHECK_THROWS_PAK(zlib::decompress(good.data(), good.size(), data.size() - 1)); // output too small
        CHECK_THROWS_PAK(zlib::decompress(good.data(), good.size(), data.size() + 1)); // size mismatch
        CHECK_THROWS_PAK(zlib::decompress(nullptr, 0, 10));
    }
    std::cout << "  zlib compress/decompress roundtrips (levels 0,1,6,9,12) + error paths OK\n";
}

// ------------------------------------------------------------------------------------------------
// 4. Hand-crafted synthetic PAK: raw layout, tombstones, compressedSize lies, duplicates, errors
// ------------------------------------------------------------------------------------------------
void testSyntheticPak() {
    section("Synthetic hand-crafted PAK: tombstones, compressedSize lies, duplicates, invalid files");
    const std::filesystem::path dir = kWork / "synthetic";
    std::filesystem::create_directories(dir);

    const std::string hello = "hello world";
    const std::string lies = "compressedSize lies";
    const auto zHello = pak::zlib::compress(bytesOf(hello), 6);
    const auto zLies = pak::zlib::compress(bytesOf(lies), 6);
    const std::uint32_t off0 = 1024;
    const std::uint32_t off1 = off0 + static_cast<std::uint32_t>(zHello.size());
    const std::uint32_t indexOffset = off1 + static_cast<std::uint32_t>(zLies.size());

    std::vector<std::uint8_t> pak(indexOffset, 0);
    writeHeader(pak, 7, indexOffset);
    std::memcpy(pak.data() + off0, zHello.data(), zHello.size());
    std::memcpy(pak.data() + off1, zLies.data(), zLies.size());

    std::vector<std::vector<std::uint8_t>> records;
    // 0: normal entry whose compressedSize field is a lie (larger than diskSize)
    records.push_back(makeIndexRecord("\\a\\hello.txt", static_cast<std::uint32_t>(zHello.size()), 11,
                                      static_cast<std::uint32_t>(zHello.size() + 777), off0, 0));
    // 1: classic zero-length tombstone
    records.push_back(makeIndexRecord("\\tomb\\zero.bin", 0, 0, 0, 0, 0));
    // 2: diskSize == 0 but decompressedSize != 0 -> tombstone
    records.push_back(makeIndexRecord("\\tomb\\real.bin", 0, 100, 0, off0, 0));
    // 3: diskSize != 0 but decompressedSize == 0 -> tombstone
    records.push_back(makeIndexRecord("\\tomb\\empty.bin", static_cast<std::uint32_t>(zHello.size()), 0,
                                      static_cast<std::uint32_t>(zHello.size()), off0, 0));
    // 4: live entry with compressedSize > diskSize and negative unknown
    records.push_back(makeIndexRecord("\\weird\\lies.bin", static_cast<std::uint32_t>(zLies.size()),
                                      static_cast<std::uint32_t>(lies.size()),
                                      static_cast<std::uint32_t>(zLies.size() + 5000), off1, -7));
    // 5,6: duplicate path, live record first, trailing tombstone last (last wins)
    records.push_back(makeIndexRecord("\\dup\\file.txt", static_cast<std::uint32_t>(zHello.size()), 11,
                                      static_cast<std::uint32_t>(zHello.size()), off0, 0));
    records.push_back(makeIndexRecord("\\dup\\file.txt", 0, 0, 0, 0, 0));

    for (const auto& rec : records) {
        pak.insert(pak.end(), rec.begin(), rec.end());
    }
    const std::filesystem::path pakPath = dir / "handcrafted.pak";
    pak::writeFileBytes(pakPath, pak.data(), pak.size());

    pak::PakFile p = pak::PakFile::open(pakPath);
    CHECK_EQ(p.header().magic, std::string(pak::PAK_MAGIC));
    CHECK_EQ(p.header().version, 11);
    CHECK_EQ(p.header().fileCount, 7u);
    CHECK_EQ(p.header().indexOffset, indexOffset);
    CHECK_EQ(p.fileCount(), 7u);
    CHECK_EQ(p.fileCount(), p.entries().size());

    // Entry 0: path without leading '\', fields intact
    const pak::Entry& e0 = p.entry(0);
    CHECK_EQ(e0.fullPath, std::string("a\\hello.txt"));
    CHECK_EQ(std::string(e0.fileName()), std::string("hello.txt"));
    CHECK_EQ(e0.diskSize, zHello.size());
    CHECK_EQ(e0.decompressedSize, 11u);
    CHECK_EQ(e0.compressedSize, zHello.size() + 777);
    CHECK_EQ(e0.diskOffset, off0);
    CHECK_EQ(e0.unknown, 0);
    CHECK(!e0.isTombstone());
    CHECK(!p.isEncrypted(e0));
    CHECK_EQ(p.readRawData(e0).size(), zHello.size());
    CHECK_EQ(stringOf(p.readSubfile(e0)), hello);
    CHECK_EQ(stringOf(p.readSubfile(0)), hello);

    // Entry 4: compressedSize > diskSize, unknown = -7; read uses exact diskSize
    const pak::Entry& e4 = p.entry(4);
    CHECK_EQ(e4.fullPath, std::string("weird\\lies.bin"));
    CHECK_EQ(e4.compressedSize, zLies.size() + 5000);
    CHECK_EQ(e4.unknown, -7);
    CHECK(e4.compressedSize > e4.diskSize);
    CHECK_EQ(stringOf(p.readSubfile(e4)), lies);

    // Tombstones: entries 1, 2, 3
    const std::size_t tombIndices[] = {1, 2, 3, 6};
    for (std::size_t idx : tombIndices) {
        const pak::Entry& e = p.entry(idx);
        CHECK(e.isTombstone());
        CHECK(!p.isEncrypted(e));
        CHECK(p.readSubfile(e).empty());
        CHECK(p.readSubfile(idx).empty());
        std::vector<std::uint8_t> reused = {1, 2, 3};
        p.readSubfile(e, reused);
        CHECK(reused.empty());
    }
    CHECK(p.entries()[1].diskSize == 0 && p.entries()[1].decompressedSize == 0);
    CHECK(p.entries()[2].diskSize == 0 && p.entries()[2].decompressedSize == 100);
    CHECK(p.entries()[3].diskSize == zHello.size() && p.entries()[3].decompressedSize == 0);
    CHECK(p.readRawData(p.entry(2)).empty()); // diskSize == 0 -> no disk read

    // Duplicates: last record wins for lookups; raw entries keep both
    const pak::Entry* dup = p.find("dup\\file.txt");
    CHECK(dup != nullptr);
    CHECK_EQ(dup - p.entries().data(), static_cast<std::ptrdiff_t>(6));
    CHECK(dup->isTombstone());
    CHECK(p.find("\\dup\\file.txt") == dup); // leading '\' accepted
    CHECK(p.findIgnoreCase("DUP\\FILE.TXT") == dup);
    CHECK_EQ(p.findAll("dup", true).size(), 2u);
    CHECK_EQ(p.findAll("DUP", false).size(), 0u);
    CHECK(p.find("a\\hello.txt") != nullptr);
    CHECK(p.find("A\\HELLO.TXT") == nullptr);
    CHECK(p.findIgnoreCase("A\\HELLO.TXT") == p.find("a\\hello.txt"));
    CHECK_EQ(p.findAll("hello.txt", true, true).size(), 1u);
    CHECK(p.find("does\\not\\exist") == nullptr);

    // Effective entries: last-wins (indices 0,1,2,3,4,6)
    const auto effective = p.effectiveEntryIndices();
    const std::vector<std::size_t> expectedEffective = {0, 1, 2, 3, 4, 6};
    CHECK(effective == expectedEffective);
    CHECK_EQ(p.uniqueFileCount(), 6u);
    CHECK_THROWS_PAK(p.entry(7));

    // Extracting the hand-crafted PAK skips tombstones and superseded duplicates
    const std::filesystem::path dumpDir = dir / "dump";
    const pak::DumpStats ds = pak::dumpPak(p, dumpDir);
    CHECK_EQ(ds.total, 6u);
    CHECK_EQ(ds.written, 2u);
    CHECK_EQ(ds.skippedTombstone, 4u);
    CHECK_EQ(ds.bytes, hello.size() + lies.size());
    CHECK_EQ(stringOf(pak::readFileBytes(dumpDir / "a" / "hello.txt")), hello);
    CHECK_EQ(stringOf(pak::readFileBytes(dumpDir / "weird" / "lies.bin")), lies);
    CHECK(!std::filesystem::exists(dumpDir / "tomb"));
    CHECK(!std::filesystem::exists(dumpDir / "dup"));

    // CLI helper: ls reports the unique count and marks tombstones
    {
        std::ostringstream out;
        std::ostringstream err;
        CHECK_EQ(pak::runCli({"ls", pak::pathToUtf8(pakPath)}, out, err), 0);
        CHECK(out.str().find("Read 6 files") != std::string::npos);
        CHECK(out.str().find("[tombstone]") != std::string::npos);
        CHECK(out.str().find("a\\hello.txt") != std::string::npos);
        CHECK(err.str().empty());
    }

    // Close: further reads throw, header/entries remain accessible
    {
        p.close();
        CHECK(!p.isOpen());
        CHECK_EQ(p.fileCount(), 7u);
        CHECK_THROWS_PAK(p.readSubfile(p.entry(0)));
        CHECK_THROWS_PAK(p.isEncrypted(p.entry(0)));
    }

    // --- Invalid PAK files ---
    {
        auto badMagic = pak;
        badMagic[0] = 'X';
        pak::writeFileBytes(dir / "bad_magic.pak", badMagic.data(), badMagic.size());
        CHECK_THROWS_PAK(pak::PakFile::open(dir / "bad_magic.pak"));

        auto badVersion = pak;
        writeU32(badVersion, 256, 10);
        pak::writeFileBytes(dir / "bad_version.pak", badVersion.data(), badVersion.size());
        CHECK_THROWS_PAK(pak::PakFile::open(dir / "bad_version.pak"));

        auto badIndexOffset = pak;
        writeU32(badIndexOffset, 264, 512);
        pak::writeFileBytes(dir / "bad_index_offset.pak", badIndexOffset.data(), badIndexOffset.size());
        CHECK_THROWS_PAK(pak::PakFile::open(dir / "bad_index_offset.pak"));

        auto truncatedIndex = pak;
        writeU32(truncatedIndex, 260, 8); // claims 8 records, only 7 present
        pak::writeFileBytes(dir / "truncated_index.pak", truncatedIndex.data(), truncatedIndex.size());
        CHECK_THROWS_PAK(pak::PakFile::open(dir / "truncated_index.pak"));

        auto tiny = pak;
        tiny.resize(100);
        pak::writeFileBytes(dir / "tiny.pak", tiny.data(), tiny.size());
        CHECK_THROWS_PAK(pak::PakFile::open(dir / "tiny.pak"));

        CHECK_THROWS_PAK(pak::PakFile::open(dir / "does_not_exist.pak"));
        CHECK_THROWS_PAK(pak::PakFile::open(dir));
    }

    // --- Corrupt zlib blob ---
    {
        const std::vector<std::uint8_t> garbage = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x11, 0x22, 0x33};
        const std::uint32_t idxOff = 1024 + static_cast<std::uint32_t>(garbage.size());
        std::vector<std::uint8_t> badPak(idxOff, 0);
        writeHeader(badPak, 1, idxOff);
        std::memcpy(badPak.data() + 1024, garbage.data(), garbage.size());
        const auto rec = makeIndexRecord("\\corrupt.bin", static_cast<std::uint32_t>(garbage.size()), 64,
                                         static_cast<std::uint32_t>(garbage.size()), 1024, 0);
        badPak.insert(badPak.end(), rec.begin(), rec.end());
        pak::writeFileBytes(dir / "corrupt_zlib.pak", badPak.data(), badPak.size());
        const pak::PakFile cp = pak::PakFile::open(dir / "corrupt_zlib.pak");
        CHECK_EQ(cp.fileCount(), 1u);
        CHECK(!cp.isEncrypted(cp.entry(0)));
        CHECK_THROWS_PAK(cp.readSubfile(cp.entry(0)));
    }

    std::cout << "  hand-crafted index, tombstones, compressedSize lies, duplicates and error paths OK\n";
}

// ------------------------------------------------------------------------------------------------
// 5. PakWriter + packFolder
// ------------------------------------------------------------------------------------------------
void testWriterAndPackFolder() {
    section("PakWriter / packFolder (plain + EwAF256)");
    const std::filesystem::path base = kWork / "packtest";
    const std::filesystem::path folder = base / "myfolder";
    std::filesystem::create_directories(folder / "sub" / "deep");

    struct SrcFile {
        std::string rel; // relative to myfolder
        std::vector<std::uint8_t> data;
    };
    const std::string unicodeName = "unicode_\xED\x95\x9C\xEA\xB8\x80.txt"; // "unicode_한글.txt" (UTF-8)
    std::vector<SrcFile> src;
    src.push_back({"hello.txt", bytesOf("hello world")});
    src.push_back({"sub\\pattern.bin", makePattern(65536, 12345)});
    src.push_back({"sub\\repeat.txt", bytesOf(std::string(200000, 'A') + "end")});
    src.push_back({"empty.bin", {}});
    src.push_back({"sub\\deep\\" + unicodeName, bytesOf("unicode content \xEC\x9C\xA0\xEB\x8B\x88\xEC\xBD\x94\xEB\x93\x9C")});

    std::uint64_t totalSourceBytes = 0;
    for (const auto& f : src) {
        const auto p = folder / pak::utf8ToPath(f.rel);
        pak::writeFileBytes(p, f.data.data(), f.data.size());
        totalSourceBytes += f.data.size();
    }

    // --- Plain packFolder at level 6 ---
    const std::filesystem::path plainPak = kWork / "packed_plain.pak";
    const pak::Stats plainStats = pak::packFolder(folder, plainPak, 6, false);
    CHECK_EQ(plainStats.files, 5u);
    CHECK_EQ(plainStats.encryptedOutput, 0u);
    CHECK_EQ(plainStats.encryptedStripped, 0u);
    CHECK_EQ(plainStats.inputBytes, totalSourceBytes);
    CHECK_EQ(plainStats.decompressedBytes, totalSourceBytes);
    CHECK_EQ(plainStats.outputBytes, static_cast<std::uint64_t>(std::filesystem::file_size(plainPak)));
    CHECK(plainStats.toString().find("files=5") != std::string::npos);

    {
        const pak::PakFile p = pak::PakFile::open(plainPak);
        CHECK_EQ(p.fileCount(), 5u);
        CHECK_EQ(p.uniqueFileCount(), 5u);
        std::set<std::string> names;
        for (const pak::Entry& e : p.entries()) {
            names.insert(e.fullPath);
            CHECK(e.fullPath.rfind("\\", 0) != 0); // fullPath has no leading '\'
            CHECK(e.fullPath.rfind("myfolder\\", 0) == 0); // selected folder name preserved
            if (e.fullPath == "myfolder\\empty.bin") {
                // 0-byte source file: decompressedSize == 0, so readers treat it as an empty (tombstone-like) entry
                CHECK(e.isTombstone());
                CHECK_EQ(e.decompressedSize, 0u);
                CHECK(p.readSubfile(e).empty());
            } else {
                CHECK(!e.isTombstone());
            }
            CHECK(!p.isEncrypted(e));
            const auto raw = p.readRawData(e);
            CHECK_EQ(raw.size(), e.diskSize);
            CHECK_EQ(raw.size(), e.compressedSize);
            CHECK(!raw.empty());
            CHECK_EQ(raw[0], static_cast<std::uint8_t>(0x78)); // plain zlib stream
        }
        std::set<std::string> expected = {"myfolder\\hello.txt", "myfolder\\sub\\pattern.bin", "myfolder\\sub\\repeat.txt",
                                          "myfolder\\empty.bin", "myfolder\\sub\\deep\\" + unicodeName};
        CHECK(names == expected);

        // Lookup conventions
        CHECK(p.find("\\myfolder\\hello.txt") == p.find("myfolder\\hello.txt"));
        CHECK(p.find("myfolder\\hello.txt") != nullptr);
        CHECK_EQ(std::string(p.find("myfolder\\hello.txt")->fileName()), std::string("hello.txt"));
        CHECK(p.find("MYFOLDER\\HELLO.TXT") == nullptr);
        CHECK(p.findIgnoreCase("MYFOLDER\\HELLO.TXT") == p.find("myfolder\\hello.txt"));
        CHECK(p.find("myfolder\\sub\\deep\\" + unicodeName) != nullptr);

        // Byte-identical content for every source file
        for (const auto& f : src) {
            const pak::Entry* e = p.find("myfolder\\" + f.rel);
            CHECK(e != nullptr);
            if (e != nullptr) {
                const auto data = p.readSubfile(*e);
                CHECK(data == f.data);
            }
        }
    }

    // --- Raw on-disk layout of the plain PAK (header, 316-byte records, leading '\', blob offsets) ---
    {
        const std::vector<std::uint8_t> raw = pak::readFileBytes(plainPak);
        CHECK(raw.size() > pak::HEADER_SIZE);
        CHECK_EQ(std::string(reinterpret_cast<const char*>(raw.data())), std::string(pak::PAK_MAGIC));
        CHECK_EQ(readU32(raw, 256), 11u);
        CHECK_EQ(readU32(raw, 260), 5u);
        const std::uint32_t idxOff = readU32(raw, 264);
        CHECK_EQ(idxOff, static_cast<std::uint32_t>(raw.size() - 5 * pak::INDEX_ENTRY_SIZE));
        bool headerPaddingZero = true;
        for (std::size_t i = 268; i < pak::HEADER_SIZE; ++i) {
            if (raw[i] != 0) headerPaddingZero = false;
        }
        CHECK(headerPaddingZero);

        const pak::PakFile p = pak::PakFile::open(plainPak);
        for (std::size_t i = 0; i < p.fileCount(); ++i) {
            const std::size_t rec = idxOff + i * pak::INDEX_ENTRY_SIZE;
            const std::string expectedRawPath = "\\" + p.entries()[i].fullPath;
            CHECK_EQ(std::string(reinterpret_cast<const char*>(raw.data() + rec)), expectedRawPath); // leading '\' written
            CHECK_EQ(raw[rec + expectedRawPath.size()], 0); // NUL terminated
            CHECK_EQ(readU32(raw, rec + 256), static_cast<std::uint32_t>(p.entries()[i].diskSize));
            CHECK_EQ(readU32(raw, rec + 260), static_cast<std::uint32_t>(p.entries()[i].decompressedSize));
            CHECK_EQ(readU32(raw, rec + 264), static_cast<std::uint32_t>(p.entries()[i].diskSize)); // compressedSize == diskSize
            CHECK_EQ(readU32(raw, rec + 268), static_cast<std::uint32_t>(p.entries()[i].diskOffset));
            CHECK_EQ(readU32(raw, rec + 272), 0u); // unknown
            bool recPadZero = true;
            for (std::size_t k = 276; k < pak::INDEX_ENTRY_SIZE; ++k) {
                if (raw[rec + k] != 0) recPadZero = false;
            }
            CHECK(recPadZero);
            // Blob at diskOffset is exactly the raw data of the entry
            const std::uint32_t off = readU32(raw, rec + 268);
            const std::uint32_t len = readU32(raw, rec + 256);
            CHECK(off >= 1024 && off + len <= idxOff);
            const std::vector<std::uint8_t> blob(raw.begin() + off, raw.begin() + off + len);
            CHECK(blob == p.readRawData(p.entry(i)));
        }
    }

    // --- Encrypted packFolder (level 5) ---
    const std::filesystem::path encPak = kWork / "packed_enc.pak";
    const pak::Stats encStats = pak::packFolder(folder, encPak, 5, true);
    CHECK_EQ(encStats.files, 5u);
    CHECK_EQ(encStats.encryptedOutput, 5u);
    CHECK_EQ(encStats.encryptedStripped, 0u);
    CHECK_EQ(encStats.inputBytes, totalSourceBytes);
    CHECK_EQ(encStats.outputBytes, static_cast<std::uint64_t>(std::filesystem::file_size(encPak)));
    CHECK(encStats.outputBytes > plainStats.outputBytes); // encryption adds padding + headers

    {
        const pak::PakFile p = pak::PakFile::open(encPak);
        const auto defaultHeader = pak::ewaf::makeHeader(pak::ewaf::DEFAULT_KEY_ID);
        CHECK_EQ(p.fileCount(), 5u);
        for (const pak::Entry& e : p.entries()) {
            CHECK(p.isEncrypted(e));
            CHECK_EQ(e.diskSize % 16, 0u);
            CHECK(e.diskSize >= 32u); // 16-byte header + at least one ciphertext block
            const auto raw = p.readRawData(e);
            CHECK(std::memcmp(raw.data(), defaultHeader.data(), 16) == 0);
            const pak::Entry* srcEntry = nullptr;
            for (const auto& f : src) {
                if ("myfolder\\" + f.rel == e.fullPath) {
                    const auto expected = f.data;
                    CHECK(p.readSubfile(e) == expected);
                    srcEntry = &e;
                }
            }
            CHECK(srcEntry != nullptr);
            if (e.fullPath == "myfolder\\empty.bin") {
                // 8-byte zlib empty stream + padding fits in one 16-byte ciphertext block -> rawSize 32
                CHECK_EQ(e.diskSize, 32u);
                CHECK(p.readSubfile(e).empty());
            }
        }
    }

    // --- PakWriter direct API ---
    {
        const std::filesystem::path directPak = kWork / "direct.pak";
        pak::PakWriter w(directPak, 4);
        CHECK(!w.isCreated());
        CHECK_EQ(w.level(), 4);
        CHECK_THROWS_PAK(w.add(std::string_view("x"), "a.txt")); // before create()
        w.create();
        CHECK(w.isCreated());
        CHECK_THROWS_PAK(w.create()); // create() twice
        w.add(std::string_view("no-leading"), "no_leading\\a.txt");
        w.add(std::string_view("forward"), "/with/forward/slash.txt");
        w.add(std::string_view("already"), "\\already.txt");
        CHECK_EQ(w.entryCount(), 3u);
        w.addFile(folder / "hello.txt", "added\\file.txt", 6);
        w.addEncrypted(std::string_view("alt-key"), "enc\\alt.txt", 0x89CF9131u);
        w.addFileEncrypted(folder / "hello.txt", "enc/file.txt", pak::ewaf::DEFAULT_KEY_ID);
        w.add(std::string_view("default-level"), "override\\lvl.txt");
        const std::uint64_t dataEnd = w.dataEnd();
        w.finish();
        CHECK(w.isFinished());
        CHECK_THROWS_PAK(w.finish());
        CHECK_THROWS_PAK(w.add(std::string_view("late"), "late.txt"));
        CHECK_EQ(static_cast<std::uint64_t>(std::filesystem::file_size(directPak)),
                 dataEnd + w.entryCount() * pak::INDEX_ENTRY_SIZE);

        const pak::PakFile p = pak::PakFile::open(directPak);
        CHECK_EQ(p.fileCount(), 7u);
        CHECK_EQ(p.header().indexOffset, static_cast<std::uint32_t>(dataEnd));
        const char* expectedPaths[] = {"no_leading\\a.txt", "with\\forward\\slash.txt", "already.txt", "added\\file.txt",
                                       "enc\\alt.txt", "enc\\file.txt", "override\\lvl.txt"};
        const char* expectedContents[] = {"no-leading", "forward", "already", "hello world", "alt-key", "hello world",
                                          "default-level"};
        for (std::size_t i = 0; i < 7; ++i) {
            CHECK_EQ(p.entries()[i].fullPath, std::string(expectedPaths[i]));
            CHECK_EQ(stringOf(p.readSubfile(p.entries()[i])), std::string(expectedContents[i]));
        }
        CHECK(p.isEncrypted(p.entry(4)));
        CHECK(p.isEncrypted(p.entry(5)));
        CHECK(!p.isEncrypted(p.entry(3)));
        const auto altHeader = pak::ewaf::makeHeader(0x89CF9131u);
        const auto defaultHeader = pak::ewaf::makeHeader(pak::ewaf::DEFAULT_KEY_ID);
        CHECK(std::memcmp(p.readRawData(p.entry(4)).data(), altHeader.data(), 16) == 0);
        CHECK(std::memcmp(p.readRawData(p.entry(5)).data(), defaultHeader.data(), 16) == 0);
        // levelOverride 6 on added\file.txt produces a different blob than level 4? (content equal regardless)
        CHECK_EQ(p.entries()[3].decompressedSize, 11u);
        // compressedSize == diskSize for every written entry
        for (const pak::Entry& e : p.entries()) {
            CHECK_EQ(e.compressedSize, e.diskSize);
            CHECK_EQ(e.unknown, 0);
        }
    }

    // --- Writer path validation ---
    {
        const std::filesystem::path badPak = kWork / "bad_path.pak";
        pak::PakWriter w(badPak, 6);
        w.create();
        std::string tooLong(250, 'a');
        tooLong += "\\file.txt"; // 259 bytes > 255
        CHECK_THROWS_PAK(w.add(std::string_view("data"), tooLong));
        // 255 raw bytes including the leading '\' (i.e. 254 fullPath chars + NUL) is the maximum.
        CHECK_THROWS_PAK(w.add(std::string_view("bad"), std::string(255, 'c'))); // '\' + 255 = 256 raw bytes
        std::string maxPath(254, 'b');
        w.add(std::string_view("ok"), maxPath);
        w.finish();
        const pak::PakFile p = pak::PakFile::open(badPak);
        CHECK_EQ(p.fileCount(), 1u);
        CHECK_EQ(p.entries()[0].fullPath.size(), 254u);
        CHECK_EQ(stringOf(p.readSubfile(p.entries()[0])), std::string("ok"));
    }

    // --- packFolder on a folder whose path has a trailing separator keeps the folder name ---
    {
        const std::filesystem::path trailPak = kWork / "trailing.pak";
        pak::Stats st = pak::packFolder(folder.string() + "\\", trailPak, 1, false);
        CHECK_EQ(st.files, 5u);
        const pak::PakFile p = pak::PakFile::open(trailPak);
        CHECK(p.find("myfolder\\hello.txt") != nullptr);
    }

    // --- packFolder at level 12 on the small folder (default level path) ---
    {
        const std::filesystem::path l12Pak = kWork / "packed_l12_small.pak";
        pak::Stats st = pak::packFolder(folder, l12Pak, 12, false);
        CHECK_EQ(st.files, 5u);
        const pak::PakFile p = pak::PakFile::open(l12Pak);
        for (const auto& f : src) {
            const pak::Entry* e = p.find("myfolder\\" + f.rel);
            CHECK(e != nullptr);
            if (e != nullptr) CHECK(p.readSubfile(*e) == f.data);
        }
    }

    std::cout << "  packFolder plain: " << plainStats.toString() << "\n";
    std::cout << "  packFolder encrypted: " << encStats.toString() << "\n";
    std::cout << "  writer layout, path normalization, encrypted entries and UTF-8 file names OK\n";
}

// ------------------------------------------------------------------------------------------------
// 6. repack / stripEncryption / first-wins duplicates / CLI
// ------------------------------------------------------------------------------------------------
void testRepackSynthetic() {
    section("repack / stripEncryption (first-wins duplicates) + CLI functions");
    const std::filesystem::path dir = kWork / "repack";
    std::filesystem::create_directories(dir);

    const std::filesystem::path pakA = dir / "A.pak";
    const std::filesystem::path pakB = dir / "B.pak";
    {
        pak::PakWriter w(pakA, 5);
        w.create();
        w.add(std::string_view("first-A"), "dup.txt");
        w.add(std::string_view("A"), "onlyA.txt");
        w.addEncrypted(std::string_view("secret-A"), "enc.txt");
        w.add(std::string_view(""), "tomb.bin"); // compressed empty -> decompressedSize 0
        w.add(std::string_view("A-late"), "onlyA.txt"); // duplicate within the same input: first wins
        w.finish();
    }
    {
        pak::PakWriter w(pakB, 5);
        w.create();
        w.add(std::string_view("second-B"), "\\dup.txt");
        w.add(std::string_view("B"), "onlyB.txt");
        w.addEncrypted(std::string_view("secret-B"), "encB.txt");
        w.finish();
    }

    // resolveInputs: directory -> only *.pak files (case-insensitive), sorted
    {
        const std::filesystem::path listDir = dir / "listdir";
        std::filesystem::create_directories(listDir);
        writeBytesFile(listDir / "b.PAK", bytesOf("x"));
        writeBytesFile(listDir / "a.pak", bytesOf("x"));
        writeBytesFile(listDir / "notes.txt", bytesOf("x"));
        writeBytesFile(listDir / "c.pak.bak", bytesOf("x"));
        const auto list = pak::resolveInputs(listDir);
        CHECK_EQ(list.size(), 2u);
        if (list.size() == 2) {
            CHECK_EQ(list[0].filename().string(), std::string("a.pak"));
            CHECK_EQ(list[1].filename().string(), std::string("b.PAK"));
        }
        const auto single = pak::resolveInputs(pakA);
        CHECK_EQ(single.size(), 1u);
    }

    // --- repack plain (strip) at level 5 ---
    const auto inSizeA = static_cast<std::uint64_t>(std::filesystem::file_size(pakA));
    const auto inSizeB = static_cast<std::uint64_t>(std::filesystem::file_size(pakB));
    const std::filesystem::path repacked = dir / "repacked.pak";
    const pak::Stats st = pak::repack({pakA, pakB}, repacked, 5, false);
    CHECK_EQ(st.files, 6u); // A: dup, onlyA, enc, tomb; B: onlyB, encB (dups skipped)
    CHECK_EQ(st.encryptedStripped, 2u);
    CHECK_EQ(st.encryptedOutput, 0u);
    CHECK_EQ(st.inputBytes, inSizeA + inSizeB);
    CHECK_EQ(st.decompressedBytes, static_cast<std::uint64_t>(7 + 1 + 8 + 0 + 1 + 8));
    CHECK_EQ(st.outputBytes, static_cast<std::uint64_t>(std::filesystem::file_size(repacked)));
    CHECK(st.toString().find("encryptedStripped=2") != std::string::npos);

    const std::vector<std::string> expectedPaths = {"dup.txt", "onlyA.txt", "enc.txt", "tomb.bin", "onlyB.txt", "encB.txt"};
    const std::vector<std::string> expectedContent = {"first-A", "A", "secret-A", "", "B", "secret-B"};
    {
        const pak::PakFile p = pak::PakFile::open(repacked);
        CHECK_EQ(p.fileCount(), 6u);
        for (std::size_t i = 0; i < 6 && i < p.fileCount(); ++i) {
            CHECK_EQ(p.entries()[i].fullPath, expectedPaths[i]);
            CHECK_EQ(stringOf(p.readSubfile(p.entries()[i])), expectedContent[i]);
            CHECK(!p.isEncrypted(p.entries()[i]));
            CHECK_EQ(p.entries()[i].compressedSize, p.entries()[i].diskSize);
            if (expectedContent[i].empty()) {
                CHECK(p.entries()[i].isTombstone());
                CHECK_EQ(p.entries()[i].decompressedSize, 0u);
                CHECK(p.entries()[i].diskSize > 0u && p.entries()[i].diskSize <= 16u); // small zlib stream of empty data
            }
        }
    }

    // --- repack encrypted with an alternate key ---
    const std::filesystem::path encOut = dir / "repacked_enc.pak";
    const pak::Stats encSt = pak::repack({pakA, pakB}, encOut, 5, true, 0x89CF9131u);
    CHECK_EQ(encSt.files, 6u);
    CHECK_EQ(encSt.encryptedStripped, 2u);
    CHECK_EQ(encSt.encryptedOutput, 6u);
    {
        const pak::PakFile p = pak::PakFile::open(encOut);
        const auto altHeader = pak::ewaf::makeHeader(0x89CF9131u);
        CHECK_EQ(p.fileCount(), 6u);
        for (std::size_t i = 0; i < 6 && i < p.fileCount(); ++i) {
            const pak::Entry& e = p.entries()[i];
            CHECK_EQ(e.fullPath, expectedPaths[i]);
            CHECK(p.isEncrypted(e));
            const auto raw = p.readRawData(e);
            CHECK(raw.size() >= 32 && raw.size() % 16 == 0);
            CHECK(std::memcmp(raw.data(), altHeader.data(), 16) == 0);
            CHECK_EQ(stringOf(p.readSubfile(e)), expectedContent[i]);
            CHECK_EQ(e.decompressedSize, static_cast<std::uint64_t>(expectedContent[i].size()));
        }
    }

    // --- stripEncryption (always level 12, no encryption) ---
    const std::filesystem::path stripped = dir / "stripped.pak";
    const pak::Stats stripSt = pak::stripEncryption({encOut}, stripped);
    CHECK_EQ(stripSt.files, 6u);
    CHECK_EQ(stripSt.encryptedStripped, 6u);
    CHECK_EQ(stripSt.encryptedOutput, 0u);
    {
        const pak::PakFile p = pak::PakFile::open(stripped);
        CHECK_EQ(p.fileCount(), 6u);
        for (std::size_t i = 0; i < 6 && i < p.fileCount(); ++i) {
            CHECK(!p.isEncrypted(p.entries()[i]));
            CHECK_EQ(stringOf(p.readSubfile(p.entries()[i])), expectedContent[i]);
        }
    }

    // --- Output must differ from every input ---
    const auto sizeBefore = std::filesystem::file_size(pakA);
    CHECK_THROWS_PAK(pak::repack({pakA}, pakA, 5, false));
    CHECK_EQ(std::filesystem::file_size(pakA), sizeBefore);
    CHECK_EQ(stringOf(pak::PakFile::open(pakA).readSubfile(0)), std::string("first-A"));

    // --- Corrupt input aborts repack with PakError ---
    {
        const std::filesystem::path corrupt = dir / "corrupt.pak";
        const std::vector<std::uint8_t> bad = bytesOf("not a pak file at all..............................................................");
        writeBytesFile(corrupt, bad);
        CHECK_THROWS_PAK(pak::repack({corrupt}, dir / "out_from_corrupt.pak", 5, false));
    }

    // --- Library CLI functions ---
    {
        const std::filesystem::path cliPak = dir / "cli.pak";
        const std::filesystem::path cliEnc = dir / "cli_enc.pak";
        const std::filesystem::path cliStrip = dir / "cli_strip.pak";
        std::ostringstream out;
        std::ostringstream err;
        CHECK_EQ(pak::runCli({"help"}, out, err), 0);
        CHECK(out.str().find("strip-enc") != std::string::npos);

        out.str("");
        err.str("");
        CHECK_EQ(pak::runCli({"pack", "-l", "3", pak::pathToUtf8(kWork / "packtest" / "myfolder"), pak::pathToUtf8(cliPak)}, out, err), 0);
        CHECK(out.str().find("Packed") != std::string::npos);
        CHECK(err.str().empty());

        out.str("");
        err.str("");
        CHECK_EQ(pak::runCli({"repack", "-e", "-l", "3", pak::pathToUtf8(cliPak), pak::pathToUtf8(cliEnc)}, out, err), 0);
        CHECK(out.str().find("Repacked 1 input(s)") != std::string::npos);

        out.str("");
        err.str("");
        CHECK_EQ(pak::runCli({"strip-enc", pak::pathToUtf8(cliEnc), pak::pathToUtf8(cliStrip)}, out, err), 0);
        CHECK(out.str().find("encryptedStripped=5") != std::string::npos);

        const pak::PakFile orig = pak::PakFile::open(cliPak);
        const pak::PakFile finalPak = pak::PakFile::open(cliStrip);
        CHECK_EQ(orig.fileCount(), 5u);
        CHECK_EQ(finalPak.fileCount(), 5u);
        for (const pak::Entry& e : orig.entries()) {
            const pak::Entry* f = finalPak.find(e.fullPath);
            CHECK(f != nullptr);
            if (f != nullptr) {
                CHECK(!finalPak.isEncrypted(*f));
                CHECK(finalPak.readSubfile(*f) == orig.readSubfile(e));
            }
        }

        // find (file-name substring; no -r regex)
        out.str("");
        err.str("");
        CHECK_EQ(pak::runCli({"find", "repeat", pak::pathToUtf8(cliPak)}, out, err), 0);
        CHECK(out.str().find("Found 1 files") != std::string::npos);
        CHECK(out.str().find("repeat.txt") != std::string::npos);
        out.str("");
        CHECK_EQ(pak::runCli({"find", "-r", "^(hello|empty)\\.", pak::pathToUtf8(cliPak)}, out, err), 0);
        CHECK(out.str().find("Found 2 files") != std::string::npos);
        CHECK_EQ(pak::runCli({"find", "-r", "[", pak::pathToUtf8(cliPak)}, out, err), 1); // invalid regex
        CHECK(pak::runCli({"find", "repeat", pak::pathToUtf8(cliPak)}, out, err) == 0);

        // findEntries helper
        const auto hits = pak::findEntries(orig, "pattern");
        CHECK_EQ(hits.size(), 1u);
        if (!hits.empty()) CHECK_EQ(orig.entry(hits[0]).fullPath, std::string("myfolder\\sub\\pattern.bin"));
        CHECK_EQ(pak::findEntries(orig, "MYFOLDER", false, true).size(), 0u); // case-sensitive, full path

        // dump with a filter
        const std::filesystem::path filteredDir = dir / "filtered_dump";
        out.str("");
        err.str("");
        CHECK_EQ(pak::runCli({"dump", "-f", "hello", pak::pathToUtf8(cliPak), pak::pathToUtf8(filteredDir)}, out, err), 0);
        CHECK(out.str().find("Dumped 1/5 files") != std::string::npos);
        CHECK(std::filesystem::exists(filteredDir / "myfolder" / "hello.txt"));
        CHECK(!std::filesystem::exists(filteredDir / "myfolder" / "empty.bin"));

        // DumpOptions filter directly
        const std::filesystem::path patternDir = dir / "pattern_dump";
        pak::DumpOptions opts;
        opts.filter = pak::makeEntryFilter("pattern", false, true);
        const pak::DumpStats pds = pak::dumpPak(orig, patternDir, opts);
        CHECK_EQ(pds.total, 5u);
        CHECK_EQ(pds.written, 1u);
        CHECK_EQ(pds.skippedTombstone, 1u); // empty.bin is checked before the filter
        CHECK_EQ(pds.skippedFiltered, 3u);
        CHECK(std::filesystem::exists(patternDir / "myfolder" / "sub" / "pattern.bin"));

        // unknown command / usage errors
        CHECK_EQ(pak::runCli({"bogus"}, out, err), 1);
        CHECK_EQ(pak::runCli({"pack"}, out, err), 1);
        CHECK_EQ(pak::runCli({"pack", "-l", "notanumber", "a", "b"}, out, err), 1);
    }

    std::cout << "  repack: " << st.toString() << "\n";
    std::cout << "  first-wins duplicates, encrypt/strip toggles, CLI helpers OK\n";
}

// ------------------------------------------------------------------------------------------------
// 7. Real client PAKs (Resource00..31)
// ------------------------------------------------------------------------------------------------
const std::size_t kExpectedRawCounts[32] = {27640, 15699, 6796, 4669, 44254, 538,  370,  13792, 14514, 19104, 21834,
                                            20974, 10167, 2729, 3199,  2786, 1232, 4217, 6537,  9022,  13377, 10038,
                                            5199,  8207,  6314, 6342, 7397,  8074, 5469, 5315,  5345,  2601};
const std::size_t kExpectedUniqueCounts[32] = {27640, 15699, 6796, 4669, 44177, 538,  370,  13792, 14513, 19104, 21834,
                                               20974, 10167, 2728, 3199,  2786, 1232, 4217, 6537,  9022,  13377, 10038,
                                               5198,  8207,  6313, 6342, 7397,  8073, 5469, 5314,  5339,  2585};
const std::size_t kExpectedTotalRaw = 313751;
const std::size_t kExpectedTotalUnique = 313646;
const std::size_t kExpectedEncryptedUnique = 52955;
const std::size_t kExpectedTombstonesUnique = 201;

void testRealPaks(bool fullScan) {
    section("Real client PAKs L:\\DragonNest\\Resource00.pak .. Resource31.pak");
    std::vector<std::filesystem::path> paths;
    for (int i = 0; i < 32; ++i) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Resource%02d.pak", i);
        paths.push_back(kResourceDir / buf);
    }
    for (const auto& p : paths) {
        if (!std::filesystem::exists(p)) {
            std::cout << "  [SKIP] real PAK tests: missing " << pak::pathToUtf8(p) << "\n";
            return;
        }
    }

    const MemInfo memBefore = currentMem();
    const auto t0 = Clock::now();
    std::vector<pak::PakFile> paks = pak::loadPaks(paths); // parallel index load
    const long long loadMs = msSince(t0);
    const MemInfo memAfterLoad = currentMem();
    std::cout << "  loadPaks(32) = " << loadMs << " ms; index memory: working set " << memAfterLoad.workingSetMB
              << " MB, private " << memAfterLoad.privateMB << " MB (before: " << memBefore.workingSetMB << " MB)\n";

    CHECK_EQ(paks.size(), 32u);
    std::size_t totalRaw = 0;
    std::size_t totalUnique = 0;
    std::size_t perPakMismatch = 0;
    for (std::size_t i = 0; i < paks.size() && i < 32; ++i) {
        const pak::PakFile& p = paks[i];
        CHECK_EQ(p.header().version, 11);
        CHECK_EQ(p.header().magic, std::string(pak::PAK_MAGIC));
        CHECK_EQ(p.header().fileCount, p.fileCount());
        if (p.fileCount() != kExpectedRawCounts[i]) ++perPakMismatch;
        if (p.uniqueFileCount() != kExpectedUniqueCounts[i]) ++perPakMismatch;
        totalRaw += p.fileCount();
        totalUnique += p.uniqueFileCount();
        // The index table sits at the very end of every client PAK.
        const std::uint64_t fileSize = std::filesystem::file_size(paths[i]);
        CHECK_EQ(static_cast<std::uint64_t>(p.header().indexOffset) + p.fileCount() * pak::INDEX_ENTRY_SIZE, fileSize);
    }
    CHECK_EQ(perPakMismatch, 0u);
    CHECK_EQ(totalRaw, kExpectedTotalRaw);
    CHECK_EQ(totalUnique, kExpectedTotalUnique);
    std::cout << "  entries: raw index records = " << totalRaw << ", unique per PAK (getNumFiles convention) = "
              << totalUnique << "\n";

    // --- Known entries ---
    {
        // Resource10: resource\sharedeffect\dnshaders.dat (17,691,380 bytes, EwAF256, compressedSize > diskSize)
        const pak::PakFile& r10 = paks[10];
        const pak::Entry* e = r10.find("resource\\sharedeffect\\dnshaders.dat");
        CHECK(e != nullptr);
        if (e != nullptr) {
            CHECK(e->isTombstone() == false);
            CHECK_EQ(e->diskSize, 3181488u);
            CHECK_EQ(e->compressedSize, 3261479u);
            CHECK(e->compressedSize > e->diskSize); // real-world case: compressedSize lies, diskSize is exact
            CHECK_EQ(e->decompressedSize, 17691380u);
            CHECK_EQ(e->diskOffset, 293244216u);
            CHECK_EQ(e->unknown, 0);
            CHECK(r10.isEncrypted(*e));
            const auto raw = r10.readRawData(*e);
            CHECK_EQ(raw.size(), 3181488u);
            const auto header = pak::ewaf::makeHeader(pak::ewaf::DEFAULT_KEY_ID);
            CHECK(std::memcmp(raw.data(), header.data(), 16) == 0); // keyId 0x9BA1A303
            const auto data = r10.readSubfile(*e);
            CHECK_EQ(data.size(), 17691380u);
            CHECK(std::memcmp(data.data(), "SHD0", 4) == 0); // DnShaders.dat SHD0 shader pack
        }

        // Resource08: plain (unencrypted) DNT table
        const pak::PakFile& r8 = paks[8];
        const pak::Entry* dnt = r8.find("resource\\ext\\accounteffecttable.dnt");
        CHECK(dnt != nullptr);
        if (dnt != nullptr) {
            CHECK_EQ(dnt->decompressedSize, 560u);
            CHECK(!r8.isEncrypted(*dnt));
            CHECK_EQ(r8.readSubfile(*dnt).size(), 560u);
        }

        // Resource00: effective zero-length tombstone
        const pak::PakFile& r0 = paks[0];
        const pak::Entry* tomb = r0.find("resource\\ext\\setstringidtable.dnt");
        CHECK(tomb != nullptr);
        if (tomb != nullptr) {
            CHECK(tomb->isTombstone());
            CHECK_EQ(tomb->diskSize, 0u);
            CHECK_EQ(tomb->decompressedSize, 0u);
            CHECK(r0.readSubfile(*tomb).empty());
        }

        // Resource04: duplicate path where a trailing tombstone supersedes the live record
        const pak::PakFile& r4 = paks[4];
        const pak::Entry* dup = r4.find("resource\\script\\talk_quest\\sq_904_worldcup_2010.xml");
        CHECK(dup != nullptr);
        if (dup != nullptr) {
            CHECK(dup->isTombstone()); // last record wins
            CHECK(r4.readSubfile(*dup).empty());
        }
        const auto allDup = r4.findAll("sq_904_worldcup_2010.xml", false, true);
        CHECK_EQ(allDup.size(), 2u);
        if (allDup.size() == 2) {
            const pak::Entry& live = r4.entry(allDup[0]);
            CHECK(!live.isTombstone());
            CHECK_EQ(live.decompressedSize, 7997u);
            CHECK_EQ(live.diskOffset, 244355335u);
            const auto data = r4.readSubfile(live);
            CHECK_EQ(data.size(), 7997u);
        }
        CHECK_EQ(r4.fileCount(), 44254u);
        CHECK_EQ(r4.uniqueFileCount(), 44177u);

        // Resource10 first entry sanity (plain zlib or EwAF256 handled transparently)
        const pak::Entry& first10 = paks[10].entry(0);
        CHECK_EQ(first10.fullPath, std::string("resource\\char\\player\\lencea\\parts\\le_elecmusic_d_boots_m.act"));
        CHECK_EQ(first10.decompressedSize, 8858u);
        CHECK_EQ(paks[10].readSubfile(first10).size(), 8858u);
    }

    // --- Effective (last-wins) encrypted + tombstone counts per PAK ---
    // Expected values from the reference (PakFile.getEntryMap() + PakFile.isEncrypted) on the
    // same files; sums are 52,955 encrypted and 201 tombstones across 313,646 unique entries.
    {
        static const std::size_t kExpectedEncrypted[32] = {918,  802,  5,    27,   3174, 57,   34,   165,  406,  439,  502,
                                                           363,  216,  80,   65,   58,   0,    10,   24,   126,  278,  844,
                                                           199,  632,  3012, 6342, 7397, 8073, 5469, 5314, 5339, 2585};
        static const std::size_t kExpectedTombs[32] = {1, 1, 0, 0, 126, 0, 0, 0, 3, 0, 1, 9, 0, 1, 0, 1,
                                                       0, 0, 0, 0, 11,  6, 1, 4, 3, 1, 2, 0, 5, 1, 17, 7};
        std::size_t encSum = 0;
        for (std::size_t v : kExpectedEncrypted) encSum += v;
        std::size_t tombSum = 0;
        for (std::size_t v : kExpectedTombs) tombSum += v;
        CHECK_EQ(encSum, kExpectedEncryptedUnique);
        CHECK_EQ(tombSum, kExpectedTombstonesUnique);

        // Fast mode: verify a representative subset of PAKs via the batched 64 KiB block scan.
        // Resource02 (tiny), 05/06/16 (small), 10 (21k entries, 502 encrypted), 31 (all encrypted).
        const std::size_t subset[] = {2, 5, 6, 10, 16, 31};
        for (std::size_t pi : subset) {
            const pak::PakFile& p = paks[pi];
            const std::vector<std::uint8_t> flags = p.encryptionFlags();
            CHECK_EQ(flags.size(), p.fileCount());
            const auto eff = p.effectiveEntryIndices();
            std::size_t enc = 0;
            std::size_t tomb = 0;
            std::size_t mismatches = 0;
            std::size_t singleReads = 0;
            for (std::size_t k = 0; k < eff.size(); ++k) {
                const std::size_t idx = eff[k];
                const pak::Entry& e = p.entry(idx);
                const bool flag = flags[idx] != 0;
                if (e.isTombstone()) ++tomb;
                if (flag) ++enc;
                // Cross-check a spread of entries (and every effective entry of the small PAKs) against isEncrypted()
                if (p.fileCount() <= 2000 || k % 257 == 0) {
                    ++singleReads;
                    if (p.isEncrypted(e) != flag) ++mismatches;
                }
            }
            CHECK_EQ(enc, kExpectedEncrypted[pi]);
            CHECK_EQ(tomb, kExpectedTombs[pi]);
            CHECK_EQ(mismatches, 0u);
            CHECK(singleReads > 0u);
        }
        std::cout << "  encryptionFlags() cross-checked on Resource02,05,06,10,16,31: encrypted per PAK = 5, 57, 34, 502, 0, 2585"
                  << " (matches baseline for those PAKs)\n";

        // Optional full 32-PAK scan (--full-scan or --full): validates the 52,955 encrypted / 201
        // tombstones totals. On this machine it reads ~5.6 GiB of 64 KiB blocks when cold (~40-80 s)
        // and only a few seconds when the PAK data is in the OS cache.
        if (fullScan) {
            std::atomic<std::size_t> next{0};
            std::atomic<std::uint64_t> encrypted{0};
            std::atomic<std::uint64_t> tombstones{0};
            std::atomic<std::uint64_t> count{0};
            std::atomic<std::uint64_t> flagMismatch{0};
            const unsigned nThreads = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
            const auto ts = Clock::now();
            auto worker = [&]() {
                std::uint64_t enc = 0;
                std::uint64_t tomb = 0;
                std::uint64_t cnt = 0;
                std::uint64_t mismatches = 0;
                for (;;) {
                    const std::size_t i = next.fetch_add(1);
                    if (i >= paks.size()) break;
                    const pak::PakFile& p = paks[i];
                    const std::vector<std::uint8_t> flags = p.encryptionFlags();
                    if (flags.size() != p.fileCount()) {
                        ++mismatches;
                        continue;
                    }
                    for (std::size_t idx : p.effectiveEntryIndices()) {
                        const pak::Entry& e = p.entry(idx);
                        ++cnt;
                        if (e.isTombstone()) ++tomb;
                        if (flags[idx] != 0) ++enc;
                        if (p.isEncrypted(e) != (flags[idx] != 0)) ++mismatches;
                    }
                }
                encrypted += enc;
                tombstones += tomb;
                count += cnt;
                flagMismatch += mismatches;
            };
            std::vector<std::thread> threads;
            for (unsigned t = 0; t < nThreads; ++t) threads.emplace_back(worker);
            for (auto& t : threads) t.join();
            const long long scanMs = msSince(ts);
            std::cout << "  [full-scan] effective entries: " << count.load() << ", encrypted: " << encrypted.load()
                      << ", tombstones: " << tombstones.load() << " (batched encryptionFlags scan " << scanMs
                      << " ms, " << nThreads << " threads)\n";
            CHECK_EQ(count.load(), static_cast<std::uint64_t>(kExpectedTotalUnique));
            CHECK_EQ(encrypted.load(), static_cast<std::uint64_t>(kExpectedEncryptedUnique));
            CHECK_EQ(tombstones.load(), static_cast<std::uint64_t>(kExpectedTombstonesUnique));
            CHECK_EQ(flagMismatch.load(), 0ull);
        } else {
            std::cout << "  (full 32-PAK encrypted count 52,955 skipped; run with --full-scan or --full to enable)\n";
        }
    }

    // --- Read/decrypt/decompress a sample of encrypted entries from Resource31 (all encrypted) ---
    {
        const pak::PakFile& r31 = paks[31];
        CHECK_EQ(r31.uniqueFileCount(), 2585u);
        std::size_t sampled = 0;
        std::uint64_t bytes = 0;
        std::vector<std::uint8_t> buf;
        int badHeader = 0;
        int badSize = 0;
        for (std::size_t idx : r31.effectiveEntryIndices()) {
            const pak::Entry& e = r31.entry(idx);
            if (e.isTombstone()) continue;
            if (!r31.isEncrypted(e)) ++badHeader;
            if (e.decompressedSize > (512u * 1024u)) continue; // keep the sample small
            r31.readSubfile(e, buf);
            if (buf.size() != e.decompressedSize) ++badSize;
            bytes += buf.size();
            if (++sampled >= 8) break;
        }
        CHECK_EQ(sampled, 8u);
        CHECK_EQ(badHeader, 0);
        CHECK_EQ(badSize, 0);
        CHECK(bytes > 0);
        std::cout << "  Resource31 sample: " << sampled << " encrypted entries decrypted+inflated (" << bytes
                  << " bytes)\n";
    }

    // --- Streaming sanity: read a spread of entries with a reused buffer; memory stays bounded ---
    {
        const auto ts = Clock::now();
        std::vector<std::uint8_t> buf;
        std::size_t readCount = 0;
        std::uint64_t readBytes = 0;
        for (std::size_t pi = 0; pi < paks.size(); ++pi) {
            const pak::PakFile& p = paks[pi];
            const auto eff = p.effectiveEntryIndices();
            const std::size_t step = std::max<std::size_t>(1, eff.size() / 8);
            for (std::size_t k = 0; k < eff.size() && k < step * 8; k += step) {
                const pak::Entry& e = p.entry(eff[k]);
                if (e.isTombstone()) continue;
                if (e.decompressedSize > (4u * 1024u * 1024u)) continue;
                p.readSubfile(e, buf);
                CHECK_EQ(buf.size(), static_cast<std::size_t>(e.decompressedSize));
                readBytes += buf.size();
                ++readCount;
            }
        }
        const long long readMs = msSince(ts);
        const MemInfo memAfterReads = currentMem();
        std::cout << "  streaming sample: " << readCount << " entries, " << readBytes << " bytes in " << readMs
                  << " ms; memory now working set " << memAfterReads.workingSetMB << " MB, private "
                  << memAfterReads.privateMB << " MB\n";
        CHECK(readCount >= 100u);
#ifdef _WIN32
        CHECK(memAfterLoad.workingSetMB < 512.0);
        CHECK(memAfterReads.workingSetMB < 512.0);
        CHECK(memAfterReads.privateMB < 512.0);
#endif
        CHECK(loadMs < 5000); // 32 index loads in parallel; measured ~400 ms cold
    }
    std::cout << "  real PAK counts, known entries, encrypted scan, tombstones and lookups OK\n";
}

// ------------------------------------------------------------------------------------------------
// 8. Patch00001004.pak: decrypt/decompress, dump -> pack roundtrip, strip/re-encrypt
// ------------------------------------------------------------------------------------------------
struct ContentHash {
    std::uint64_t hash = 1469598103934665603ull;
    std::uint64_t size = 0;
    void add(const std::uint8_t* data, std::size_t len) {
        for (std::size_t i = 0; i < len; ++i) {
            hash ^= data[i];
            hash *= 1099511628211ull;
        }
        size += len;
    }
};

void testPatchPak(bool fullLevel12) {
    section("Patch00001004.pak: full decrypt/decompress, dump->pack, strip / re-encrypt");
    if (!std::filesystem::exists(kPatchPak)) {
        std::cout << "  [SKIP] patch PAK test: missing " << pak::pathToUtf8(kPatchPak) << "\n";
        return;
    }

    const pak::PakFile patch = pak::PakFile::open(kPatchPak);
    CHECK_EQ(patch.fileCount(), 895u);
    CHECK_EQ(patch.uniqueFileCount(), 895u);
    CHECK_EQ(patch.header().indexOffset + 895u * pak::INDEX_ENTRY_SIZE,
             static_cast<std::uint64_t>(std::filesystem::file_size(kPatchPak)));

    // --- Known encrypted entries ---
    std::size_t encCount = 0;
    std::size_t tombCount = 0;
    for (const pak::Entry& e : patch.entries()) {
        if (e.isTombstone()) ++tombCount;
        if (patch.isEncrypted(e)) ++encCount;
    }
    CHECK_EQ(encCount, 894u);
    CHECK_EQ(tombCount, 0u);

    const pak::Entry* trigger = patch.find("\\mapdata\\grid\\130_1a\\0_0\\trigger.ini");
    CHECK(trigger != nullptr);
    if (trigger != nullptr) {
        CHECK_EQ(trigger->diskSize, 20256u);
        CHECK_EQ(trigger->decompressedSize, 241800u);
        CHECK_EQ(trigger->compressedSize, 20256u);
        CHECK_EQ(trigger->diskOffset, 9229385u);
        CHECK(patch.isEncrypted(*trigger));
        const auto raw = patch.readRawData(*trigger);
        CHECK_EQ(raw.size(), 20256u);
        CHECK(std::memcmp(raw.data(), pak::ewaf::makeHeader(0x89CF9131u).data(), 16) == 0); // keyId 0x89CF9131
        std::array<std::uint8_t, 16> hdr{};
        pak::Aes256 master(pak::ewaf::findKey(pak::ewaf::MASTER_KEY_ID)->key.data());
        master.decryptBlock(raw.data(), hdr.data());
        std::uint32_t keyId = 0;
        CHECK(pak::ewaf::parseHeader(hdr.data(), keyId));
        CHECK_EQ(keyId, 0x89CF9131u);
        const auto data = patch.readSubfile(*trigger);
        CHECK_EQ(data.size(), 241800u);
        CHECK(stringOf(data).find("Initialize") != std::string::npos);
    }

    // --- The 8 tiny single-block (rawSize == 32) sectorsize.ini entries (no PKCS#7 unpad path) ---
    std::size_t sectorsizeCount = 0;
    std::size_t sectorsize32 = 0;
    for (const pak::Entry& e : patch.entries()) {
        if (e.fileName() == "sectorsize.ini") {
            ++sectorsizeCount;
            if (e.diskSize == 32) {
                ++sectorsize32;
                CHECK(patch.isEncrypted(e));
                const auto data = patch.readSubfile(e);
                CHECK_EQ(data.size(), static_cast<std::size_t>(e.decompressedSize));
                CHECK_EQ(data.size(), 8u);
            }
        }
    }
    std::cout << "  sectorsize.ini entries: " << sectorsizeCount << " (rawSize==32: " << sectorsize32 << ")\n";
    CHECK_EQ(sectorsizeCount, 8u);
    CHECK_EQ(sectorsize32, 8u);

    // --- Full decrypt + inflate of every entry, hashing contents (reused buffers) ---
    std::vector<std::uint64_t> patchHashes(895);
    std::uint64_t totalDecompressed = 0;
    {
        const auto ts = Clock::now();
        std::vector<std::uint8_t> buf;
        for (std::size_t i = 0; i < patch.fileCount(); ++i) {
            const pak::Entry& e = patch.entry(i);
            patch.readSubfile(e, buf);
            CHECK_EQ(buf.size(), static_cast<std::size_t>(e.decompressedSize));
            ContentHash h;
            h.add(buf.data(), buf.size());
            patchHashes[i] = h.hash;
            totalDecompressed += buf.size();
        }
        std::cout << "  all " << patch.fileCount() << " entries decrypt+inflate: " << totalDecompressed << " bytes in "
                  << msSince(ts) << " ms\n";
    }
    CHECK_EQ(totalDecompressed, 424993825ull);

    auto comparePakToPatch = [&](const pak::PakFile& p, const std::string& pathPrefix, bool requireEncrypted,
                                 std::uint32_t expectedKeyId) -> std::size_t {
        std::size_t mismatches = 0;
        const auto expectHeader = pak::ewaf::makeHeader(expectedKeyId);
        std::vector<std::uint8_t> buf;
        for (const pak::Entry& e : p.entries()) {
            std::string logical = e.fullPath;
            const std::string prefix = pathPrefix + "\\";
            if (!pathPrefix.empty() && logical.rfind(prefix, 0) == 0) {
                logical = logical.substr(prefix.size());
            }
            const pak::Entry* orig = patch.find(logical);
            if (orig == nullptr) {
                ++mismatches;
                continue;
            }
            const std::size_t oi = static_cast<std::size_t>(orig - patch.entries().data());
            p.readSubfile(e, buf);
            ContentHash h;
            h.add(buf.data(), buf.size());
            if (h.hash != patchHashes[oi] || buf.size() != orig->decompressedSize) ++mismatches;
            if (requireEncrypted) {
                const auto raw = p.readRawData(e);
                if (raw.size() < 32 || raw.size() % 16 != 0 || std::memcmp(raw.data(), expectHeader.data(), 16) != 0) {
                    ++mismatches;
                }
            } else if (p.isEncrypted(e)) {
                ++mismatches;
            }
            if (static_cast<std::uint64_t>(buf.size()) != 0 && buf.size() != static_cast<std::size_t>(orig->decompressedSize)) {
                ++mismatches;
            }
        }
        return mismatches;
    };

    auto containsSequence = [](const std::vector<std::uint8_t>& hay, const std::uint8_t* needle, std::size_t n) {
        if (n == 0 || hay.size() < n) return false;
        return std::search(hay.begin(), hay.end(), needle, needle + n) != hay.end();
    };

    // --- (a) Full-patch strip / re-encrypt at level 6 (fast) ---
    const std::filesystem::path stripped6 = kWork / "patch_stripped_l6.pak";
    std::uint64_t stripped6Size = 0;
    {
        const auto ts = Clock::now();
        const pak::Stats st = pak::repack({kPatchPak}, stripped6, 6, false);
        std::cout << "  repack -l 6 (strip): " << st.toString() << " in " << msSince(ts) << " ms\n";
        CHECK_EQ(st.files, 895u);
        CHECK_EQ(st.encryptedStripped, 894u);
        CHECK_EQ(st.encryptedOutput, 0u);
        CHECK_EQ(st.inputBytes, 64431021ull);
        CHECK_EQ(st.decompressedBytes, 424993825ull);
        CHECK_EQ(st.outputBytes, static_cast<std::uint64_t>(std::filesystem::file_size(stripped6)));
        CHECK(st.outputBytes < st.inputBytes);
        stripped6Size = st.outputBytes;

        const pak::PakFile sp = pak::PakFile::open(stripped6);
        CHECK_EQ(sp.fileCount(), 895u);
        CHECK_EQ(comparePakToPatch(sp, "", false, 0), 0u);
        // No EwAF256 headers anywhere in the stripped output (constant header byte patterns)
        const auto rawFile = pak::readFileBytes(stripped6);
        const auto defHdr = pak::ewaf::makeHeader(pak::ewaf::DEFAULT_KEY_ID);
        const auto trgHdr = pak::ewaf::makeHeader(0x89CF9131u);
        CHECK(!containsSequence(rawFile, defHdr.data(), 16));
        CHECK(!containsSequence(rawFile, trgHdr.data(), 16));
        std::size_t encEntries = 0;
        for (const pak::Entry& e : sp.entries()) {
            if (sp.isEncrypted(e)) ++encEntries;
        }
        CHECK_EQ(encEntries, 0u);
    }

    const std::filesystem::path reenc6 = kWork / "patch_reenc_l6.pak";
    {
        const auto ts = Clock::now();
        const pak::Stats st = pak::repack({stripped6}, reenc6, 6, true);
        std::cout << "  repack -e -l 6 (re-encrypt): " << st.toString() << " in " << msSince(ts) << " ms\n";
        CHECK_EQ(st.files, 895u);
        CHECK_EQ(st.encryptedStripped, 0u);
        CHECK_EQ(st.encryptedOutput, 895u);
        CHECK_EQ(st.inputBytes, stripped6Size);
        CHECK_EQ(st.decompressedBytes, 424993825ull);
        CHECK_EQ(st.outputBytes, static_cast<std::uint64_t>(std::filesystem::file_size(reenc6)));
        // 16-byte header + PKCS#7 padding for each of the 895 entries on top of the compressed data
        CHECK(st.outputBytes > stripped6Size + 895u * 16u);

        const pak::PakFile rp = pak::PakFile::open(reenc6);
        CHECK_EQ(rp.fileCount(), 895u);
        CHECK_EQ(comparePakToPatch(rp, "", true, pak::ewaf::DEFAULT_KEY_ID), 0u);
    }

    // --- (b) dump -> packFolder roundtrip on the real patch data ---
    {
        const std::filesystem::path rtBase = kWork / "rt";
        const std::filesystem::path dumpDir = rtBase / "patch_dump";
        const auto ts = Clock::now();
        const pak::DumpStats ds = pak::dumpPak(patch, dumpDir);
        std::cout << "  dump: written=" << ds.written << "/" << ds.total << ", bytes=" << ds.bytes << ", tombstones="
                  << ds.skippedTombstone << " in " << msSince(ts) << " ms\n";
        CHECK_EQ(ds.total, 895u);
        CHECK_EQ(ds.written, 895u);
        CHECK_EQ(ds.skippedTombstone, 0u);
        CHECK_EQ(ds.bytes, 424993825ull);
        CHECK_EQ(std::filesystem::file_size(dumpDir / "mapdata" / "grid" / "130_1a" / "0_0" / "trigger.ini"), 241800u);

        const std::filesystem::path packedFromDump = kWork / "patch_packed_from_dump_l6.pak";
        const auto tp = Clock::now();
        const pak::Stats ps = pak::packFolder(dumpDir, packedFromDump, 6, false);
        std::cout << "  packFolder(dumped patch, l6): " << ps.toString() << " in " << msSince(tp) << " ms\n";
        CHECK_EQ(ps.files, 895u);
        CHECK_EQ(ps.encryptedOutput, 0u);
        CHECK_EQ(ps.inputBytes, 424993825ull);
        CHECK_EQ(ps.decompressedBytes, 424993825ull);
        CHECK_EQ(ps.outputBytes, static_cast<std::uint64_t>(std::filesystem::file_size(packedFromDump)));
        // Same entries + level as repack -l 6 -> deterministic identical compressed size
        CHECK_EQ(ps.outputBytes, stripped6Size);

        const pak::PakFile pp = pak::PakFile::open(packedFromDump);
        CHECK_EQ(pp.fileCount(), 895u);
        CHECK_EQ(comparePakToPatch(pp, "patch_dump", false, 0), 0u);
        // Selected folder name preserved as the PAK root for every entry
        std::size_t prefixed = 0;
        for (const pak::Entry& e : pp.entries()) {
            if (e.fullPath.rfind("patch_dump\\", 0) == 0) ++prefixed;
        }
        CHECK_EQ(prefixed, 895u);

        // Free ~425 MB of dumped files now; the remaining tests only need the PAKs.
        std::error_code ec;
        std::filesystem::remove_all(dumpDir, ec);
    }

    // --- (c) stripEncryption() (default level 12) + re-encrypt roundtrip on a small real subset PAK ---
    {
        const std::filesystem::path subset = kWork / "patch_subset_enc.pak";
        std::size_t subsetFiles = 0;
        std::uint64_t subsetBytes = 0;
        {
            pak::PakWriter w(subset, 6);
            w.create();
            std::vector<std::uint8_t> buf;
            for (const pak::Entry& e : patch.entries()) {
                if (e.isTombstone() || e.decompressedSize == 0 || e.decompressedSize > 32u * 1024u) continue;
                patch.readSubfile(e, buf);
                w.addEncrypted(buf.data(), buf.size(), e.fullPath, pak::ewaf::DEFAULT_KEY_ID);
                ++subsetFiles;
                subsetBytes += buf.size();
                if (subsetFiles >= 24) break;
            }
            w.finish();
        }
        CHECK_EQ(subsetFiles, 24u);
        const pak::PakFile sub = pak::PakFile::open(subset);
        CHECK_EQ(sub.fileCount(), 24u);
        std::size_t subEnc = 0;
        for (const pak::Entry& e : sub.entries()) {
            if (sub.isEncrypted(e)) ++subEnc;
        }
        CHECK_EQ(subEnc, 24u);

        const std::filesystem::path subStrip = kWork / "patch_subset_stripped.pak";
        const auto ts = Clock::now();
        const pak::Stats ss = pak::stripEncryption({subset}, subStrip);
        std::cout << "  stripEncryption(subset 24 real entries, l12): " << ss.toString() << " in " << msSince(ts) << " ms\n";
        CHECK_EQ(ss.files, 24u);
        CHECK_EQ(ss.encryptedStripped, 24u);
        CHECK_EQ(ss.encryptedOutput, 0u);
        CHECK_EQ(ss.decompressedBytes, subsetBytes);
        CHECK_EQ(ss.outputBytes, static_cast<std::uint64_t>(std::filesystem::file_size(subStrip)));
        CHECK(ss.outputBytes < ss.inputBytes); // small files shrink when the 16-byte header/padding goes away (level 12)

        const pak::PakFile stripped = pak::PakFile::open(subStrip);
        for (const pak::Entry& e : sub.entries()) {
            const pak::Entry* f = stripped.find(e.fullPath);
            CHECK(f != nullptr);
            if (f != nullptr) {
                CHECK(!stripped.isEncrypted(*f));
                CHECK(stripped.readSubfile(*f) == sub.readSubfile(e));
            }
        }

        const std::filesystem::path subReenc = kWork / "patch_subset_reenc.pak";
        const pak::Stats rs = pak::repack({subStrip}, subReenc, 12, true);
        CHECK_EQ(rs.files, 24u);
        CHECK_EQ(rs.encryptedOutput, 24u);
        CHECK_EQ(rs.encryptedStripped, 0u);
        CHECK_EQ(rs.decompressedBytes, subsetBytes);
        const pak::PakFile reenc = pak::PakFile::open(subReenc);
        const auto defHdr = pak::ewaf::makeHeader(pak::ewaf::DEFAULT_KEY_ID);
        for (const pak::Entry& e : sub.entries()) {
            const pak::Entry* f = reenc.find(e.fullPath);
            CHECK(f != nullptr);
            if (f != nullptr) {
                CHECK(reenc.isEncrypted(*f));
                CHECK(std::memcmp(reenc.readRawData(*f).data(), defHdr.data(), 16) == 0);
                CHECK(reenc.readSubfile(*f) == sub.readSubfile(e));
            }
        }
    }

    // --- (d) Optional heavy mode: strip-enc / re-encrypt the whole patch at level 12 ---
    if (fullLevel12) {
        const std::filesystem::path fullStrip = kWork / "patch_stripped_l12.pak";
        std::uint64_t fullStripSize = 0;
        {
            const auto ts = Clock::now();
            const pak::Stats st = pak::stripEncryption({kPatchPak}, fullStrip);
            std::cout << "  [full] strip-enc l12: " << st.toString() << " in " << msSince(ts) << " ms\n";
            CHECK_EQ(st.files, 895u);
            CHECK_EQ(st.encryptedStripped, 894u);
            CHECK_EQ(st.encryptedOutput, 0u);
            CHECK_EQ(st.inputBytes, 64431021ull);
            CHECK_EQ(st.decompressedBytes, 424993825ull);
            CHECK_EQ(st.outputBytes, static_cast<std::uint64_t>(std::filesystem::file_size(fullStrip)));
            CHECK_EQ(st.outputBytes, 52310687ull); // zlib-turbo level-12 baseline (~52.31 MB; libdeflate was 52420940)
            fullStripSize = st.outputBytes;
            const pak::PakFile sp = pak::PakFile::open(fullStrip);
            CHECK_EQ(comparePakToPatch(sp, "", false, 0), 0u);
        }
        const std::filesystem::path fullReenc = kWork / "patch_reenc_l12.pak";
        {
            const auto ts = Clock::now();
            const pak::Stats st = pak::repack({fullStrip}, fullReenc, 12, true);
            std::cout << "  [full] repack -e l12: " << st.toString() << " in " << msSince(ts) << " ms\n";
            CHECK_EQ(st.files, 895u);
            CHECK_EQ(st.encryptedStripped, 0u);
            CHECK_EQ(st.encryptedOutput, 895u);
            CHECK_EQ(st.decompressedBytes, 424993825ull);
            CHECK(st.outputBytes > fullStripSize + 895u * 16u);
            const pak::PakFile rp = pak::PakFile::open(fullReenc);
            CHECK_EQ(comparePakToPatch(rp, "", true, pak::ewaf::DEFAULT_KEY_ID), 0u);
        }
    } else {
        std::cout << "  (level-12 full-patch strip/re-encrypt skipped; run with --full to enable, ~4 min)\n";
    }
    std::cout << "  patch PAK tests OK\n";
}

} // namespace

// ------------------------------------------------------------------------------------------------
// main
// ------------------------------------------------------------------------------------------------
int main(int argc, char** argv) {
    bool fullLevel12 = false;
    bool fullScan = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--full") {
            fullLevel12 = true;
            fullScan = true;
        } else if (std::string_view(argv[i]) == "--full-scan") {
            fullScan = true;
        }
    }

    std::cout << "PAK core tests (C++20, zlib-turbo " << zlibVersion() << ")\n";
    std::error_code ec;
    std::filesystem::remove_all(kWork, ec);
    std::filesystem::create_directories(kWork, ec);
    if (ec) {
        std::cout << "Cannot create work directory " << kWork.string() << ": " << ec.message() << "\n";
        return 2;
    }

    const auto tStart = Clock::now();
    try {
        testAes256();
        testEwaf256();
        testZlibCodec();
        testSyntheticPak();
        testWriterAndPackFolder();
        testRepackSynthetic();
        testRealPaks(fullScan);
        testPatchPak(fullLevel12);
    } catch (const std::exception& ex) {
        ++gFailures;
        std::cout << "\n[FATAL] uncaught exception: " << ex.what() << "\n";
    }

    const long long totalMs = msSince(tStart);
    std::cout << "\n==================================================\n";
    std::cout << "checks: " << gChecks << ", failures: " << gFailures << ", elapsed: " << totalMs << " ms\n";
    if (gFailures == 0) {
        std::cout << "ALL TESTS PASSED\n";
        std::error_code cleanEc;
        std::filesystem::remove_all(kWork, cleanEc);
    } else {
        std::cout << "TESTS FAILED (work directory kept for inspection: " << pak::pathToUtf8(kWork) << ")\n";
    }
    return gFailures == 0 ? 0 : 1;
}
