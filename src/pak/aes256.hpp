#ifndef PAK_AES256_HPP
#define PAK_AES256_HPP

#include <cstddef>
#include <cstdint>

namespace pak {

// Self-contained AES-256 block cipher (FIPS-197). No external crypto library.
// EwAF256 uses it in ECB mode with NoPadding; this class only provides the raw
// block / ECB primitives. T-table implementation (~150+ MB/s on x64).
class Aes256 {
public:
    static constexpr std::size_t BLOCK_SIZE = 16;
    static constexpr std::size_t KEY_SIZE = 32;
    static constexpr std::size_t ROUNDS = 14;
    static constexpr int ROUND_KEY_WORDS = 4 * (ROUNDS + 1); // 60 words

    Aes256() = default;
    explicit Aes256(const std::uint8_t key[KEY_SIZE]);

    void setKey(const std::uint8_t key[KEY_SIZE]);
    bool hasKey() const { return mHasKey; }

    // Encrypts / decrypts a single 16-byte block. `in` and `out` may alias.
    void encryptBlock(const std::uint8_t in[BLOCK_SIZE], std::uint8_t out[BLOCK_SIZE]) const;
    void decryptBlock(const std::uint8_t in[BLOCK_SIZE], std::uint8_t out[BLOCK_SIZE]) const;

    // ECB over whole blocks. `len` must be a multiple of 16 (PakError otherwise).
    // `in` and `out` may alias.
    void encryptEcb(const std::uint8_t* in, std::uint8_t* out, std::size_t len) const;
    void decryptEcb(const std::uint8_t* in, std::uint8_t* out, std::size_t len) const;
    void encryptEcb(std::uint8_t* data, std::size_t len) const { encryptEcb(data, data, len); }
    void decryptEcb(std::uint8_t* data, std::size_t len) const { decryptEcb(data, data, len); }

private:
    std::uint32_t mEncKeys[ROUND_KEY_WORDS] = {};
    std::uint32_t mDecKeys[ROUND_KEY_WORDS] = {}; // InvMixColumns-transformed inner round keys
    bool mHasKey = false;
};

} // namespace pak

#endif // PAK_AES256_HPP
