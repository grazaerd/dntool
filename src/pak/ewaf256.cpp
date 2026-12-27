#include "ewaf256.hpp"

#include <cstring>
#include <string>

#include "aes256.hpp"
#include "pak_error.hpp"

namespace pak::ewaf {
namespace {

constexpr KeyEntry makeKey(std::uint32_t id, std::string_view ascii) {
    std::array<std::uint8_t, 32> key{};
    for (std::size_t i = 0; i < ascii.size() && i < key.size(); ++i) {
        key[i] = static_cast<std::uint8_t>(ascii[i]);
    }
    return KeyEntry{id, key, ascii};
}

// 41 keys: 31 ASCII chars + NUL, sorted by id.
constexpr std::array<KeyEntry, KEY_COUNT> KEYS = {{
    makeKey(0x8992FD01u, "fTD6kNYM6vECvYVc3pUutQJ9ZiPoKxQ"),
    makeKey(0x89A1C9D7u, "eliK3CK3t1QjpFiL1RU4jTi0TCBgVLV"),
    makeKey(0x89B1CF90u, "vMqD6ZWjOULFDrOQzFnBZIIuCoVXFrf"),
    makeKey(0x89C09CA0u, "i1hPdnApMOYCI93waNqDdEluFBhYM2A"),
    makeKey(0x89CF9131u, "M7KaljQDaJer1otikwySCfUs2u72sZQ"),
    makeKey(0x8F1E34F7u, "IfgVLjOTZvkd9zroi9mgwUX1A3xAgxb"),
    makeKey(0x8F2D9E9Eu, "Z4meRI9rjmRdtFrnz5toG1kE2pKI0gH"),
    makeKey(0x8F3C1D32u, "65qERsA4nlcQtoVdbVNHGMSPVCpMz0h"),
    makeKey(0x8F4AEA90u, "YEr3RS6UBZbR1jgmLsNgibWHCqv2RUU"),
    makeKey(0x8F5AF024u, "MxhC1Fj7tbcRUSUbFPzCDkBbyteqVsD"),
    makeKey(0x8F6ACE4Au, "YyrSvMgNuxuAjvyYJXBoXJZSM47FjyQ"),
    makeKey(0x8F7A5ED2u, "rLhWzetEDtnOJs2HmMsV3xRB0LlWy7M"),
    makeKey(0x8F888F84u, "GphJQRG4nqmXMcvUAmuYY05uULSMcpz"),
    makeKey(0x8F975C85u, "Arsu8ktZi8q0d7SNps1aensHTqB1AXl"),
    makeKey(0x8FA76271u, "Zc25NGJQdFLT05N7A1sOBoNdMsXSWgH"),
    makeKey(0x8FB62F87u, "uQviKkz0LEUAJGkcp7IHCfnUB5xWgrB"),
    makeKey(0x8FC523AFu, "jx3gucIl7zQdHwMxcqVt07NDnM1lEjb"),
    makeKey(0x9512B6D3u, "DHHekf1zv6ZdMy4XlP7afqp97wllnS8"),
    makeKey(0x95229535u, "7gXlfTFbpJ16wckdBQjOus0FgN9PIYI"),
    makeKey(0x953272F8u, "WhbxG7iN2VEHcNK78lWG0BoxDpvZ4aJ"),
    makeKey(0x9541B5B7u, "pPqiPjNicnDgnzB83qtNKjyefuCEhco"),
    makeKey(0x9550A9B5u, "swC2b0RDecyT89RN2wFkxJo9zCYOSX3"),
    makeKey(0x9560FDC7u, "awY9IThbRleayyl4ftwXBSQVZPzOe5s"),
    makeKey(0x956F7CB1u, "yGaSsxMkTGRUshqKzySXczpJ87Wxih9"),
    makeKey(0x957E49C9u, "XC0ujEYZvGASfDQSjkmcxBtd6JHpPWE"),
    makeKey(0x958D8C17u, "M3ySoTyOYVe7YB4O7cU2WvQ9tER272K"),
    makeKey(0x959E06D9u, "qJUnbLLCzd1iNmbmhRUai35t98axErc"),
    makeKey(0x95AC5F06u, "GW6UhevfMY1WXVmO6rwRBcwb4dsLkG8"),
    makeKey(0x95BB52CDu, "NlwC9YfLnSLBnz0n3dKvDgu2qMDgZtP"),
    makeKey(0x9B098214u, "D5q0UVzMA78p5ywJq1Gowk0kbuiUHCj"),
    makeKey(0x9B18C480u, "VDeYSSLlz62xuHKbwIw7s6yv1hcEY0v"),
    makeKey(0x9B291800u, "mBMjJWkKZzSiZxOgTUbryx2Osk5xmFi"),
    makeKey(0x9B38815Bu, "CBFXOKb7eul35nn9noemLbygmFeA9R0"),
    makeKey(0x9B466401u, "44U3TeUSbtZArXEGS7zPsga5mCOaHYK"),
    makeKey(0x9B55A647u, "RNA9i8onWim1AhfICmUV9OAAMqbox3A"),
    makeKey(0x9B6536B2u, "IodFUGvntOcxu2AplnA8yTBCZWxfZBP"),
    makeKey(0x9B7403BAu, "aG9nFlpBgxnqsX1j6VwIXcyv7tHykpB"),
    makeKey(0x9B8345FFu, "l9EdT6eL6MDydVpGa1mq1lBycMpCQSP"),
    makeKey(0x9B92AEEAu, "1OFyMoJ1cNPQJZ9pNEQPOHIyBWLKMcQ"),
    makeKey(0x9BA1A300u, "eFMEmTCofJWQuhh7l5Hmv7PdWh4cL37"),
    makeKey(0x9BA1A303u, "v4K2jD1GzHMIfNM52KOX2wb4r6xOv3H"),
}};

constexpr char HEX_UPPER[] = "0123456789ABCDEF";

std::string hexId(std::uint32_t id) {
    std::string s = "0x";
    constexpr char digits[] = "0123456789ABCDEF";
    for (int shift = 28; shift >= 0; shift -= 4) {
        s.push_back(digits[(id >> shift) & 0xFu]);
    }
    return s;
}

const Aes256& masterCipher() {
    static const Aes256 cipher = [] {
        const KeyEntry* master = findKey(MASTER_KEY_ID);
        if (master == nullptr) {
            throw PakError("EwAF256: master key missing from key table");
        }
        return Aes256(master->key.data());
    }();
    return cipher;
}

int hexNibble(std::uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

const std::array<KeyEntry, KEY_COUNT>& keyTable() {
    return KEYS;
}

const KeyEntry* findKey(std::uint32_t keyId) {
    std::size_t lo = 0;
    std::size_t hi = KEYS.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (KEYS[mid].id == keyId) {
            return &KEYS[mid];
        }
        if (KEYS[mid].id < keyId) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return nullptr;
}

std::array<std::uint8_t, HEADER_SIZE> makeHeaderPlaintext(std::uint32_t keyId) {
    std::array<std::uint8_t, HEADER_SIZE> header{};
    std::memcpy(header.data(), MAGIC.data(), MAGIC_SIZE);
    for (int i = 0; i < 8; ++i) {
        header[MAGIC_SIZE + i] = static_cast<std::uint8_t>(HEX_UPPER[(keyId >> (28 - 4 * i)) & 0xFu]);
    }
    header[15] = 0; // "%7s%08llX" writes 15 chars + NUL
    return header;
}

std::array<std::uint8_t, HEADER_SIZE> makeHeader(std::uint32_t keyId) {
    const auto plain = makeHeaderPlaintext(keyId);
    std::array<std::uint8_t, HEADER_SIZE> out{};
    masterCipher().encryptBlock(plain.data(), out.data());
    return out;
}

bool parseHeader(const std::uint8_t header[HEADER_SIZE], std::uint32_t& keyIdOut) {
    if (header == nullptr || std::memcmp(header, MAGIC.data(), MAGIC_SIZE) != 0) {
        return false;
    }
    std::uint32_t id = 0;
    for (int i = 0; i < 8; ++i) {
        const int nibble = hexNibble(header[MAGIC_SIZE + i]);
        if (nibble < 0) {
            return false;
        }
        id = (id << 4) | static_cast<std::uint32_t>(nibble);
    }
    keyIdOut = id;
    return true;
}

bool isEncrypted(const std::uint8_t* blob, std::size_t len) {
    if (blob == nullptr || len < HEADER_SIZE) {
        return false;
    }
    std::uint8_t header[HEADER_SIZE];
    masterCipher().decryptBlock(blob, header);
    return std::memcmp(header, MAGIC.data(), MAGIC_SIZE) == 0;
}

bool decryptIfEncrypted(std::vector<std::uint8_t>& blob) {
    // Same gate as Ewaf256KeyTable.decryptIfEncrypted: encrypted blobs are 16 + N*16 bytes.
    if (blob.size() < HEADER_SIZE + 16 || blob.size() % 16 != 0) {
        return false;
    }
    std::uint8_t header[HEADER_SIZE];
    masterCipher().decryptBlock(blob.data(), header);
    if (std::memcmp(header, MAGIC.data(), MAGIC_SIZE) != 0) {
        return false;
    }
    std::uint32_t keyId = 0;
    if (!parseHeader(header, keyId)) {
        throw PakError("Invalid EwAF256 key ID in header");
    }
    const KeyEntry* ke = findKey(keyId);
    if (ke == nullptr) {
        throw PakError("Unknown EwAF256 key ID: " + hexId(keyId));
    }

    const std::size_t payloadLen = blob.size() - HEADER_SIZE;
    Aes256 cipher(ke->key.data());
    cipher.decryptEcb(blob.data() + HEADER_SIZE, blob.data() + HEADER_SIZE, payloadLen);

    // Drop the 16-byte header so `blob` becomes just the decrypted (still padded) zlib stream.
    std::memmove(blob.data(), blob.data() + HEADER_SIZE, payloadLen);
    blob.resize(payloadLen);

    // sub_140C1DAAB: padding is stripped only when the ciphertext length is > 16. A single
    // 16-byte ciphertext block is passed whole to zlib, which stops at the end of the stream.
    if (payloadLen > 16) {
        const std::uint8_t pad = blob.back();
        if (pad < 1 || pad > 16) {
            throw PakError("Invalid EwAF256 PKCS#7 padding: " + std::to_string(static_cast<unsigned>(pad)));
        }
        for (std::size_t i = blob.size() - pad; i < blob.size(); ++i) {
            if (blob[i] != pad) {
                throw PakError("Invalid EwAF256 PKCS#7 padding bytes");
            }
        }
        blob.resize(blob.size() - pad);
    }
    return true;
}

std::vector<std::uint8_t> encrypt(const std::uint8_t* zlibData, std::size_t len, std::uint32_t keyId) {
    if (len != 0 && zlibData == nullptr) {
        throw PakError("EwAF256: null payload");
    }
    const KeyEntry* ke = findKey(keyId);
    if (ke == nullptr) {
        throw PakError("Unknown EwAF256 key ID: " + hexId(keyId));
    }
    const std::size_t pad = 16 - (len % 16); // PKCS#7: always 1..16 bytes
    const std::size_t paddedLen = len + pad;
    std::vector<std::uint8_t> out(HEADER_SIZE + paddedLen);
    const auto header = makeHeader(keyId);
    std::memcpy(out.data(), header.data(), HEADER_SIZE);
    if (len != 0) {
        std::memcpy(out.data() + HEADER_SIZE, zlibData, len);
    }
    std::memset(out.data() + HEADER_SIZE + len, static_cast<int>(pad), pad);

    Aes256 cipher(ke->key.data());
    cipher.encryptEcb(out.data() + HEADER_SIZE, out.data() + HEADER_SIZE, paddedLen);
    return out;
}

std::vector<std::uint8_t> encrypt(std::string_view zlibData, std::uint32_t keyId) {
    return encrypt(reinterpret_cast<const std::uint8_t*>(zlibData.data()), zlibData.size(), keyId);
}

} // namespace pak::ewaf
