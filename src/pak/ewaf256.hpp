#ifndef PAK_EWAF256_HPP
#define PAK_EWAF256_HPP

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace pak::ewaf {

// EwAF256 encrypted PAK subfile support.
//   header  = AES-256-ECB(master key 0x8992FD01, "EwAF256" + "%08X" keyId + NUL)      (16 bytes)
//   payload = AES-256-ECB(key[keyId], zlib(plaintext) + PKCS#7 pad)                    (N bytes, N % 16 == 0)
//   rawSize = 16 + N
inline constexpr std::string_view MAGIC = "EwAF256";
inline constexpr std::size_t HEADER_SIZE = 16;
inline constexpr std::size_t MAGIC_SIZE = 7;
inline constexpr std::uint32_t MASTER_KEY_ID = 0x8992FD01u;  // master/header key
inline constexpr std::uint32_t DEFAULT_KEY_ID = 0x9BA1A303u; // writer default payload key
inline constexpr std::size_t KEY_COUNT = 41;

// Each AES-256 key is 31 ASCII characters followed by one 0x00 byte.
struct KeyEntry {
    std::uint32_t id;
    std::array<std::uint8_t, 32> key; // 31 ASCII chars + NUL
    std::string_view ascii;           // 31-char view (without the trailing NUL)
};

// All 41 keys, sorted ascending by key id.
const std::array<KeyEntry, KEY_COUNT>& keyTable();
// Returns nullptr when the id is not in the table.
const KeyEntry* findKey(std::uint32_t keyId);

// 16-byte plaintext header: "EwAF256" + 8 uppercase hex digits of keyId + NUL.
std::array<std::uint8_t, HEADER_SIZE> makeHeaderPlaintext(std::uint32_t keyId);
// Header encrypted with the master key (first 16 bytes of an encrypted blob).
std::array<std::uint8_t, HEADER_SIZE> makeHeader(std::uint32_t keyId);
// Validates the magic and parses the 8 hex digits at offset 7. Does not verify the NUL terminator (matches the reference).
bool parseHeader(const std::uint8_t header[HEADER_SIZE], std::uint32_t& keyIdOut);

// True when blob[0..16) decrypts (master key) to "EwAF256...". Only the first 16 bytes are inspected.
bool isEncrypted(const std::uint8_t* blob, std::size_t len);
inline bool isEncrypted(const std::vector<std::uint8_t>& blob) { return isEncrypted(blob.data(), blob.size()); }

// If `blob` is EwAF256-encrypted (size >= 32, multiple of 16, valid header), decrypts it in place
// and replaces `blob` with the zlib stream (16-byte header removed), stripping PKCS#7 padding
// only when the ciphertext length is > 16 (single 16-byte ciphertext blocks are passed through
// whole, matching the client). Returns true. Otherwise leaves `blob` unchanged and returns false.
// Throws PakError on a bad key id, unknown key, or invalid padding.
bool decryptIfEncrypted(std::vector<std::uint8_t>& blob);

// Encrypts already zlib-compressed bytes into an EwAF256 blob (header + encrypted, padded payload).
// Throws PakError when keyId is unknown.
std::vector<std::uint8_t> encrypt(const std::uint8_t* zlibData, std::size_t len,
                                  std::uint32_t keyId = DEFAULT_KEY_ID);
std::vector<std::uint8_t> encrypt(std::string_view zlibData, std::uint32_t keyId = DEFAULT_KEY_ID);

} // namespace pak::ewaf

#endif // PAK_EWAF256_HPP
