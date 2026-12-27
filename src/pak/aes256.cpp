#include "aes256.hpp"

#include <cstring>

#include "pak_error.hpp"

namespace pak {
namespace {

// FIPS-197 Figure 7 (S-box) and Figure 14 (inverse S-box).
constexpr std::uint8_t SBOX[256] = {
    0x63, 0x7c, 0x77, 0x7b, 0xf2, 0x6b, 0x6f, 0xc5, 0x30, 0x01, 0x67, 0x2b, 0xfe, 0xd7, 0xab, 0x76,
    0xca, 0x82, 0xc9, 0x7d, 0xfa, 0x59, 0x47, 0xf0, 0xad, 0xd4, 0xa2, 0xaf, 0x9c, 0xa4, 0x72, 0xc0,
    0xb7, 0xfd, 0x93, 0x26, 0x36, 0x3f, 0xf7, 0xcc, 0x34, 0xa5, 0xe5, 0xf1, 0x71, 0xd8, 0x31, 0x15,
    0x04, 0xc7, 0x23, 0xc3, 0x18, 0x96, 0x05, 0x9a, 0x07, 0x12, 0x80, 0xe2, 0xeb, 0x27, 0xb2, 0x75,
    0x09, 0x83, 0x2c, 0x1a, 0x1b, 0x6e, 0x5a, 0xa0, 0x52, 0x3b, 0xd6, 0xb3, 0x29, 0xe3, 0x2f, 0x84,
    0x53, 0xd1, 0x00, 0xed, 0x20, 0xfc, 0xb1, 0x5b, 0x6a, 0xcb, 0xbe, 0x39, 0x4a, 0x4c, 0x58, 0xcf,
    0xd0, 0xef, 0xaa, 0xfb, 0x43, 0x4d, 0x33, 0x85, 0x45, 0xf9, 0x02, 0x7f, 0x50, 0x3c, 0x9f, 0xa8,
    0x51, 0xa3, 0x40, 0x8f, 0x92, 0x9d, 0x38, 0xf5, 0xbc, 0xb6, 0xda, 0x21, 0x10, 0xff, 0xf3, 0xd2,
    0xcd, 0x0c, 0x13, 0xec, 0x5f, 0x97, 0x44, 0x17, 0xc4, 0xa7, 0x7e, 0x3d, 0x64, 0x5d, 0x19, 0x73,
    0x60, 0x81, 0x4f, 0xdc, 0x22, 0x2a, 0x90, 0x88, 0x46, 0xee, 0xb8, 0x14, 0xde, 0x5e, 0x0b, 0xdb,
    0xe0, 0x32, 0x3a, 0x0a, 0x49, 0x06, 0x24, 0x5c, 0xc2, 0xd3, 0xac, 0x62, 0x91, 0x95, 0xe4, 0x79,
    0xe7, 0xc8, 0x37, 0x6d, 0x8d, 0xd5, 0x4e, 0xa9, 0x6c, 0x56, 0xf4, 0xea, 0x65, 0x7a, 0xae, 0x08,
    0xba, 0x78, 0x25, 0x2e, 0x1c, 0xa6, 0xb4, 0xc6, 0xe8, 0xdd, 0x74, 0x1f, 0x4b, 0xbd, 0x8b, 0x8a,
    0x70, 0x3e, 0xb5, 0x66, 0x48, 0x03, 0xf6, 0x0e, 0x61, 0x35, 0x57, 0xb9, 0x86, 0xc1, 0x1d, 0x9e,
    0xe1, 0xf8, 0x98, 0x11, 0x69, 0xd9, 0x8e, 0x94, 0x9b, 0x1e, 0x87, 0xe9, 0xce, 0x55, 0x28, 0xdf,
    0x8c, 0xa1, 0x89, 0x0d, 0xbf, 0xe6, 0x42, 0x68, 0x41, 0x99, 0x2d, 0x0f, 0xb0, 0x54, 0xbb, 0x16,
};

constexpr std::uint8_t INV_SBOX[256] = {
    0x52, 0x09, 0x6a, 0xd5, 0x30, 0x36, 0xa5, 0x38, 0xbf, 0x40, 0xa3, 0x9e, 0x81, 0xf3, 0xd7, 0xfb,
    0x7c, 0xe3, 0x39, 0x82, 0x9b, 0x2f, 0xff, 0x87, 0x34, 0x8e, 0x43, 0x44, 0xc4, 0xde, 0xe9, 0xcb,
    0x54, 0x7b, 0x94, 0x32, 0xa6, 0xc2, 0x23, 0x3d, 0xee, 0x4c, 0x95, 0x0b, 0x42, 0xfa, 0xc3, 0x4e,
    0x08, 0x2e, 0xa1, 0x66, 0x28, 0xd9, 0x24, 0xb2, 0x76, 0x5b, 0xa2, 0x49, 0x6d, 0x8b, 0xd1, 0x25,
    0x72, 0xf8, 0xf6, 0x64, 0x86, 0x68, 0x98, 0x16, 0xd4, 0xa4, 0x5c, 0xcc, 0x5d, 0x65, 0xb6, 0x92,
    0x6c, 0x70, 0x48, 0x50, 0xfd, 0xed, 0xb9, 0xda, 0x5e, 0x15, 0x46, 0x57, 0xa7, 0x8d, 0x9d, 0x84,
    0x90, 0xd8, 0xab, 0x00, 0x8c, 0xbc, 0xd3, 0x0a, 0xf7, 0xe4, 0x58, 0x05, 0xb8, 0xb3, 0x45, 0x06,
    0xd0, 0x2c, 0x1e, 0x8f, 0xca, 0x3f, 0x0f, 0x02, 0xc1, 0xaf, 0xbd, 0x03, 0x01, 0x13, 0x8a, 0x6b,
    0x3a, 0x91, 0x11, 0x41, 0x4f, 0x67, 0xdc, 0xea, 0x97, 0xf2, 0xcf, 0xce, 0xf0, 0xb4, 0xe6, 0x73,
    0x96, 0xac, 0x74, 0x22, 0xe7, 0xad, 0x35, 0x85, 0xe2, 0xf9, 0x37, 0xe8, 0x1c, 0x75, 0xdf, 0x6e,
    0x47, 0xf1, 0x1a, 0x71, 0x1d, 0x29, 0xc5, 0x89, 0x6f, 0xb7, 0x62, 0x0e, 0xaa, 0x18, 0xbe, 0x1b,
    0xfc, 0x56, 0x3e, 0x4b, 0xc6, 0xd2, 0x79, 0x20, 0x9a, 0xdb, 0xc0, 0xfe, 0x78, 0xcd, 0x5a, 0xf4,
    0x1f, 0xdd, 0xa8, 0x33, 0x88, 0x07, 0xc7, 0x31, 0xb1, 0x12, 0x10, 0x59, 0x27, 0x80, 0xec, 0x5f,
    0x60, 0x51, 0x7f, 0xa9, 0x19, 0xb5, 0x4a, 0x0d, 0x2d, 0xe5, 0x7a, 0x9f, 0x93, 0xc9, 0x9c, 0xef,
    0xa0, 0xe0, 0x3b, 0x4d, 0xae, 0x2a, 0xf5, 0xb0, 0xc8, 0xeb, 0xbb, 0x3c, 0x83, 0x53, 0x99, 0x61,
    0x17, 0x2b, 0x04, 0x7e, 0xba, 0x77, 0xd6, 0x26, 0xe1, 0x69, 0x14, 0x63, 0x55, 0x21, 0x0c, 0x7d,
};

constexpr std::uint8_t RCON[11] = {0x00, 0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1b, 0x36};

constexpr std::uint8_t xtime(std::uint8_t x) {
    return static_cast<std::uint8_t>((x << 1) ^ ((x & 0x80u) ? 0x1bu : 0x00u));
}

constexpr std::uint8_t gfMul(std::uint8_t a, std::uint8_t b) {
    std::uint8_t r = 0;
    while (b != 0) {
        if (b & 1u) {
            r ^= a;
        }
        a = xtime(a);
        b >>= 1;
    }
    return r;
}

constexpr std::uint32_t ror8(std::uint32_t x) {
    return (x >> 8) | (x << 24);
}

constexpr std::uint32_t packBE(std::uint8_t a, std::uint8_t b, std::uint8_t c, std::uint8_t d) {
    return (static_cast<std::uint32_t>(a) << 24) | (static_cast<std::uint32_t>(b) << 16) |
           (static_cast<std::uint32_t>(c) << 8) | static_cast<std::uint32_t>(d);
}

// T-tables (Daemen & Rijmen / OpenSSL style). State columns are big-endian 32-bit words.
struct Tables {
    std::uint32_t te0[256];
    std::uint32_t te1[256];
    std::uint32_t te2[256];
    std::uint32_t te3[256];
    std::uint32_t td0[256];
    std::uint32_t td1[256];
    std::uint32_t td2[256];
    std::uint32_t td3[256];
};

constexpr Tables makeTables() {
    Tables t{};
    for (int i = 0; i < 256; ++i) {
        const std::uint8_t s = SBOX[i];
        t.te0[i] = packBE(gfMul(s, 2), s, s, gfMul(s, 3));
        t.te1[i] = ror8(t.te0[i]); // (3s, 2s, s, s)
        t.te2[i] = ror8(t.te1[i]); // (s, 3s, 2s, s)
        t.te3[i] = ror8(t.te2[i]); // (s, s, 3s, 2s)

        const std::uint8_t si = INV_SBOX[i];
        t.td0[i] = packBE(gfMul(si, 14), gfMul(si, 9), gfMul(si, 13), gfMul(si, 11));
        t.td1[i] = ror8(t.td0[i]); // (11, 14, 9, 13)
        t.td2[i] = ror8(t.td1[i]); // (13, 11, 14, 9)
        t.td3[i] = ror8(t.td2[i]); // (9, 13, 11, 14)
    }
    return t;
}

constexpr Tables T = makeTables();

// InvMixColumns on a single column word.
constexpr std::uint32_t invMixColumnWord(std::uint32_t w) {
    const std::uint8_t a0 = static_cast<std::uint8_t>(w >> 24);
    const std::uint8_t a1 = static_cast<std::uint8_t>(w >> 16);
    const std::uint8_t a2 = static_cast<std::uint8_t>(w >> 8);
    const std::uint8_t a3 = static_cast<std::uint8_t>(w);
    return packBE(static_cast<std::uint8_t>(gfMul(a0, 14) ^ gfMul(a1, 11) ^ gfMul(a2, 13) ^ gfMul(a3, 9)),
                  static_cast<std::uint8_t>(gfMul(a0, 9) ^ gfMul(a1, 14) ^ gfMul(a2, 11) ^ gfMul(a3, 13)),
                  static_cast<std::uint8_t>(gfMul(a0, 13) ^ gfMul(a1, 9) ^ gfMul(a2, 14) ^ gfMul(a3, 11)),
                  static_cast<std::uint8_t>(gfMul(a0, 11) ^ gfMul(a1, 13) ^ gfMul(a2, 9) ^ gfMul(a3, 14)));
}

inline std::uint32_t loadBE(const std::uint8_t* p) {
    return packBE(p[0], p[1], p[2], p[3]);
}

inline void storeBE(std::uint32_t w, std::uint8_t* p) {
    p[0] = static_cast<std::uint8_t>(w >> 24);
    p[1] = static_cast<std::uint8_t>(w >> 16);
    p[2] = static_cast<std::uint8_t>(w >> 8);
    p[3] = static_cast<std::uint8_t>(w);
}

void expandKey256(const std::uint8_t key[32], std::uint8_t rk[240]) {
    std::memcpy(rk, key, 32);
    int generated = 32;
    int rconIndex = 1;
    std::uint8_t temp[4];
    while (generated < 240) {
        std::memcpy(temp, rk + generated - 4, 4);
        if (generated % 32 == 0) {
            const std::uint8_t first = temp[0];
            temp[0] = static_cast<std::uint8_t>(SBOX[temp[1]] ^ RCON[rconIndex++]);
            temp[1] = SBOX[temp[2]];
            temp[2] = SBOX[temp[3]];
            temp[3] = SBOX[first];
        } else if (generated % 32 == 16) {
            for (int i = 0; i < 4; ++i) {
                temp[i] = SBOX[temp[i]];
            }
        }
        for (int i = 0; i < 4; ++i) {
            rk[generated + i] = static_cast<std::uint8_t>(rk[generated - 32 + i] ^ temp[i]);
        }
        generated += 4;
    }
}

} // namespace

Aes256::Aes256(const std::uint8_t key[KEY_SIZE]) {
    setKey(key);
}

void Aes256::setKey(const std::uint8_t key[KEY_SIZE]) {
    if (key == nullptr) {
        throw PakError("AES-256: null key");
    }
    std::uint8_t rk[240];
    expandKey256(key, rk);
    for (int round = 0; round <= static_cast<int>(ROUNDS); ++round) {
        for (int c = 0; c < 4; ++c) {
            const std::uint32_t w = loadBE(rk + 16 * round + 4 * c);
            mEncKeys[4 * round + c] = w;
            // Equivalent inverse cipher: inner round keys are InvMixColumns-transformed;
            // the first and last round keys are used unchanged.
            mDecKeys[4 * round + c] = (round >= 1 && round <= static_cast<int>(ROUNDS) - 1) ? invMixColumnWord(w) : w;
        }
    }
    mHasKey = true;
}

void Aes256::encryptBlock(const std::uint8_t in[BLOCK_SIZE], std::uint8_t out[BLOCK_SIZE]) const {
    if (!mHasKey) {
        throw PakError("AES-256: key not set");
    }
    std::uint32_t s0 = loadBE(in) ^ mEncKeys[0];
    std::uint32_t s1 = loadBE(in + 4) ^ mEncKeys[1];
    std::uint32_t s2 = loadBE(in + 8) ^ mEncKeys[2];
    std::uint32_t s3 = loadBE(in + 12) ^ mEncKeys[3];

    std::uint32_t t0 = 0;
    std::uint32_t t1 = 0;
    std::uint32_t t2 = 0;
    std::uint32_t t3 = 0;
    for (int round = 1; round <= static_cast<int>(ROUNDS) - 1; ++round) {
        const std::uint32_t* rk = mEncKeys + 4 * round;
        t0 = T.te0[s0 >> 24] ^ T.te1[(s1 >> 16) & 0xFFu] ^ T.te2[(s2 >> 8) & 0xFFu] ^ T.te3[s3 & 0xFFu] ^ rk[0];
        t1 = T.te0[s1 >> 24] ^ T.te1[(s2 >> 16) & 0xFFu] ^ T.te2[(s3 >> 8) & 0xFFu] ^ T.te3[s0 & 0xFFu] ^ rk[1];
        t2 = T.te0[s2 >> 24] ^ T.te1[(s3 >> 16) & 0xFFu] ^ T.te2[(s0 >> 8) & 0xFFu] ^ T.te3[s1 & 0xFFu] ^ rk[2];
        t3 = T.te0[s3 >> 24] ^ T.te1[(s0 >> 16) & 0xFFu] ^ T.te2[(s1 >> 8) & 0xFFu] ^ T.te3[s2 & 0xFFu] ^ rk[3];
        s0 = t0;
        s1 = t1;
        s2 = t2;
        s3 = t3;
    }
    const std::uint32_t* rk = mEncKeys + 4 * static_cast<int>(ROUNDS);
    t0 = packBE(SBOX[s0 >> 24], SBOX[(s1 >> 16) & 0xFFu], SBOX[(s2 >> 8) & 0xFFu], SBOX[s3 & 0xFFu]) ^ rk[0];
    t1 = packBE(SBOX[s1 >> 24], SBOX[(s2 >> 16) & 0xFFu], SBOX[(s3 >> 8) & 0xFFu], SBOX[s0 & 0xFFu]) ^ rk[1];
    t2 = packBE(SBOX[s2 >> 24], SBOX[(s3 >> 16) & 0xFFu], SBOX[(s0 >> 8) & 0xFFu], SBOX[s1 & 0xFFu]) ^ rk[2];
    t3 = packBE(SBOX[s3 >> 24], SBOX[(s0 >> 16) & 0xFFu], SBOX[(s1 >> 8) & 0xFFu], SBOX[s2 & 0xFFu]) ^ rk[3];
    storeBE(t0, out);
    storeBE(t1, out + 4);
    storeBE(t2, out + 8);
    storeBE(t3, out + 12);
}

void Aes256::decryptBlock(const std::uint8_t in[BLOCK_SIZE], std::uint8_t out[BLOCK_SIZE]) const {
    if (!mHasKey) {
        throw PakError("AES-256: key not set");
    }
    const std::uint32_t* lastKey = mDecKeys + 4 * static_cast<int>(ROUNDS);
    std::uint32_t s0 = loadBE(in) ^ lastKey[0];
    std::uint32_t s1 = loadBE(in + 4) ^ lastKey[1];
    std::uint32_t s2 = loadBE(in + 8) ^ lastKey[2];
    std::uint32_t s3 = loadBE(in + 12) ^ lastKey[3];

    std::uint32_t t0 = 0;
    std::uint32_t t1 = 0;
    std::uint32_t t2 = 0;
    std::uint32_t t3 = 0;
    for (int round = static_cast<int>(ROUNDS) - 1; round >= 1; --round) {
        const std::uint32_t* rk = mDecKeys + 4 * round;
        t0 = T.td0[s0 >> 24] ^ T.td1[(s3 >> 16) & 0xFFu] ^ T.td2[(s2 >> 8) & 0xFFu] ^ T.td3[s1 & 0xFFu] ^ rk[0];
        t1 = T.td0[s1 >> 24] ^ T.td1[(s0 >> 16) & 0xFFu] ^ T.td2[(s3 >> 8) & 0xFFu] ^ T.td3[s2 & 0xFFu] ^ rk[1];
        t2 = T.td0[s2 >> 24] ^ T.td1[(s1 >> 16) & 0xFFu] ^ T.td2[(s0 >> 8) & 0xFFu] ^ T.td3[s3 & 0xFFu] ^ rk[2];
        t3 = T.td0[s3 >> 24] ^ T.td1[(s2 >> 16) & 0xFFu] ^ T.td2[(s1 >> 8) & 0xFFu] ^ T.td3[s0 & 0xFFu] ^ rk[3];
        s0 = t0;
        s1 = t1;
        s2 = t2;
        s3 = t3;
    }
    t0 = packBE(INV_SBOX[s0 >> 24], INV_SBOX[(s3 >> 16) & 0xFFu], INV_SBOX[(s2 >> 8) & 0xFFu], INV_SBOX[s1 & 0xFFu]) ^ mDecKeys[0];
    t1 = packBE(INV_SBOX[s1 >> 24], INV_SBOX[(s0 >> 16) & 0xFFu], INV_SBOX[(s3 >> 8) & 0xFFu], INV_SBOX[s2 & 0xFFu]) ^ mDecKeys[1];
    t2 = packBE(INV_SBOX[s2 >> 24], INV_SBOX[(s1 >> 16) & 0xFFu], INV_SBOX[(s0 >> 8) & 0xFFu], INV_SBOX[s3 & 0xFFu]) ^ mDecKeys[2];
    t3 = packBE(INV_SBOX[s3 >> 24], INV_SBOX[(s2 >> 16) & 0xFFu], INV_SBOX[(s1 >> 8) & 0xFFu], INV_SBOX[s0 & 0xFFu]) ^ mDecKeys[3];
    storeBE(t0, out);
    storeBE(t1, out + 4);
    storeBE(t2, out + 8);
    storeBE(t3, out + 12);
}

void Aes256::encryptEcb(const std::uint8_t* in, std::uint8_t* out, std::size_t len) const {
    if (len % BLOCK_SIZE != 0) {
        throw PakError("AES-256-ECB: data length is not a multiple of 16");
    }
    if (len != 0 && (!in || !out)) {
        throw PakError("AES-256-ECB: null buffer");
    }
    for (std::size_t off = 0; off < len; off += BLOCK_SIZE) {
        encryptBlock(in + off, out + off);
    }
}

void Aes256::decryptEcb(const std::uint8_t* in, std::uint8_t* out, std::size_t len) const {
    if (len % BLOCK_SIZE != 0) {
        throw PakError("AES-256-ECB: data length is not a multiple of 16");
    }
    if (len != 0 && (!in || !out)) {
        throw PakError("AES-256-ECB: null buffer");
    }
    for (std::size_t off = 0; off < len; off += BLOCK_SIZE) {
        decryptBlock(in + off, out + off);
    }
}

} // namespace pak
