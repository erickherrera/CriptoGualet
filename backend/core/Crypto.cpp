// Windows headers need to be first with proper defines
#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#endif

#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#ifndef _WIN32
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <unistd.h>
#endif

// Standard library headers
#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

// Third-party headers
#include <secp256k1.h>
#include <secp256k1_recovery.h>

// Project headers
#include "Crypto.h"
#include "CryptoPolicy.h"

#pragma comment(lib, "Bcrypt.lib")
#pragma comment(lib, "Crypt32.lib")

namespace Crypto {

namespace {
constexpr size_t kAes256KeySize = 32;
constexpr size_t kGcmIvSize = 12;
constexpr size_t kGcmTagSize = 16;

// Work factor for wallet/database key derivation is selected by
// CryptoPolicy::kdf_iterations. OWASP 2023 recommends >= 210,000 iterations for
// PBKDF2-HMAC-SHA512; the policy default of 600,000 adds margin for the
// offline-attack scenario of a stolen wallet file.
// Bounds for iteration counts that are read back from storage. A corrupted or
// tampered value must not be able to turn key derivation into a denial of
// service (or a trivially cheap unlock).
constexpr uint32_t kPbkdf2MinStoredIterations = 1000;
constexpr uint32_t kPbkdf2MaxStoredIterations = 10000000;

// Domain separator used to prove a derived key unlocks the seed vault.
constexpr char kSeedVerifierContext[] = "CriptoGualet seed verification v1";

// secp256k1 group order n and floor(n/2), big-endian, for low-S normalization
// (BIP-62 for Bitcoin, EIP-2 for Ethereum).
constexpr uint8_t kSecp256k1N[32] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFE,
    0xBA, 0xAE, 0xDC, 0xE6, 0xAF, 0x48, 0xA0, 0x3B, 0xBF, 0xD2, 0x5E, 0x8C, 0xD0, 0x36, 0x41, 0x41};
constexpr uint8_t kSecp256k1HalfN[32] = {
    0x7F, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0x5D, 0x57, 0x6E, 0x73, 0x57, 0xA4, 0x50, 0x1D, 0xDF, 0xE9, 0x2F, 0x46, 0x68, 0x1B, 0x20, 0xA0};

// True when s > n/2, i.e. the signature is in the "high-S" form that Bitcoin
// and Ethereum consensus rules reject.
inline bool IsHighS(const uint8_t* s32) {
    return std::memcmp(s32, kSecp256k1HalfN, sizeof(kSecp256k1HalfN)) > 0;
}

// Replaces s with n - s (big-endian modular negation). Must only be used for
// valid signatures with 0 < s < n.
inline void NegateS(uint8_t* s32) {
    int borrow = 0;
    for (int i = 31; i >= 0; --i) {
        int diff = static_cast<int>(kSecp256k1N[i]) - static_cast<int>(s32[i]) - borrow;
        if (diff < 0) {
            diff += 256;
            borrow = 1;
        } else {
            borrow = 0;
        }
        s32[i] = static_cast<uint8_t>(diff);
    }
}

inline bool IsSaneIterationCount(uint32_t iterations) {
    return iterations >= kPbkdf2MinStoredIterations && iterations <= kPbkdf2MaxStoredIterations;
}

// Best-effort zeroization of a sensitive buffer when leaving scope, so early
// returns cannot leave key material behind in freed heap memory.
class ScopedWipe {
  public:
    explicit ScopedWipe(std::vector<uint8_t>& buffer) : buffer_(buffer) {
    }
    ~ScopedWipe() {
        if (!buffer_.empty()) {
            SecureClear(buffer_.data(), buffer_.size());
        }
    }
    ScopedWipe(const ScopedWipe&) = delete;
    ScopedWipe& operator=(const ScopedWipe&) = delete;

  private:
    std::vector<uint8_t>& buffer_;
};

#ifdef _WIN32
bool BCryptHmac(LPCWSTR algorithm, size_t digest_size, const uint8_t* key, size_t key_len,
                const uint8_t* data, size_t data_len, std::vector<uint8_t>& out) {
    out.clear();
    if (digest_size == 0 || digest_size > static_cast<size_t>(ULONG_MAX) ||
        key_len > static_cast<size_t>(ULONG_MAX) || data_len > static_cast<size_t>(ULONG_MAX) ||
        (key_len > 0 && key == nullptr) || (data_len > 0 && data == nullptr)) {
        return false;
    }

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    NTSTATUS st =
        BCryptOpenAlgorithmProvider(&hAlg, algorithm, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (!BCRYPT_SUCCESS(st)) {
        return false;
    }

    st = BCryptCreateHash(hAlg, &hHash, nullptr, 0, key_len > 0 ? const_cast<PUCHAR>(key) : nullptr,
                          static_cast<ULONG>(key_len), 0);
    if (BCRYPT_SUCCESS(st) && data_len > 0) {
        st = BCryptHashData(hHash, const_cast<PUCHAR>(data), static_cast<ULONG>(data_len), 0);
    }

    std::vector<uint8_t> digest(digest_size, 0);
    if (BCRYPT_SUCCESS(st)) {
        st = BCryptFinishHash(hHash, digest.data(), static_cast<ULONG>(digest.size()), 0);
    }

    if (hHash != nullptr) {
        BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);

    if (!BCRYPT_SUCCESS(st)) {
        SecureWipeVector(digest);
        return false;
    }

    out = std::move(digest);
    return true;
}
#endif
}  // namespace

// Global secp256k1 context (initialized once).
// The context is randomized after creation: ECDSA signing then depends on
// secret randomization data, which hardens nonce generation against
// side-channel and lattice (hidden-number-model) attacks. See
// secp256k1_context_randomize() for details. Returns nullptr only on
// allocation failure; callers must null-check before use.
static secp256k1_context* GetSecp256k1Context() {
    static secp256k1_context* ctx = [] {
        secp256k1_context* created =
            secp256k1_context_create(SECP256K1_CONTEXT_SIGN | SECP256K1_CONTEXT_VERIFY);
        if (created != nullptr) {
            std::array<uint8_t, 32> seed{};
            if (RandBytes(seed.data(), seed.size())) {
                const int randomized = secp256k1_context_randomize(created, seed.data());
                (void)randomized;
            }
            SecureClear(seed.data(), seed.size());
        }
        return created;
    }();
    return ctx;
}

// === Random Number Generation ===
bool RandBytes(void* buf, size_t len) {
    if (len == 0) {
        return true;
    }
    if (buf == nullptr) {
        return false;
    }
#ifdef _WIN32
    if (len > static_cast<size_t>(ULONG_MAX)) {
        return false;
    }
    return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, static_cast<PUCHAR>(buf),
                                          static_cast<ULONG>(len),
                                          BCRYPT_USE_SYSTEM_PREFERRED_RNG));
#else
    if (len > static_cast<size_t>(INT_MAX)) {
        return false;
    }
    return RAND_priv_bytes(static_cast<unsigned char*>(buf), static_cast<int>(len)) == 1;
#endif
}

// === Base64 Encoding/Decoding ===
std::string B64Encode(const std::vector<uint8_t>& data) {
    if (data.empty())
        return {};
#ifdef _WIN32
    if (data.size() > static_cast<size_t>(ULONG_MAX))
        return {};
    DWORD outLen = 0;
    if (!CryptBinaryToStringA(data.data(), static_cast<DWORD>(data.size()),
                              CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &outLen))
        return {};
    std::string out(outLen, '\0');
    if (!CryptBinaryToStringA(data.data(), static_cast<DWORD>(data.size()),
                              CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, &out[0], &outLen))
        return {};
    if (!out.empty() && out.back() == '\0')
        out.pop_back();
    return out;
#else
    if (data.size() > static_cast<size_t>(INT_MAX) / 4 * 3)
        return {};
    const int rawLen = static_cast<int>(data.size());
    const int outLen = 4 * ((rawLen + 2) / 3);
    // EVP_EncodeBlock() writes a NUL terminator past the encoded bytes, so the
    // buffer must hold outLen + 1 bytes to avoid a one-byte overflow.
    std::string out(static_cast<size_t>(outLen) + 1, '\0');
    const int ret = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(&out[0]), data.data(), rawLen);
    if (ret < 0 || ret > outLen)
        return {};
    out.resize(static_cast<size_t>(ret));
    return out;
#endif
}

std::vector<uint8_t> B64Decode(const std::string& s) {
    if (s.empty())
        return {};
    if (s.size() % 4 != 0)
        return {};
#ifdef _WIN32
    if (s.size() > static_cast<size_t>(ULONG_MAX))
        return {};
    DWORD outLen = 0;
    if (!CryptStringToBinaryA(s.c_str(), static_cast<DWORD>(s.size()), CRYPT_STRING_BASE64, nullptr,
                              &outLen, nullptr, nullptr))
        return {};
    std::vector<uint8_t> out(outLen);
    if (!CryptStringToBinaryA(s.c_str(), static_cast<DWORD>(s.size()), CRYPT_STRING_BASE64,
                              out.data(), &outLen, nullptr, nullptr)) {
        SecureWipeVector(out);
        return {};
    }
    return out;
#else
    if (s.size() > static_cast<size_t>(INT_MAX))
        return {};
    std::vector<uint8_t> out(3 * (s.size() / 4));
    const int rawLen = static_cast<int>(s.size());
    int ret =
        EVP_DecodeBlock(out.data(), reinterpret_cast<const unsigned char*>(s.c_str()), rawLen);
    if (ret < 0) {
        SecureWipeVector(out);
        return {};
    }

    size_t padding = 0;
    if (!s.empty() && s.back() == '=')
        padding++;
    if (s.size() > 1 && s[s.size() - 2] == '=')
        padding++;
    if (padding > 2 || static_cast<size_t>(ret) < padding) {
        SecureWipeVector(out);
        return {};
    }
    out.resize(static_cast<size_t>(ret) - padding);
    return out;
#endif
}

// === Hash Functions ===
bool SHA256(const uint8_t* data, size_t len, std::array<uint8_t, 32>& out) {
    out.fill(uint8_t(0));
    if (len > 0 && data == nullptr)
        return false;
#ifdef _WIN32
    if (len > static_cast<size_t>(ULONG_MAX))
        return false;

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    DWORD digestLen = 0, objLen = 0, resultLen = 0;
    NTSTATUS st = BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(st))
        return false;

    st = BCryptGetProperty(hAlg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&digestLen),
                           sizeof(digestLen), &resultLen, 0);
    if (!BCRYPT_SUCCESS(st) || digestLen != out.size()) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }

    st = BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen),
                           sizeof(objLen), &resultLen, 0);
    if (!BCRYPT_SUCCESS(st)) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }

    std::vector<uint8_t> obj(objLen);
    st = BCryptCreateHash(hAlg, &hHash, obj.data(), static_cast<ULONG>(objLen), nullptr, 0, 0);
    if (!BCRYPT_SUCCESS(st)) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }

    if (len > 0) {
        st = BCryptHashData(hHash, const_cast<PUCHAR>(data), static_cast<ULONG>(len), 0);
    }
    if (BCRYPT_SUCCESS(st)) {
        st = BCryptFinishHash(hHash, out.data(), static_cast<ULONG>(out.size()), 0);
    }

    BCryptDestroyHash(hHash);
    BCryptCloseAlgorithmProvider(hAlg, 0);
    if (!BCRYPT_SUCCESS(st)) {
        out.fill(uint8_t(0));
        return false;
    }
    return true;
#else
    unsigned int hashLen = 0;
    if (EVP_Digest(data, len, out.data(), &hashLen, EVP_sha256(), nullptr) != 1 || hashLen != 32) {
        out.fill(uint8_t(0));
        return false;
    }
    return true;
#endif
}

// === RIPEMD-160 Implementation ===
// Windows BCrypt doesn't support RIPEMD-160, so we implement it manually
// This is required for proper Bitcoin address generation (Hash160 = RIPEMD160(SHA256(data)))

static uint32_t RIPEMD160_F(uint32_t x, uint32_t y, uint32_t z, int round) {
    if (round < 16)
        return x ^ y ^ z;
    if (round < 32)
        return (x & y) | (~x & z);
    if (round < 48)
        return (x | ~y) ^ z;
    if (round < 64)
        return (x & z) | (y & ~z);
    return x ^ (y | ~z);
}

static uint32_t RIPEMD160_ROL(uint32_t value, int bits) {
    return (value << bits) | (value >> (32 - bits));
}

bool RIPEMD160(const uint8_t* data, size_t len, std::array<uint8_t, 20>& out) {
    out.fill(uint8_t(0));
    if (len > 0 && data == nullptr) {
        return false;
    }
    // The padding encodes the message length in bits; reject inputs that would
    // overflow the 64-bit bit counter.
    if (len > static_cast<size_t>(UINT64_MAX) / 8) {
        return false;
    }

    // RIPEMD-160 constants
    static const uint32_t KL[5] = {0x00000000, 0x5A827999, 0x6ED9EBA1, 0x8F1BBCDC, 0xA953FD4E};
    static const uint32_t KR[5] = {0x50A28BE6, 0x5C4DD124, 0x6D703EF3, 0x7A6D76E9, 0x00000000};

    static const int RL[80] = {0, 1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15,
                               7, 4,  13, 1,  10, 6,  15, 3,  12, 0, 9,  5,  2,  14, 11, 8,
                               3, 10, 14, 4,  9,  15, 8,  1,  2,  7, 0,  6,  13, 11, 5,  12,
                               1, 9,  11, 10, 0,  8,  12, 4,  13, 3, 7,  15, 14, 5,  6,  2,
                               4, 0,  5,  9,  7,  12, 2,  10, 14, 1, 3,  8,  11, 6,  15, 13};

    static const int RR[80] = {5,  14, 7,  0, 9, 2,  11, 4,  13, 6,  15, 8,  1,  10, 3,  12,
                               6,  11, 3,  7, 0, 13, 5,  10, 14, 15, 8,  12, 4,  9,  1,  2,
                               15, 5,  1,  3, 7, 14, 6,  9,  11, 8,  12, 2,  10, 0,  4,  13,
                               8,  6,  4,  1, 3, 11, 15, 0,  5,  12, 2,  13, 9,  7,  10, 14,
                               12, 15, 10, 4, 1, 5,  8,  7,  6,  2,  13, 14, 0,  3,  9,  11};

    static const int SL[80] = {11, 14, 15, 12, 5,  8,  7,  9,  11, 13, 14, 15, 6,  7,  9,  8,
                               7,  6,  8,  13, 11, 9,  7,  15, 7,  12, 15, 9,  11, 7,  13, 12,
                               11, 13, 6,  7,  14, 9,  13, 15, 14, 8,  13, 6,  5,  12, 7,  5,
                               11, 12, 14, 15, 14, 15, 9,  8,  9,  14, 5,  6,  8,  6,  5,  12,
                               9,  15, 5,  11, 6,  8,  13, 12, 5,  12, 13, 14, 11, 8,  5,  6};

    static const int SR[80] = {8,  9,  9,  11, 13, 15, 15, 5,  7,  7,  8,  11, 14, 14, 12, 6,
                               9,  13, 15, 7,  12, 8,  9,  11, 7,  7,  12, 7,  6,  15, 13, 11,
                               9,  7,  15, 11, 8,  6,  6,  14, 12, 13, 5,  14, 13, 13, 7,  5,
                               15, 5,  8,  11, 14, 14, 6,  14, 6,  9,  12, 9,  12, 5,  15, 8,
                               8,  5,  12, 9,  12, 5,  14, 6,  8,  13, 6,  5,  15, 13, 11, 11};

    // Initialize state
    uint32_t h0 = 0x67452301;
    uint32_t h1 = 0xEFCDAB89;
    uint32_t h2 = 0x98BADCFE;
    uint32_t h3 = 0x10325476;
    uint32_t h4 = 0xC3D2E1F0;

    // Prepare message with padding
    uint64_t bit_len = len * 8;
    size_t new_len = len + 1;
    while (new_len % 64 != 56)
        new_len++;

    std::vector<uint8_t> padded(new_len + 8);
    // The padded buffer mirrors the (potentially secret) input, e.g. private
    // keys being hashed; zeroize it when the function returns.
    ScopedWipe wipe_padded(padded);
    if (len > 0) {
        std::memcpy(padded.data(), data, len);
    }
    padded[len] = 0x80;

    // Append length in little-endian
    for (size_t i = 0; i < 8; ++i) {
        padded[new_len + i] = static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFu);
    }

    // Process blocks
    for (size_t block = 0; block < padded.size(); block += 64) {
        uint32_t X[16];
        for (size_t i = 0; i < 16; ++i) {
            const size_t word_offset = block + (i * 4);
            X[i] = static_cast<uint32_t>(padded[word_offset]) |
                   (static_cast<uint32_t>(padded[word_offset + 1]) << 8) |
                   (static_cast<uint32_t>(padded[word_offset + 2]) << 16) |
                   (static_cast<uint32_t>(padded[word_offset + 3]) << 24);
        }

        // Left line
        uint32_t AL = h0, BL = h1, CL = h2, DL = h3, EL = h4;
        // Right line
        uint32_t AR = h0, BR = h1, CR = h2, DR = h3, ER = h4;

        // 80 rounds
        for (int i = 0; i < 80; i++) {
            // Left line
            uint32_t TL = AL + RIPEMD160_F(BL, CL, DL, i) + X[RL[i]] + KL[i / 16];
            TL = RIPEMD160_ROL(TL, SL[i]) + EL;
            AL = EL;
            EL = DL;
            DL = RIPEMD160_ROL(CL, 10);
            CL = BL;
            BL = TL;

            // Right line
            uint32_t TR = AR + RIPEMD160_F(BR, CR, DR, 79 - i) + X[RR[i]] + KR[i / 16];
            TR = RIPEMD160_ROL(TR, SR[i]) + ER;
            AR = ER;
            ER = DR;
            DR = RIPEMD160_ROL(CR, 10);
            CR = BR;
            BR = TR;
        }

        // Update state
        uint32_t T = h1 + CL + DR;
        h1 = h2 + DL + ER;
        h2 = h3 + EL + AR;
        h3 = h4 + AL + BR;
        h4 = h0 + BL + CR;
        h0 = T;
    }

    // Output hash in little-endian
    for (size_t i = 0; i < 4; ++i) {
        out[i] = static_cast<uint8_t>((h0 >> (i * 8)) & 0xFFu);
        out[i + 4] = static_cast<uint8_t>((h1 >> (i * 8)) & 0xFFu);
        out[i + 8] = static_cast<uint8_t>((h2 >> (i * 8)) & 0xFFu);
        out[i + 12] = static_cast<uint8_t>((h3 >> (i * 8)) & 0xFFu);
        out[i + 16] = static_cast<uint8_t>((h4 >> (i * 8)) & 0xFFu);
    }

    return true;
}

// === Keccak-256 Implementation ===
// Ethereum uses Keccak-256 (not SHA3-256), which is the original Keccak submission before NIST
// standardization

static const uint64_t KECCAK_ROUND_CONSTANTS[24] = {
    0x0000000000000001ULL, 0x0000000000008082ULL, 0x800000000000808AULL, 0x8000000080008000ULL,
    0x000000000000808BULL, 0x0000000080000001ULL, 0x8000000080008081ULL, 0x8000000000008009ULL,
    0x000000000000008AULL, 0x0000000000000088ULL, 0x0000000080008009ULL, 0x000000008000000AULL,
    0x000000008000808BULL, 0x800000000000008BULL, 0x8000000000008089ULL, 0x8000000000008003ULL,
    0x8000000000008002ULL, 0x8000000000000080ULL, 0x000000000000800AULL, 0x800000008000000AULL,
    0x8000000080008081ULL, 0x8000000000008080ULL, 0x0000000080000001ULL, 0x8000000080008008ULL};

static inline uint64_t ROTL64(uint64_t x, int n) {
    return (x << n) | (x >> (64 - n));
}

static void Keccak_f1600(uint64_t state[25]) {
    static const int r[24] = {1,  3,  6,  10, 15, 21, 28, 36, 45, 55, 2,  14,
                              27, 41, 56, 8,  25, 43, 62, 18, 39, 61, 20, 44};

    for (int round = 0; round < 24; round++) {
        // Theta step
        uint64_t C[5];
        for (int i = 0; i < 5; i++) {
            C[i] = state[i] ^ state[i + 5] ^ state[i + 10] ^ state[i + 15] ^ state[i + 20];
        }
        for (int i = 0; i < 5; i++) {
            uint64_t D = C[(i + 4) % 5] ^ ROTL64(C[(i + 1) % 5], 1);
            for (int j = 0; j < 5; j++) {
                state[i + 5 * j] ^= D;
            }
        }

        // Rho and Pi steps
        uint64_t B[25];
        B[0] = state[0];
        int pi_x = 1, pi_y = 0;
        for (int i = 0; i < 24; i++) {
            int pi_index = pi_x + 5 * pi_y;
            B[pi_y + 5 * ((2 * pi_x + 3 * pi_y) % 5)] = ROTL64(state[pi_index], r[i]);
            int temp = pi_x;
            pi_x = pi_y;
            pi_y = (2 * temp + 3 * pi_y) % 5;
        }

        // Chi step
        for (int j = 0; j < 5; j++) {
            uint64_t temp[5];
            for (int i = 0; i < 5; i++) {
                temp[i] = B[i + 5 * j];
            }
            for (int i = 0; i < 5; i++) {
                state[i + 5 * j] = temp[i] ^ ((~temp[(i + 1) % 5]) & temp[(i + 2) % 5]);
            }
        }

        // Iota step
        state[0] ^= KECCAK_ROUND_CONSTANTS[round];
    }
}

bool Keccak256(const uint8_t* data, size_t len, std::array<uint8_t, 32>& out) {
    out.fill(uint8_t(0));
    if (len > 0 && data == nullptr) {
        return false;
    }

    // Keccak-256 uses rate = 1088 bits (136 bytes), capacity = 512 bits
    const size_t rate = 136;
    const size_t rate_in_words = rate / 8;

    // Initialize state to all zeros
    uint64_t state[25] = {0};

    // Absorb phase
    size_t block_count = 0;
    while (len >= rate) {
        // XOR input block into state (little-endian)
        for (size_t i = 0; i < rate_in_words; i++) {
            uint64_t word = 0;
            for (size_t j = 0; j < 8; j++) {
                word |= static_cast<uint64_t>(data[block_count * rate + i * 8 + j]) << (j * 8);
            }
            state[i] ^= word;
        }
        Keccak_f1600(state);
        len -= rate;
        block_count++;
    }

    // Pad and process final block
    // Keccak-256 uses pad10*1 padding: append 0x01, then zeros, then 0x80
    uint8_t last_block[136] = {0};
    size_t offset = block_count * rate;
    if (len > 0) {
        std::memcpy(last_block, data + offset, len);
    }

    // Append padding: 0x01 for Keccak (not 0x06 for SHA3)
    last_block[len] = 0x01;
    last_block[rate - 1] |= 0x80;

    // XOR final block into state
    for (size_t i = 0; i < rate_in_words; i++) {
        uint64_t word = 0;
        for (size_t j = 0; j < 8; j++) {
            word |= static_cast<uint64_t>(last_block[i * 8 + j]) << (j * 8);
        }
        state[i] ^= word;
    }
    Keccak_f1600(state);

    // Squeeze phase - extract first 256 bits (32 bytes)
    for (size_t i = 0; i < 4; i++) {
        for (size_t j = 0; j < 8; j++) {
            out[i * 8 + j] = static_cast<uint8_t>(state[i] >> (j * 8));
        }
    }

    // The state and the final block contain the (potentially secret) message.
    SecureClear(state, sizeof(state));
    SecureClear(last_block, sizeof(last_block));

    return true;
}

bool HMAC_SHA256(const std::vector<uint8_t>& key, const uint8_t* data, size_t data_len,
                 std::vector<uint8_t>& out) {
    out.clear();
    if (key.size() > static_cast<size_t>(INT_MAX) || data_len > static_cast<size_t>(INT_MAX) ||
        (data_len > 0 && data == nullptr)) {
        return false;
    }
#ifdef _WIN32
    return BCryptHmac(BCRYPT_SHA256_ALGORITHM, 32, key.data(), key.size(), data, data_len, out);
#else
    static const uint8_t empty_input = 0;
    const uint8_t* input = data_len > 0 ? data : &empty_input;
    std::array<uint8_t, EVP_MAX_MD_SIZE> digest{};
    unsigned int out_len = 0;
    if (HMAC(EVP_sha256(), key.empty() ? nullptr : key.data(), static_cast<int>(key.size()), input,
             static_cast<int>(data_len), digest.data(), &out_len) == nullptr ||
        out_len != 32) {
        SecureClear(digest.data(), digest.size());
        return false;
    }
    out.assign(digest.data(), digest.data() + out_len);
    SecureClear(digest.data(), digest.size());
    return true;
#endif
}

bool HMAC_SHA512(const std::vector<uint8_t>& key, const uint8_t* data, size_t data_len,
                 std::vector<uint8_t>& out) {
    out.clear();
    if (key.size() > static_cast<size_t>(INT_MAX) || data_len > static_cast<size_t>(INT_MAX) ||
        (data_len > 0 && data == nullptr)) {
        return false;
    }
#ifdef _WIN32
    return BCryptHmac(BCRYPT_SHA512_ALGORITHM, 64, key.data(), key.size(), data, data_len, out);
#else
    static const uint8_t empty_input = 0;
    const uint8_t* input = data_len > 0 ? data : &empty_input;
    std::array<uint8_t, EVP_MAX_MD_SIZE> digest{};
    unsigned int out_len = 0;
    if (HMAC(EVP_sha512(), key.empty() ? nullptr : key.data(), static_cast<int>(key.size()), input,
             static_cast<int>(data_len), digest.data(), &out_len) == nullptr ||
        out_len != 64) {
        SecureClear(digest.data(), digest.size());
        return false;
    }
    out.assign(digest.data(), digest.data() + out_len);
    SecureClear(digest.data(), digest.size());
    return true;
#endif
}

// === Key Derivation Functions ===
static bool PBKDF2_Derive(const std::string& password, const uint8_t* salt, size_t salt_len,
                          uint32_t iterations, std::vector<uint8_t>& out_key, size_t dk_len,
                          bool use_sha512) {
    out_key.clear();
    if (dk_len == 0 || dk_len > static_cast<size_t>(INT_MAX) || iterations == 0 ||
        password.size() > static_cast<size_t>(INT_MAX) || salt_len > static_cast<size_t>(INT_MAX) ||
        (salt_len > 0 && salt == nullptr)) {
        return false;
    }

#ifdef _WIN32
    if (dk_len > static_cast<size_t>(ULONG_MAX) ||
        password.size() > static_cast<size_t>(ULONG_MAX) ||
        salt_len > static_cast<size_t>(ULONG_MAX)) {
        return false;
    }

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    NTSTATUS st = BCryptOpenAlgorithmProvider(
        &hAlg, use_sha512 ? BCRYPT_SHA512_ALGORITHM : BCRYPT_SHA256_ALGORITHM, nullptr,
        BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (!BCRYPT_SUCCESS(st)) {
        return false;
    }

    std::vector<uint8_t> derived_key(dk_len, 0);
    st = BCryptDeriveKeyPBKDF2(
        hAlg,
        password.empty() ? nullptr : reinterpret_cast<PUCHAR>(const_cast<char*>(password.data())),
        static_cast<ULONG>(password.size()), salt_len > 0 ? const_cast<PUCHAR>(salt) : nullptr,
        static_cast<ULONG>(salt_len), iterations, derived_key.data(),
        static_cast<ULONG>(derived_key.size()), 0);
    BCryptCloseAlgorithmProvider(hAlg, 0);

    if (!BCRYPT_SUCCESS(st)) {
        SecureWipeVector(derived_key);
        return false;
    }

    out_key = std::move(derived_key);
    return true;
#else
    if (iterations > static_cast<uint32_t>(INT_MAX)) {
        return false;
    }
    const EVP_MD* md = use_sha512 ? EVP_sha512() : EVP_sha256();
    std::vector<uint8_t> derived_key(dk_len, 0);
    if (PKCS5_PBKDF2_HMAC(password.c_str(), static_cast<int>(password.size()), salt,
                          static_cast<int>(salt_len), static_cast<int>(iterations), md,
                          static_cast<int>(dk_len), derived_key.data()) != 1) {
        SecureWipeVector(derived_key);
        return false;
    }
    out_key = std::move(derived_key);
    return true;
#endif
}

bool PBKDF2_HMAC_SHA256(const std::string& password, const uint8_t* salt, size_t salt_len,
                        uint32_t iterations, std::vector<uint8_t>& out_key, size_t dk_len) {
    return PBKDF2_Derive(password, salt, salt_len, iterations, out_key, dk_len, false);
}

bool PBKDF2_HMAC_SHA512(const std::string& password, const uint8_t* salt, size_t salt_len,
                        uint32_t iterations, std::vector<uint8_t>& out_key, size_t dk_len) {
    return PBKDF2_Derive(password, salt, salt_len, iterations, out_key, dk_len, true);
}

// === Windows DPAPI Functions ===
bool DPAPI_Protect(const std::vector<uint8_t>& plaintext, const std::string& entropy_str,
                   std::vector<uint8_t>& ciphertext) {
#ifdef _WIN32
    DATA_BLOB in{}, out{}, entropy{};
    std::vector<BYTE> mutable_plaintext(plaintext.begin(), plaintext.end());
    std::vector<BYTE> mutable_entropy(entropy_str.begin(), entropy_str.end());

    in.pbData = mutable_plaintext.empty() ? nullptr : mutable_plaintext.data();
    in.cbData = static_cast<DWORD>(mutable_plaintext.size());
    entropy.pbData = mutable_entropy.empty() ? nullptr : mutable_entropy.data();
    entropy.cbData = static_cast<DWORD>(mutable_entropy.size());

    if (!CryptProtectData(&in, L"seed", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                          &out)) {
        SecureClear(mutable_plaintext.data(), mutable_plaintext.size());
        SecureClear(mutable_entropy.data(), mutable_entropy.size());
        return false;
    }

    ciphertext.assign(out.pbData, out.pbData + out.cbData);
    LocalFree(out.pbData);
    // Local copies hold the plaintext/entropy: zeroize before they go out of
    // scope so the secret is not left in freed heap memory.
    SecureClear(mutable_plaintext.data(), mutable_plaintext.size());
    SecureClear(mutable_entropy.data(), mutable_entropy.size());
    return true;
#else
    (void)plaintext;
    (void)entropy_str;
    (void)ciphertext;
    return false;
#endif
}

bool DPAPI_Unprotect(const std::vector<uint8_t>& ciphertext, const std::string& entropy_str,
                     std::vector<uint8_t>& plaintext) {
#ifdef _WIN32
    DATA_BLOB in{}, out{}, entropy{};
    std::vector<BYTE> mutable_ciphertext(ciphertext.begin(), ciphertext.end());
    std::vector<BYTE> mutable_entropy(entropy_str.begin(), entropy_str.end());

    in.pbData = mutable_ciphertext.empty() ? nullptr : mutable_ciphertext.data();
    in.cbData = static_cast<DWORD>(mutable_ciphertext.size());
    entropy.pbData = mutable_entropy.empty() ? nullptr : mutable_entropy.data();
    entropy.cbData = static_cast<DWORD>(mutable_entropy.size());

    if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                            &out)) {
        SecureClear(mutable_ciphertext.data(), mutable_ciphertext.size());
        SecureClear(mutable_entropy.data(), mutable_entropy.size());
        return false;
    }

    plaintext.assign(out.pbData, out.pbData + out.cbData);
    SecureClear(out.pbData, out.cbData);
    LocalFree(out.pbData);
    // Zeroize our local input/entropy copies before returning.
    SecureClear(mutable_ciphertext.data(), mutable_ciphertext.size());
    SecureClear(mutable_entropy.data(), mutable_entropy.size());
    return true;
#else
    (void)ciphertext;
    (void)entropy_str;
    (void)plaintext;
    return false;
#endif
}

// === BIP-39 Cryptographic Functions ===
// Structural integrity checks for the BIP-39 wordlist: exactly 2048 entries,
// strictly increasing (sorted and unique), lowercase ASCII only, 3-8
// characters. Rejects truncated or tampered wordlist files before they can
// influence mnemonic generation or validation. The official English list
// satisfies all of these properties.
static bool IsValidBIP39Wordlist(const std::vector<std::string>& wordlist) {
    if (wordlist.size() != 2048) {
        return false;
    }
    for (size_t i = 0; i < wordlist.size(); ++i) {
        const std::string& word = wordlist[i];
        if (word.size() < 3 || word.size() > 8) {
            return false;
        }
        for (char c : word) {
            if (c < 'a' || c > 'z') {
                return false;
            }
        }
        if (i > 0 && !(wordlist[i - 1] < word)) {
            return false;
        }
    }
    return true;
}

bool LoadBIP39Wordlist(std::vector<std::string>& wordlist) {
    wordlist.clear();

    // Build list of possible paths - order matters (most likely first)
    std::vector<std::string> possiblePaths;

    // On Windows and Linux, try executable-relative paths first
#ifdef _WIN32
    char exePath[MAX_PATH] = {0};
    DWORD pathLen = GetModuleFileNameA(nullptr, exePath, MAX_PATH);

    if (pathLen > 0 && pathLen < MAX_PATH) {
        std::filesystem::path binPath(exePath);
        std::filesystem::path exeDir = binPath.parent_path();

        // For installed app: C:\Program Files\CriptoGualet\bin\CriptoGualetQt.exe
        // Assets at: C:\Program Files\CriptoGualet\bin\assets\bip39\english.txt
        possiblePaths.push_back((exeDir / "assets" / "bip39" / "english.txt").string());

        // For installed app variant: assets might be one level up
        // C:\Program Files\CriptoGualet\assets\bip39\english.txt
        possiblePaths.push_back(
            (exeDir.parent_path() / "assets" / "bip39" / "english.txt").string());

        // For development: exe in build/bin, assets in project root
        possiblePaths.push_back(
            (exeDir.parent_path().parent_path() / "assets" / "bip39" / "english.txt").string());

        // For development: exe in build/bin/Release or build/bin/Debug
        possiblePaths.push_back(
            (exeDir.parent_path().parent_path().parent_path() / "assets" / "bip39" / "english.txt")
                .string());
    }
#elif defined(__APPLE__)
    char exePath[PATH_MAX];
    uint32_t exePathSize = sizeof(exePath);
    if (_NSGetExecutablePath(exePath, &exePathSize) == 0) {
        std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();

        // Installed app bundle: CriptoGualetQt.app/Contents/Resources/assets/bip39/english.txt
        possiblePaths.push_back(
            (exeDir.parent_path() / "Resources" / "assets" / "bip39" / "english.txt").string());

        // Alternate bundle/binary-adjacent layout
        possiblePaths.push_back((exeDir / "assets" / "bip39" / "english.txt").string());

        // Development path: out/build/macos-dbg/bin/CriptoGualetQt.app/Contents/MacOS/...
        possiblePaths.push_back(
            (exeDir.parent_path().parent_path().parent_path().parent_path().parent_path() /
             "assets" / "bip39" / "english.txt")
                .string());
    }
#else
    char exePath[1024];
    ssize_t len = readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
    if (len != -1) {
        exePath[len] = '\0';
        std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();

        // Installed path: /usr/bin/CriptoGualetQt -> /usr/bin/assets/bip39/english.txt
        possiblePaths.push_back((exeDir / "assets" / "bip39" / "english.txt").string());

        // Development path: out/build/linux-dbg/bin/CriptoGualetQt -> assets/bip39/english.txt
        // (project root)
        possiblePaths.push_back(
            (exeDir.parent_path().parent_path() / "assets" / "bip39" / "english.txt").string());
    }
#endif

    // Environment variable override (highest priority if set)
#pragma warning(push)
#pragma warning(disable : 4996)  // Suppress getenv warning
    if (const char* env = std::getenv("BIP39_WORDLIST")) {
        // Insert at beginning for highest priority
        possiblePaths.insert(possiblePaths.begin(), env);
    }
#pragma warning(pop)

    // Fallback paths for development/testing (relative to CWD)
    possiblePaths.push_back("assets/bip39/english.txt");
    possiblePaths.push_back("src/assets/bip39/english.txt");
    possiblePaths.push_back("../assets/bip39/english.txt");
    possiblePaths.push_back("../src/assets/bip39/english.txt");
    possiblePaths.push_back("../../assets/bip39/english.txt");
    possiblePaths.push_back("../../../assets/bip39/english.txt");
    possiblePaths.push_back("../../../../assets/bip39/english.txt");
    possiblePaths.push_back("../../../../../assets/bip39/english.txt");

    // Try each path
    for (const auto& path : possiblePaths) {
        if (path.empty())
            continue;

        // Check if path exists before trying to open
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) {
            continue;  // Skip non-existent paths silently
        }

        std::ifstream f(path, std::ios::binary);
        if (f.is_open()) {
            std::string line;
            while (std::getline(f, line)) {
                // Trim whitespace/newlines
                while (!line.empty() && (std::isspace(static_cast<unsigned char>(line.back())) ||
                                         line.back() == '\r' || line.back() == '\n')) {
                    line.pop_back();
                }
                size_t start = 0;
                while (start < line.size() &&
                       std::isspace(static_cast<unsigned char>(line[start]))) {
                    start++;
                }
                if (start < line.size()) {
                    wordlist.push_back(line.substr(start));
                }
            }
            f.close();

            if (IsValidBIP39Wordlist(wordlist)) {
                // Successfully loaded a structurally valid wordlist
                return true;
            }
            // Wrong contents - try next path
            wordlist.clear();
        }
    }

    return false;
}

bool GenerateEntropy(size_t bits, std::vector<uint8_t>& out) {
    if (bits % 32 != 0 || bits < 128 || bits > 256)
        return false;
    out.assign(bits / 8, 0);
    return RandBytes(out.data(), out.size());
}

bool MnemonicFromEntropy(const std::vector<uint8_t>& entropy,
                         const std::vector<std::string>& wordlist,
                         std::vector<std::string>& outMnemonic) {
    if (wordlist.size() != 2048 || entropy.size() < 16 || entropy.size() > 32 ||
        entropy.size() % 4 != 0) {
        return false;
    }
    const size_t ENT = entropy.size() * 8;
    const size_t CS = ENT / 32;
    const size_t MS = ENT + CS;
    const size_t words = MS / 11;

    std::array<uint8_t, 32> hash{};
    if (!SHA256(entropy.data(), entropy.size(), hash))
        return false;

    std::vector<int> bits;
    bits.reserve(MS);
    for (uint8_t b : entropy)
        for (int i = 7; i >= 0; --i)
            bits.push_back((b >> i) & 1);
    for (size_t i = 0; i < CS; ++i) {
        size_t byteIdx = i / 8;
        int bitInByte = 7 - (i % 8);
        int bit = (hash[byteIdx] >> bitInByte) & 1;
        bits.push_back(bit);
    }
    // Checksum bits captured: discard the hash, it mirrors the entropy.
    SecureClear(hash.data(), hash.size());

    outMnemonic.clear();
    outMnemonic.reserve(words);
    for (size_t i = 0; i < words; ++i) {
        uint32_t idx = 0;
        for (size_t j = 0; j < 11; ++j)
            idx = (idx << 1) | static_cast<uint32_t>(bits[i * 11 + j]);
        outMnemonic.push_back(wordlist[idx]);
    }
    // The bit vector mirrors the wallet entropy.
    SecureClear(bits.data(), bits.size() * sizeof(bits[0]));
    return outMnemonic.size() == words;
}

bool ValidateMnemonic(const std::vector<std::string>& mnemonic,
                      const std::vector<std::string>& wordlist) {
    if (wordlist.size() != 2048)
        return false;
    const size_t n = mnemonic.size();
    if (!(n == 12 || n == 15 || n == 18 || n == 21 || n == 24))
        return false;

    // Build bitstream from word indices
    std::vector<int> bits;
    bits.reserve(n * 11);
    for (const auto& w : mnemonic) {
        auto it = std::lower_bound(wordlist.begin(), wordlist.end(), w);
        if (it == wordlist.end() || *it != w) {
            // word not in list
            SecureClear(bits.data(), bits.size() * sizeof(bits[0]));
            return false;
        }
        uint32_t idx = static_cast<uint32_t>(std::distance(wordlist.begin(), it));
        // push 11 bits
        for (int i = 10; i >= 0; --i)
            bits.push_back((idx >> i) & 1);
    }

    const size_t MS = n * 11;
    const size_t ENT = (MS * 32) / 33;  // ENT = MS * 32/33
    const size_t CS = MS - ENT;

    // Rebuild entropy
    std::vector<uint8_t> entropy(ENT / 8, 0);
    for (size_t i = 0; i < ENT; ++i) {
        size_t byteIdx = i / 8;
        entropy[byteIdx] = static_cast<uint8_t>((entropy[byteIdx] << 1) | bits[i]);
    }
    // Compute hash and compare checksum bits
    std::array<uint8_t, 32> hash{};
    if (!SHA256(entropy.data(), entropy.size(), hash)) {
        SecureWipeVector(entropy);
        SecureClear(bits.data(), bits.size() * sizeof(bits[0]));
        return false;
    }

    bool valid = true;
    for (size_t i = 0; i < CS; ++i) {
        size_t bitIdx = ENT + i;
        const int expected = bits[bitIdx];
        size_t byteIdx = i / 8;
        int bitInByte = 7 - (i % 8);
        const int actual = (hash[byteIdx] >> bitInByte) & 1;
        if (expected != actual) {
            valid = false;
            break;
        }
    }

    // The reconstructed entropy and bit vector are the wallet seed material.
    SecureWipeVector(entropy);
    SecureClear(bits.data(), bits.size() * sizeof(bits[0]));
    SecureClear(hash.data(), hash.size());
    return valid;
}

bool BIP39_SeedFromMnemonic(const std::vector<std::string>& mnemonic, const std::string& passphrase,
                            std::array<uint8_t, 64>& outSeed) {
    outSeed.fill(uint8_t(0));
    const size_t word_count = mnemonic.size();
    if (!(word_count == 12 || word_count == 15 || word_count == 18 || word_count == 21 ||
          word_count == 24)) {
        return false;
    }

    std::ostringstream oss;
    for (size_t i = 0; i < mnemonic.size(); ++i) {
        if (i)
            oss << ' ';
        oss << mnemonic[i];
    }
    std::string sentence = oss.str();
    std::string salt_str = std::string("mnemonic") + passphrase;

    std::vector<uint8_t> dk;
    bool ok = PBKDF2_HMAC_SHA512(sentence, reinterpret_cast<const uint8_t*>(salt_str.data()),
                                 salt_str.size(), 2048, dk, 64);
    if (ok && dk.size() == outSeed.size()) {
        std::memcpy(outSeed.data(), dk.data(), outSeed.size());
    } else {
        ok = false;
        outSeed.fill(uint8_t(0));
    }

    SecureWipeString(sentence);
    SecureWipeString(salt_str);
    SecureWipeVector(dk);
    return ok;
}

// === Utility Functions ===
bool ConstantTimeEquals(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    if (a.empty()) {
        return true;
    }
#ifdef _WIN32
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        diff = static_cast<uint8_t>(diff | (a[i] ^ b[i]));
    }
    return diff == 0;
#else
    return CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0;
#endif
}

// === Memory Security Functions ===
#ifdef SecureZeroMemory
#undef SecureZeroMemory
#endif

void SecureClear(void* ptr, size_t size) {
    if (!ptr || size == 0)
        return;

#ifdef _WIN32
    RtlSecureZeroMemory(ptr, size);
#else
    OPENSSL_cleanse(ptr, size);
#endif
}

void SecureWipeVector(std::vector<uint8_t>& vec) {
    if (!vec.empty()) {
        SecureClear(vec.data(), vec.size());
        vec.clear();
        vec.shrink_to_fit();
    }
}

void SecureWipeString(std::string& str) {
    if (!str.empty()) {
        SecureClear(&str[0], str.size());
        str.clear();
        str.shrink_to_fit();
    }
}

void SecureWipeMnemonic(std::vector<std::string>& mnemonic) {
    for (auto& word : mnemonic) {
        SecureWipeString(word);
    }
    mnemonic.clear();
}

void SecureWipeExtendedKey(BIP32ExtendedKey& key) {
    SecureWipeVector(key.chainCode);
    SecureWipeVector(key.key);
    key.depth = 0;
    key.fingerprint = 0;
    key.childNumber = 0;
    key.isPrivate = false;
}

// === Secure Key Derivation ===
bool DeriveWalletKey(const std::string& password, const std::vector<uint8_t>& salt,
                     std::vector<uint8_t>& derived_key, size_t key_length) {
    if (password.empty() || salt.size() < 16 || key_length < 32) {
        return false;
    }

    const uint32_t iterations = GetPolicy().kdf_iterations;
    if (!IsSaneIterationCount(iterations)) {
        return false;
    }
    return PBKDF2_HMAC_SHA512(password, salt.data(), salt.size(), iterations, derived_key,
                              key_length);
}

bool DeriveDBEncryptionKey(const std::string& password, const std::vector<uint8_t>& salt,
                           std::vector<uint8_t>& db_key) {
    return DeriveWalletKey(password, salt, db_key, 32);  // 256-bit key for database
}

// === AES-GCM Encryption/Decryption ===
bool AES_GCM_Encrypt(const std::vector<uint8_t>& key, const std::vector<uint8_t>& plaintext,
                     const std::vector<uint8_t>& aad, std::vector<uint8_t>& ciphertext,
                     std::vector<uint8_t>& iv, std::vector<uint8_t>& tag) {
    ciphertext.clear();
    iv.clear();
    tag.clear();

    // Algorithm choice is a policy decision, not a feature-code decision.
    if (GetPolicy().aead != "AES-256-GCM" || key.size() != kAes256KeySize) {
        return false;
    }

    // Fresh 96-bit random nonce for every message (NIST SP 800-38D §8.2.1).
    // GCM fails catastrophically on nonce reuse, so the nonce must never be
    // derived from state that can repeat. With random 96-bit nonces the
    // birthday bound limits a single key to ~2^32 messages; the wallet's
    // per-key volumes are orders of magnitude below that.
    iv.resize(kGcmIvSize);
    if (!RandBytes(iv.data(), iv.size())) {
        SecureWipeVector(iv);
        return false;
    }

    auto fail = [&]() -> bool {
        SecureWipeVector(ciphertext);
        SecureWipeVector(iv);
        SecureWipeVector(tag);
        return false;
    };

#ifdef _WIN32
    if (plaintext.size() > static_cast<size_t>(ULONG_MAX) ||
        aad.size() > static_cast<size_t>(ULONG_MAX)) {
        return fail();
    }

    std::vector<uint8_t> chain_mode(sizeof(BCRYPT_CHAIN_MODE_GCM));
    std::memcpy(chain_mode.data(), BCRYPT_CHAIN_MODE_GCM, chain_mode.size());

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;

    NTSTATUS st = BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(st)) {
        return fail();
    }

    st = BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE, chain_mode.data(),
                           static_cast<ULONG>(chain_mode.size()), 0);
    if (!BCRYPT_SUCCESS(st)) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return fail();
    }

    st = BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0, const_cast<PUCHAR>(key.data()),
                                    static_cast<ULONG>(key.size()), 0);
    if (!BCRYPT_SUCCESS(st)) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return fail();
    }

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth_info;
    BCRYPT_INIT_AUTH_MODE_INFO(auth_info)
    auth_info.pbNonce = iv.data();
    auth_info.cbNonce = static_cast<ULONG>(iv.size());
    auth_info.pbAuthData = aad.empty() ? nullptr : const_cast<PUCHAR>(aad.data());
    auth_info.cbAuthData = static_cast<ULONG>(aad.size());

    tag.resize(kGcmTagSize);
    auth_info.pbTag = tag.data();
    auth_info.cbTag = static_cast<ULONG>(tag.size());

    ULONG result_len = 0;
    ciphertext.resize(plaintext.size());

    st = BCryptEncrypt(hKey, plaintext.empty() ? nullptr : const_cast<PUCHAR>(plaintext.data()),
                       static_cast<ULONG>(plaintext.size()), &auth_info, nullptr, 0,
                       ciphertext.empty() ? nullptr : ciphertext.data(),
                       static_cast<ULONG>(ciphertext.size()), &result_len, 0);

    BCryptDestroyKey(hKey);
    BCryptCloseAlgorithmProvider(hAlg, 0);

    if (!BCRYPT_SUCCESS(st) || result_len != plaintext.size()) {
        return fail();
    }
#else
    if (plaintext.size() > static_cast<size_t>(INT_MAX) ||
        aad.size() > static_cast<size_t>(INT_MAX)) {
        return fail();
    }

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return fail();
    }

    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()), nullptr) !=
            1 ||
        EVP_EncryptInit_ex(ctx, nullptr, nullptr, key.data(), iv.data()) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return fail();
    }

    int len = 0;
    int total_len = 0;
    if (!aad.empty() &&
        EVP_EncryptUpdate(ctx, nullptr, &len, aad.data(), static_cast<int>(aad.size())) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return fail();
    }

    ciphertext.resize(plaintext.size() + kGcmTagSize);
    len = 0;
    if (!plaintext.empty()) {
        if (EVP_EncryptUpdate(ctx, ciphertext.data(), &len, plaintext.data(),
                              static_cast<int>(plaintext.size())) != 1) {
            EVP_CIPHER_CTX_free(ctx);
            return fail();
        }
        total_len += len;
    }

    if (EVP_EncryptFinal_ex(ctx, ciphertext.data() + total_len, &len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return fail();
    }
    total_len += len;
    ciphertext.resize(static_cast<size_t>(total_len));

    tag.resize(kGcmTagSize);
    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, static_cast<int>(tag.size()), tag.data()) !=
        1) {
        EVP_CIPHER_CTX_free(ctx);
        return fail();
    }

    EVP_CIPHER_CTX_free(ctx);
#endif
    return true;
}

bool AES_GCM_Decrypt(const std::vector<uint8_t>& key, const std::vector<uint8_t>& ciphertext,
                     const std::vector<uint8_t>& aad, const std::vector<uint8_t>& iv,
                     const std::vector<uint8_t>& tag, std::vector<uint8_t>& plaintext) {
    plaintext.clear();
    if (GetPolicy().aead != "AES-256-GCM" || key.size() != kAes256KeySize ||
        iv.size() != kGcmIvSize || tag.size() != kGcmTagSize) {
        return false;
    }

#ifdef _WIN32
    if (ciphertext.size() > static_cast<size_t>(ULONG_MAX) ||
        aad.size() > static_cast<size_t>(ULONG_MAX)) {
        return false;
    }

    std::vector<uint8_t> chain_mode(sizeof(BCRYPT_CHAIN_MODE_GCM));
    std::memcpy(chain_mode.data(), BCRYPT_CHAIN_MODE_GCM, chain_mode.size());

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;

    NTSTATUS st = BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0);
    if (!BCRYPT_SUCCESS(st)) {
        return false;
    }

    st = BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE, chain_mode.data(),
                           static_cast<ULONG>(chain_mode.size()), 0);
    if (!BCRYPT_SUCCESS(st)) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }

    st = BCryptGenerateSymmetricKey(hAlg, &hKey, nullptr, 0, const_cast<PUCHAR>(key.data()),
                                    static_cast<ULONG>(key.size()), 0);
    if (!BCRYPT_SUCCESS(st)) {
        BCryptCloseAlgorithmProvider(hAlg, 0);
        return false;
    }

    BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO auth_info;
    BCRYPT_INIT_AUTH_MODE_INFO(auth_info)
    auth_info.pbNonce = const_cast<PUCHAR>(iv.data());
    auth_info.cbNonce = static_cast<ULONG>(iv.size());
    auth_info.pbAuthData = aad.empty() ? nullptr : const_cast<PUCHAR>(aad.data());
    auth_info.cbAuthData = static_cast<ULONG>(aad.size());
    auth_info.pbTag = const_cast<PUCHAR>(tag.data());
    auth_info.cbTag = static_cast<ULONG>(tag.size());

    ULONG result_len = 0;
    plaintext.resize(ciphertext.size());

    st = BCryptDecrypt(hKey, ciphertext.empty() ? nullptr : const_cast<PUCHAR>(ciphertext.data()),
                       static_cast<ULONG>(ciphertext.size()), &auth_info, nullptr, 0,
                       plaintext.empty() ? nullptr : plaintext.data(),
                       static_cast<ULONG>(plaintext.size()), &result_len, 0);

    BCryptDestroyKey(hKey);
    BCryptCloseAlgorithmProvider(hAlg, 0);

    if (!BCRYPT_SUCCESS(st) || result_len > ciphertext.size()) {
        SecureWipeVector(plaintext);
        return false;
    }

    plaintext.resize(static_cast<size_t>(result_len));
#else
    if (ciphertext.size() > static_cast<size_t>(INT_MAX) ||
        aad.size() > static_cast<size_t>(INT_MAX)) {
        return false;
    }

    EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return false;
    }

    auto fail = [&]() -> bool {
        EVP_CIPHER_CTX_free(ctx);
        SecureWipeVector(plaintext);
        return false;
    };

    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), nullptr, nullptr, nullptr) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, static_cast<int>(iv.size()), nullptr) !=
            1 ||
        EVP_DecryptInit_ex(ctx, nullptr, nullptr, key.data(), iv.data()) != 1) {
        return fail();
    }

    int len = 0;
    int total_len = 0;
    if (!aad.empty() &&
        EVP_DecryptUpdate(ctx, nullptr, &len, aad.data(), static_cast<int>(aad.size())) != 1) {
        return fail();
    }

    plaintext.resize(ciphertext.size() + kGcmTagSize);
    len = 0;
    if (!ciphertext.empty()) {
        if (EVP_DecryptUpdate(ctx, plaintext.data(), &len, ciphertext.data(),
                              static_cast<int>(ciphertext.size())) != 1) {
            return fail();
        }
        total_len += len;
    }

    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, static_cast<int>(tag.size()),
                            const_cast<uint8_t*>(tag.data())) != 1) {
        return fail();
    }

    if (EVP_DecryptFinal_ex(ctx, plaintext.data() + total_len, &len) <= 0) {
        return fail();
    }
    total_len += len;

    EVP_CIPHER_CTX_free(ctx);
    plaintext.resize(static_cast<size_t>(total_len));
#endif
    return true;
}

// === Database Encryption Functions ===
bool EncryptDBData(const std::vector<uint8_t>& key, const std::vector<uint8_t>& data,
                   std::vector<uint8_t>& encrypted_blob) {
    encrypted_blob.clear();
    if (key.size() != kAes256KeySize || data.empty())
        return false;

    std::vector<uint8_t> ciphertext, iv, tag;
    std::vector<uint8_t> aad;  // No additional authenticated data for DB encryption

    if (!AES_GCM_Encrypt(key, data, aad, ciphertext, iv, tag))
        return false;

    // Format: [IV(12)] + [TAG(16)] + [CIPHERTEXT]
    encrypted_blob.clear();
    encrypted_blob.reserve(iv.size() + tag.size() + ciphertext.size());
    encrypted_blob.insert(encrypted_blob.end(), iv.begin(), iv.end());
    encrypted_blob.insert(encrypted_blob.end(), tag.begin(), tag.end());
    encrypted_blob.insert(encrypted_blob.end(), ciphertext.begin(), ciphertext.end());

    // Clean up sensitive data
    SecureWipeVector(ciphertext);
    SecureWipeVector(iv);
    SecureWipeVector(tag);

    return true;
}

bool DecryptDBData(const std::vector<uint8_t>& key, const std::vector<uint8_t>& encrypted_blob,
                   std::vector<uint8_t>& data) {
    data.clear();
    if (key.size() != kAes256KeySize || encrypted_blob.size() < kGcmIvSize + kGcmTagSize) {
        return false;
    }

    // Extract components: [IV(12)] + [TAG(16)] + [CIPHERTEXT]
    const auto iv_end = encrypted_blob.begin() + static_cast<std::ptrdiff_t>(kGcmIvSize);
    const auto tag_end = iv_end + static_cast<std::ptrdiff_t>(kGcmTagSize);
    std::vector<uint8_t> iv(encrypted_blob.begin(), iv_end);
    std::vector<uint8_t> tag(iv_end, tag_end);
    std::vector<uint8_t> ciphertext(tag_end, encrypted_blob.end());
    std::vector<uint8_t> aad;  // No additional authenticated data

    bool success = AES_GCM_Decrypt(key, ciphertext, aad, iv, tag, data);

    // Clean up
    SecureWipeVector(iv);
    SecureWipeVector(tag);
    SecureWipeVector(ciphertext);

    return success;
}

// === Encrypted Seed Storage ===
//
// v2 envelope layout:
//   magic[8] | version[1] | kdf_id[1] | aead_id[1] | mac_id[1] | reserved[1]
//   | iterations[4, big-endian] | iv[12] | tag[16] | ciphertext[...]
//
// The header is authenticated as AES-GCM AAD and bound into the password
// verifier. v1 blobs remain readable; new writes use v2. This is the
// algorithm-tagged format that lets a future release change KDF/AEAD without
// guessing how an existing record was produced.

namespace {

constexpr uint8_t kSeedEnvelopeMagic[8] = {'C', 'G', 'S', 'E', 'E', 'D', '2', '\0'};
constexpr uint8_t kSeedEnvelopeVersion = 2;
constexpr uint8_t kSeedEnvelopeKdfPbkdf2Sha512 = 1;
constexpr uint8_t kSeedEnvelopeKdfPbkdf2Sha256 = 2;
constexpr uint8_t kSeedEnvelopeAeadAes256Gcm = 1;
constexpr uint8_t kSeedEnvelopeMacHmacSha256 = 1;
constexpr size_t kSeedEnvelopeHeaderSize = 17;

void AppendUint32BigEndian(std::vector<uint8_t>& out, uint32_t value) {
    out.push_back(static_cast<uint8_t>((value >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(value & 0xFF));
}

uint32_t ReadUint32BigEndian(const uint8_t* data) {
    return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
           (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
}

std::vector<uint8_t> BuildSeedEnvelopeHeader(uint32_t iterations) {
    std::vector<uint8_t> header;
    header.reserve(kSeedEnvelopeHeaderSize);
    header.insert(header.end(), std::begin(kSeedEnvelopeMagic), std::end(kSeedEnvelopeMagic));
    header.push_back(kSeedEnvelopeVersion);
    header.push_back(kSeedEnvelopeKdfPbkdf2Sha512);
    header.push_back(kSeedEnvelopeAeadAes256Gcm);
    header.push_back(kSeedEnvelopeMacHmacSha256);
    header.push_back(0);  // reserved
    AppendUint32BigEndian(header, iterations);
    return header;
}

bool IsSeedEnvelopeV2(const std::vector<uint8_t>& blob) {
    return blob.size() >= sizeof(kSeedEnvelopeMagic) &&
           std::equal(std::begin(kSeedEnvelopeMagic), std::end(kSeedEnvelopeMagic), blob.begin());
}

bool ParseSeedEnvelopeV2(const std::vector<uint8_t>& blob, std::vector<uint8_t>& header,
                         uint32_t& iterations, uint8_t& kdfId, std::vector<uint8_t>& iv,
                         std::vector<uint8_t>& tag, std::vector<uint8_t>& ciphertext) {
    if (!IsSeedEnvelopeV2(blob) ||
        blob.size() < kSeedEnvelopeHeaderSize + kGcmIvSize + kGcmTagSize) {
        return false;
    }
    if (blob[8] != kSeedEnvelopeVersion || blob[10] != kSeedEnvelopeAeadAes256Gcm ||
        blob[11] != kSeedEnvelopeMacHmacSha256 || blob[12] != 0) {
        return false;
    }

    kdfId = blob[9];
    if (kdfId != kSeedEnvelopeKdfPbkdf2Sha512 && kdfId != kSeedEnvelopeKdfPbkdf2Sha256) {
        return false;
    }
    iterations = ReadUint32BigEndian(blob.data() + 13);
    header.assign(blob.begin(),
                  blob.begin() + static_cast<std::ptrdiff_t>(kSeedEnvelopeHeaderSize));
    iv.assign(blob.begin() + static_cast<std::ptrdiff_t>(kSeedEnvelopeHeaderSize),
              blob.begin() + static_cast<std::ptrdiff_t>(kSeedEnvelopeHeaderSize + kGcmIvSize));
    tag.assign(blob.begin() + static_cast<std::ptrdiff_t>(kSeedEnvelopeHeaderSize + kGcmIvSize),
               blob.begin() +
                   static_cast<std::ptrdiff_t>(kSeedEnvelopeHeaderSize + kGcmIvSize + kGcmTagSize));
    ciphertext.assign(blob.begin() + static_cast<std::ptrdiff_t>(kSeedEnvelopeHeaderSize +
                                                                 kGcmIvSize + kGcmTagSize),
                      blob.end());
    return true;
}

bool DeriveSeedKey(const std::string& password, const std::vector<uint8_t>& salt,
                   uint32_t iterations, uint8_t kdfId, std::vector<uint8_t>& key) {
    if (!IsSaneIterationCount(iterations) || salt.size() < 16) {
        return false;
    }
    if (kdfId == kSeedEnvelopeKdfPbkdf2Sha512) {
        return PBKDF2_HMAC_SHA512(password, salt.data(), salt.size(), iterations, key,
                                  kAes256KeySize);
    }
    if (kdfId == kSeedEnvelopeKdfPbkdf2Sha256) {
        return PBKDF2_HMAC_SHA256(password, salt.data(), salt.size(), iterations, key,
                                  kAes256KeySize);
    }
    return false;
}

bool ComputeSeedVerifier(const std::vector<uint8_t>& key, const std::vector<uint8_t>& header,
                         std::vector<uint8_t>& out) {
    std::vector<uint8_t> input;
    input.reserve(sizeof(kSeedVerifierContext) - 1 + header.size());
    input.insert(input.end(), kSeedVerifierContext,
                 kSeedVerifierContext + sizeof(kSeedVerifierContext) - 1);
    input.insert(input.end(), header.begin(), header.end());

    const bool ok = HMAC_SHA256(key, input.data(), input.size(), out) && out.size() == 32;
    SecureWipeVector(input);
    return ok;
}

void ParseLegacySeedBlob(const std::vector<uint8_t>& blob, std::vector<uint8_t>& iv,
                         std::vector<uint8_t>& tag, std::vector<uint8_t>& ciphertext) {
    iv.assign(blob.begin(), blob.begin() + static_cast<std::ptrdiff_t>(kGcmIvSize));
    tag.assign(blob.begin() + static_cast<std::ptrdiff_t>(kGcmIvSize),
               blob.begin() + static_cast<std::ptrdiff_t>(kGcmIvSize + kGcmTagSize));
    ciphertext.assign(blob.begin() + static_cast<std::ptrdiff_t>(kGcmIvSize + kGcmTagSize),
                      blob.end());
}

}  // namespace

bool EncryptSeedPhrase(const std::string& password, const std::vector<std::string>& mnemonic,
                       EncryptedSeed& encrypted_seed) {
    encrypted_seed = EncryptedSeed{};
    if (password.empty() || mnemonic.empty())
        return false;

    std::vector<uint8_t> encryption_key;
    std::vector<uint8_t> ciphertext;
    std::vector<uint8_t> iv;
    std::vector<uint8_t> tag;
    std::string mnemonic_str;
    std::vector<uint8_t> mnemonic_data;
    auto fail = [&]() -> bool {
        SecureWipeVector(encryption_key);
        SecureWipeVector(ciphertext);
        SecureWipeVector(iv);
        SecureWipeVector(tag);
        SecureWipeString(mnemonic_str);
        SecureWipeVector(mnemonic_data);
        encrypted_seed = EncryptedSeed{};
        return false;
    };

    if (!GenerateSecureSalt(encrypted_seed.salt, 32)) {
        return fail();
    }

    encrypted_seed.format_version = kSeedEnvelopeVersion;
    encrypted_seed.iteration_count = GetPolicy().kdf_iterations;
    if (!DeriveSeedKey(password, encrypted_seed.salt, encrypted_seed.iteration_count,
                       kSeedEnvelopeKdfPbkdf2Sha512, encryption_key)) {
        return fail();
    }

    mnemonic_str.reserve(mnemonic.size() * 12);
    for (size_t i = 0; i < mnemonic.size(); ++i) {
        if (i > 0) {
            mnemonic_str.push_back(' ');
        }
        mnemonic_str += mnemonic[i];
    }
    mnemonic_data.assign(mnemonic_str.begin(), mnemonic_str.end());

    const std::vector<uint8_t> header = BuildSeedEnvelopeHeader(encrypted_seed.iteration_count);
    if (!AES_GCM_Encrypt(encryption_key, mnemonic_data, header, ciphertext, iv, tag)) {
        return fail();
    }

    encrypted_seed.encrypted_data.reserve(header.size() + iv.size() + tag.size() +
                                          ciphertext.size());
    encrypted_seed.encrypted_data.insert(encrypted_seed.encrypted_data.end(), header.begin(),
                                         header.end());
    encrypted_seed.encrypted_data.insert(encrypted_seed.encrypted_data.end(), iv.begin(), iv.end());
    encrypted_seed.encrypted_data.insert(encrypted_seed.encrypted_data.end(), tag.begin(),
                                         tag.end());
    encrypted_seed.encrypted_data.insert(encrypted_seed.encrypted_data.end(), ciphertext.begin(),
                                         ciphertext.end());

    if (!ComputeSeedVerifier(encryption_key, header, encrypted_seed.verification_hash)) {
        return fail();
    }

    SecureWipeVector(encryption_key);
    SecureWipeVector(ciphertext);
    SecureWipeVector(iv);
    SecureWipeVector(tag);
    SecureWipeString(mnemonic_str);
    SecureWipeVector(mnemonic_data);
    return true;
}

bool DecryptSeedPhrase(const std::string& password, const EncryptedSeed& encrypted_seed,
                       std::vector<std::string>& mnemonic) {
    mnemonic.clear();
    if (password.empty() || encrypted_seed.salt.size() < 16 ||
        encrypted_seed.encrypted_data.size() < kGcmIvSize + kGcmTagSize) {
        return false;
    }

    const bool isV2 = IsSeedEnvelopeV2(encrypted_seed.encrypted_data);
    std::vector<uint8_t> header;
    std::vector<uint8_t> iv;
    std::vector<uint8_t> tag;
    std::vector<uint8_t> ciphertext;
    uint32_t iterations = encrypted_seed.iteration_count;
    uint8_t kdfId = kSeedEnvelopeKdfPbkdf2Sha512;

    if (isV2) {
        if (!ParseSeedEnvelopeV2(encrypted_seed.encrypted_data, header, iterations, kdfId, iv, tag,
                                 ciphertext)) {
            return false;
        }
    } else {
        ParseLegacySeedBlob(encrypted_seed.encrypted_data, iv, tag, ciphertext);
    }

    std::vector<uint8_t> decryption_key;
    if (!DeriveSeedKey(password, encrypted_seed.salt, iterations, kdfId, decryption_key)) {
        return false;
    }

    // Reject an incorrect password deterministically before attempting
    // decryption. This does not replace authenticated encryption: the GCM tag
    // still authenticates the header, ciphertext, and plaintext.
    if (!encrypted_seed.verification_hash.empty()) {
        if (encrypted_seed.verification_hash.size() != 32) {
            SecureWipeVector(decryption_key);
            return false;
        }
        std::vector<uint8_t> expected_verifier;
        const bool verifier_ok =
            ComputeSeedVerifier(decryption_key, header, expected_verifier) &&
            ConstantTimeEquals(expected_verifier, encrypted_seed.verification_hash);
        SecureWipeVector(expected_verifier);
        if (!verifier_ok) {
            SecureWipeVector(decryption_key);
            return false;
        }
    }

    std::vector<uint8_t> decrypted_data;
    const bool decrypted =
        isV2 ? AES_GCM_Decrypt(decryption_key, ciphertext, header, iv, tag, decrypted_data)
             : DecryptDBData(decryption_key, encrypted_seed.encrypted_data, decrypted_data);
    if (!decrypted) {
        SecureWipeVector(decryption_key);
        SecureWipeVector(iv);
        SecureWipeVector(tag);
        SecureWipeVector(ciphertext);
        return false;
    }

    std::string mnemonic_str(decrypted_data.begin(), decrypted_data.end());
    std::istringstream iss(mnemonic_str);
    std::string word;
    while (iss >> word) {
        mnemonic.push_back(word);
    }

    SecureWipeVector(decryption_key);
    SecureWipeVector(iv);
    SecureWipeVector(tag);
    SecureWipeVector(ciphertext);
    SecureWipeVector(decrypted_data);
    SecureWipeString(mnemonic_str);

    if (mnemonic.empty()) {
        mnemonic.clear();
        return false;
    }
    return true;
}

// === Secure Random Salt Generation ===
bool GenerateSecureSalt(std::vector<uint8_t>& salt, size_t size) {
    if (size < 16) {
        size = 32;
    }

    salt.resize(size);
    if (!RandBytes(salt.data(), salt.size())) {
        SecureWipeVector(salt);
        return false;
    }
    return true;
}

// === Database Key Management ===

bool CreateDatabaseKey(const std::string& password, DatabaseKeyInfo& key_info,
                       std::vector<uint8_t>& database_key) {
    if (password.empty())
        return false;

    // Generate secure salt
    if (!GenerateSecureSalt(key_info.salt, 32))
        return false;

    key_info.iteration_count = GetPolicy().kdf_iterations;
    if (!IsSaneIterationCount(key_info.iteration_count)) {
        return false;
    }

    // Derive database key
    if (!PBKDF2_HMAC_SHA512(password, key_info.salt.data(), key_info.salt.size(),
                            key_info.iteration_count, database_key, 32))
        return false;

    // Create verification hash
    std::vector<uint8_t> verification_data;
    verification_data.insert(verification_data.end(), database_key.begin(), database_key.end());
    verification_data.insert(verification_data.end(), key_info.salt.begin(), key_info.salt.end());

    std::array<uint8_t, 32> hash_result;
    if (!SHA256(verification_data.data(), verification_data.size(), hash_result)) {
        SecureWipeVector(database_key);
        SecureWipeVector(verification_data);
        return false;
    }

    key_info.key_verification_hash.assign(hash_result.begin(), hash_result.end());
    SecureWipeVector(verification_data);
    SecureClear(hash_result.data(), hash_result.size());

    return true;
}

bool VerifyDatabaseKey(const std::string& password, const DatabaseKeyInfo& key_info,
                       std::vector<uint8_t>& database_key) {
    if (password.empty() || key_info.salt.size() < 16 ||
        key_info.key_verification_hash.size() != 32) {
        return false;
    }
    // The iteration count comes from storage: bounds-check it so a corrupted
    // or tampered row cannot make unlocking either trivial or unbounded.
    if (!IsSaneIterationCount(key_info.iteration_count)) {
        return false;
    }

    // Derive key
    if (!PBKDF2_HMAC_SHA512(password, key_info.salt.data(), key_info.salt.size(),
                            key_info.iteration_count, database_key, 32))
        return false;

    // Verify key
    std::vector<uint8_t> verification_data;
    verification_data.insert(verification_data.end(), database_key.begin(), database_key.end());
    verification_data.insert(verification_data.end(), key_info.salt.begin(), key_info.salt.end());

    std::array<uint8_t, 32> computed_hash;
    if (!SHA256(verification_data.data(), verification_data.size(), computed_hash)) {
        SecureWipeVector(database_key);
        SecureWipeVector(verification_data);
        return false;
    }

    std::vector<uint8_t> computed_hash_vec(computed_hash.begin(), computed_hash.end());
    bool valid = ConstantTimeEquals(computed_hash_vec, key_info.key_verification_hash);

    SecureWipeVector(verification_data);
    SecureWipeVector(computed_hash_vec);
    SecureClear(computed_hash.data(), computed_hash.size());

    if (!valid) {
        SecureWipeVector(database_key);
        return false;
    }

    return true;
}

// === BIP32 Hierarchical Deterministic Key Derivation ===

// Helper: Read 4 bytes as big-endian uint32
static uint32_t ReadBE32(const uint8_t* ptr) {
    return (static_cast<uint32_t>(ptr[0]) << 24) | (static_cast<uint32_t>(ptr[1]) << 16) |
           (static_cast<uint32_t>(ptr[2]) << 8) | static_cast<uint32_t>(ptr[3]);
}

// Helper: Write uint32 as big-endian 4 bytes
static void WriteBE32(uint8_t* ptr, uint32_t value) {
    ptr[0] = static_cast<uint8_t>(value >> 24);
    ptr[1] = static_cast<uint8_t>(value >> 16);
    ptr[2] = static_cast<uint8_t>(value >> 8);
    ptr[3] = static_cast<uint8_t>(value);
}

// Helper: Base58 encoding for Bitcoin addresses and WIF
static const char* BASE58_ALPHABET = "123456789ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz";

std::string EncodeBase58(const std::vector<uint8_t>& data) {
    // Count leading zeros
    size_t leading_zeros = 0;
    for (size_t i = 0; i < data.size() && data[i] == 0; ++i) {
        ++leading_zeros;
    }

    // Allocate enough space for little-endian base58 digits (least significant first).
    std::vector<uint8_t> b58((data.size() - leading_zeros) * 138 / 100 + 1);

    // Process the bytes
    for (size_t i = leading_zeros; i < data.size(); ++i) {
        int carry = data[i];
        for (size_t j = 0; j < b58.size(); ++j) {
            carry += 256 * b58[j];
            b58[j] = static_cast<uint8_t>(carry % 58);
            carry /= 58;
        }
        while (carry > 0) {
            b58.push_back(static_cast<uint8_t>(carry % 58));
            carry /= 58;
        }
    }

    // Find the last non-zero element (actual end of data)
    size_t b58_end = b58.size();
    while (b58_end > 0 && b58[b58_end - 1] == 0) {
        --b58_end;
    }

    // Translate the little-endian digits into a string in reverse order. Zero
    // digits at b58[0] are significant: for example, 58 must encode as "21",
    // not "1". Only leading zero bytes in the input map to leading '1's.
    std::string result;
    result.reserve(leading_zeros + b58_end);
    result.assign(leading_zeros, '1');

    for (size_t i = 0; i < b58_end; ++i) {
        result += BASE58_ALPHABET[b58[b58_end - 1 - i]];
    }

    SecureWipeVector(b58);
    return result;
}

// Helper: Base58 decoding
std::vector<uint8_t> DecodeBase58(const std::string& str) {
    std::vector<uint8_t> result;
    if (str.size() > 1024) {
        return result;
    }
    // Map base58 characters to values
    static const int8_t mapBase58[256] = {
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, 0,  1,  2,  3,  4,  5,  6,  7,  8,  -1, -1, -1, -1, -1, -1, -1, 9,
        10, 11, 12, 13, 14, 15, 16, -1, 17, 18, 19, 20, 21, -1, 22, 23, 24, 25, 26, 27, 28, 29,
        30, 31, 32, -1, -1, -1, -1, -1, -1, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, -1, 44,
        45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
        -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1,
    };

    // Skip leading spaces
    size_t i = 0;
    while (i < str.length() && std::isspace(static_cast<unsigned char>(str[i])))
        i++;
    // Skip and count leading '1's
    size_t zeroes = 0;
    while (i < str.length() && str[i] == '1') {
        zeroes++;
        i++;
    }
    // Allocate enough space in big-endian base256 representation
    size_t size = (str.length() - i) * 733 / 1000 + 1;  // log(58) / log(256), rounded up
    std::vector<uint8_t> b256(size);
    // Process the characters
    while (i < str.length() && !std::isspace(static_cast<unsigned char>(str[i]))) {
        // Decode base58 character
        int carry = mapBase58[static_cast<uint8_t>(str[i])];
        if (carry == -1) {  // Invalid b58 character
            SecureWipeVector(b256);
            return std::vector<uint8_t>();
        }
        int j = 0;
        for (std::vector<uint8_t>::reverse_iterator it = b256.rbegin();
             (it != b256.rend()) || (carry != 0); ++it, ++j) {
            if (it == b256.rend()) {
                if (carry != 0) {
                    b256.insert(b256.begin(), 0);
                    it = b256.rbegin() + j;
                } else {
                    break;
                }
            }
            carry += 58 * (*it);
            *it = static_cast<uint8_t>(carry % 256);
            carry /= 256;
        }
        i++;
    }
    // Skip leading zeroes in b256
    std::vector<uint8_t>::iterator it = b256.begin();
    while (it != b256.end() && *it == 0)
        it++;
    // Copy result into output vector
    result.reserve(zeroes + static_cast<size_t>(b256.end() - it));
    result.assign(zeroes, 0x00);
    while (it != b256.end())
        result.push_back(*(it++));
    SecureWipeVector(b256);
    return result;
}

// Helper: Base58Check encoding (with double SHA256 checksum)
std::string EncodeBase58Check(const std::vector<uint8_t>& data) {
    // Add 4-byte checksum (first 4 bytes of double SHA256)
    std::array<uint8_t, 32> hash1, hash2;
    if (!SHA256(data.data(), data.size(), hash1)) {
        SecureClear(hash1.data(), hash1.size());
        return "";
    }
    if (!SHA256(hash1.data(), hash1.size(), hash2)) {
        SecureClear(hash1.data(), hash1.size());
        SecureClear(hash2.data(), hash2.size());
        return "";
    }

    std::vector<uint8_t> data_with_checksum = data;
    data_with_checksum.insert(data_with_checksum.end(), hash2.begin(), hash2.begin() + 4);

    std::string result = EncodeBase58(data_with_checksum);
    SecureWipeVector(data_with_checksum);
    // The hashes are computed over caller data that may include private keys
    // (WIF encoding); discard the intermediates.
    SecureClear(hash1.data(), hash1.size());
    SecureClear(hash2.data(), hash2.size());
    return result;
}

// Helper: Decode Base58Check to get payload (without version byte and checksum)
bool DecodeBase58Check(const std::string& address, std::vector<uint8_t>& payload) {
    payload.clear();
    if (address.empty() || address.size() > 200) {
        return false;
    }

    std::vector<uint8_t> decoded = DecodeBase58(address);
    if (decoded.size() < 4) {
        SecureWipeVector(decoded);
        return false;
    }

    // Split data and checksum
    std::vector<uint8_t> data(decoded.begin(), decoded.end() - 4);
    std::vector<uint8_t> checksum(decoded.end() - 4, decoded.end());

    // Calculate expected checksum
    std::array<uint8_t, 32> hash1, hash2;
    if (!SHA256(data.data(), data.size(), hash1)) {
        SecureWipeVector(decoded);
        SecureWipeVector(data);
        return false;
    }
    if (!SHA256(hash1.data(), hash1.size(), hash2)) {
        SecureWipeVector(decoded);
        SecureWipeVector(data);
        SecureClear(hash1.data(), hash1.size());
        return false;
    }

    // Compare in constant time; never short-circuit on the first mismatch.
    const std::vector<uint8_t> expected(hash2.begin(), hash2.begin() + 4);
    const bool checksum_ok = ConstantTimeEquals(checksum, expected);

    if (checksum_ok) {
        payload = data;
    }

    SecureWipeVector(decoded);
    SecureWipeVector(data);
    SecureWipeVector(checksum);
    SecureClear(hash1.data(), hash1.size());
    SecureClear(hash2.data(), hash2.size());
    return checksum_ok;
}

bool ImportExtendedKey(const std::string& encoded, BIP32ExtendedKey& outKey) {
    outKey = BIP32ExtendedKey{};
    // Decode Base58Check
    std::vector<uint8_t> decoded;
    if (!DecodeBase58Check(encoded, decoded)) {
        return false;
    }

    // Check length: 4 (version) + 1 (depth) + 4 (fingerprint) + 4 (child) + 32 (chain) + 33 (key) =
    // 78
    if (decoded.size() != 78) {
        SecureWipeVector(decoded);
        return false;
    }

    // Parse fields
    // Version bytes (4)
    const uint32_t version = ReadBE32(decoded.data());
    const bool is_private = (version == 0x0488ADE4 || version == 0x04358394);
    const bool is_public = (version == 0x0488B21E || version == 0x043587CF);
    if (!is_private && !is_public) {
        SecureWipeVector(decoded);
        return false;
    }

    const uint8_t key_prefix = decoded[45];
    if ((is_private && key_prefix != 0x00) ||
        (is_public && key_prefix != 0x02 && key_prefix != 0x03)) {
        SecureWipeVector(decoded);
        return false;
    }

    auto* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        SecureWipeVector(decoded);
        return false;
    }
    if (is_private) {
        if (!secp256k1_ec_seckey_verify(ctx, decoded.data() + 46)) {
            SecureWipeVector(decoded);
            return false;
        }
    } else {
        secp256k1_pubkey pubkey;
        if (!secp256k1_ec_pubkey_parse(ctx, &pubkey, decoded.data() + 45, 33)) {
            SecureWipeVector(decoded);
            return false;
        }
    }

    outKey.depth = decoded[4];
    outKey.fingerprint = ReadBE32(decoded.data() + 5);
    outKey.childNumber = ReadBE32(decoded.data() + 9);
    outKey.chainCode.assign(decoded.begin() + 13, decoded.begin() + 45);
    outKey.key.assign(decoded.begin() + 45, decoded.begin() + 78);
    outKey.isPrivate = is_private;

    SecureWipeVector(decoded);
    return true;
}

// NOTE: elliptic curve operations are provided by libsecp256k1; see
// GetSecp256k1Context() for the (randomized) signing/verification context.

bool BIP32_MasterKeyFromSeed(const std::array<uint8_t, 64>& seed, BIP32ExtendedKey& masterKey) {
    auto* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        masterKey = BIP32ExtendedKey{};
        return false;
    }

    // BIP32 specifies: I = HMAC-SHA512(Key = "Bitcoin seed", Data = S)
    const char* hmac_key_str = "Bitcoin seed";
    std::vector<uint8_t> hmac_key(hmac_key_str, hmac_key_str + std::strlen(hmac_key_str));

    std::vector<uint8_t> I;
    if (!HMAC_SHA512(hmac_key, seed.data(), seed.size(), I) || I.size() != 64) {
        SecureWipeVector(I);
        masterKey = BIP32ExtendedKey{};
        return false;
    }

    // Split I into two 32-byte sequences: IL (master private key) and IR (master chain code)
    const bool valid_key = secp256k1_ec_seckey_verify(ctx, I.data());
    if (!valid_key) {
        SecureWipeVector(I);
        masterKey = BIP32ExtendedKey{};
        return false;
    }

    masterKey.key.assign(I.begin(), I.begin() + 32);
    masterKey.chainCode.assign(I.begin() + 32, I.begin() + 64);
    masterKey.depth = 0;
    masterKey.fingerprint = 0;
    masterKey.childNumber = 0;
    masterKey.isPrivate = true;

    SecureWipeVector(I);
    return true;
}

bool BIP32_DeriveChild(const BIP32ExtendedKey& parent, uint32_t index, BIP32ExtendedKey& child) {
    child = BIP32ExtendedKey{};
    if (parent.chainCode.size() != 32 || parent.depth == 255) {
        return false;
    }

    auto* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        return false;
    }

    // The HMAC input contains the parent private key for hardened derivation
    // and I/IL/IR are intermediate key material: zeroize all of them on every
    // exit path (including early failures) via RAII.
    std::vector<uint8_t> data;
    std::vector<uint8_t> I;
    std::vector<uint8_t> IL;
    std::vector<uint8_t> IR;
    ScopedWipe wipe_data(data);
    ScopedWipe wipe_I(I);
    ScopedWipe wipe_IL(IL);
    ScopedWipe wipe_IR(IR);

    // Any failure after the child has been partially populated must leave no
    // key material behind in the caller's output parameter.
    auto fail = [&]() -> bool {
        SecureWipeVector(child.key);
        SecureWipeVector(child.chainCode);
        child = BIP32ExtendedKey{};
        return false;
    };

    if (parent.isPrivate) {
        if (parent.key.size() != 32 || !secp256k1_ec_seckey_verify(ctx, parent.key.data())) {
            return fail();
        }
    } else {
        if (parent.key.size() != 33 || index >= 0x80000000) {
            return fail();
        }
        secp256k1_pubkey parent_pubkey;
        if (!secp256k1_ec_pubkey_parse(ctx, &parent_pubkey, parent.key.data(), parent.key.size())) {
            return fail();
        }
    }

    uint32_t parent_fingerprint = 0;
    {
        secp256k1_pubkey parent_pubkey;
        if (parent.isPrivate) {
            if (!secp256k1_ec_pubkey_create(ctx, &parent_pubkey, parent.key.data())) {
                return fail();
            }
        } else if (!secp256k1_ec_pubkey_parse(ctx, &parent_pubkey, parent.key.data(),
                                              parent.key.size())) {
            return fail();
        }

        uint8_t serialized_pubkey[33];
        size_t serialized_len = sizeof(serialized_pubkey);
        if (!secp256k1_ec_pubkey_serialize(ctx, serialized_pubkey, &serialized_len, &parent_pubkey,
                                           SECP256K1_EC_COMPRESSED)) {
            SecureClear(serialized_pubkey, sizeof(serialized_pubkey));
            return fail();
        }

        std::array<uint8_t, 32> sha_hash{};
        std::array<uint8_t, 20> hash160{};
        if (!SHA256(serialized_pubkey, serialized_len, sha_hash) ||
            !RIPEMD160(sha_hash.data(), sha_hash.size(), hash160)) {
            SecureClear(serialized_pubkey, sizeof(serialized_pubkey));
            SecureClear(sha_hash.data(), sha_hash.size());
            return fail();
        }
        parent_fingerprint = ReadBE32(hash160.data());
        SecureClear(serialized_pubkey, sizeof(serialized_pubkey));
        SecureClear(sha_hash.data(), sha_hash.size());
        SecureClear(hash160.data(), hash160.size());
    }

    const bool hardened = (index >= 0x80000000);

    // Prepare data for HMAC-SHA512
    data.reserve(37);  // Max size: 1 + 32 + 4

    if (hardened) {
        // Hardened derivation: data = 0x00 || ser256(kpar) || ser32(i)
        data.push_back(0x00);
        data.insert(data.end(), parent.key.begin(), parent.key.end());
    } else {
        // Normal derivation: data = serP(point(kpar)) || ser32(i)
        if (parent.isPrivate) {
            // Derive public key from private key using secp256k1
            secp256k1_pubkey pubkey;

            if (!secp256k1_ec_pubkey_create(ctx, &pubkey, parent.key.data())) {
                return fail();
            }

            // Serialize public key in compressed format (33 bytes)
            uint8_t pubkey_serialized[33];
            size_t pubkey_len = sizeof(pubkey_serialized);
            if (!secp256k1_ec_pubkey_serialize(ctx, pubkey_serialized, &pubkey_len, &pubkey,
                                               SECP256K1_EC_COMPRESSED) ||
                pubkey_len != sizeof(pubkey_serialized)) {
                SecureClear(pubkey_serialized, sizeof(pubkey_serialized));
                return fail();
            }

            data.insert(data.end(), pubkey_serialized, pubkey_serialized + pubkey_len);
            SecureClear(pubkey_serialized, sizeof(pubkey_serialized));
        } else {
            // Parent is already public key
            data.insert(data.end(), parent.key.begin(), parent.key.end());
        }
    }

    // Append child index as big-endian uint32
    uint8_t index_bytes[4];
    WriteBE32(index_bytes, index);
    data.insert(data.end(), index_bytes, index_bytes + 4);

    // I = HMAC-SHA512(Key = cpar, Data = data)
    if (!HMAC_SHA512(parent.chainCode, data.data(), data.size(), I) || I.size() != 64) {
        return fail();
    }

    // Split I into IL (32 bytes) and IR (32 bytes)
    IL.assign(I.begin(), I.begin() + 32);
    IR.assign(I.begin() + 32, I.begin() + 64);

    // Child chain code = IR
    child.chainCode = IR;

    if (parent.isPrivate) {
        // Child private key = parse256(IL) + kpar (mod n)
        child.key = parent.key;  // Start with parent key

        // Add IL to parent private key (mod curve order)
        if (!secp256k1_ec_seckey_tweak_add(ctx, child.key.data(), IL.data())) {
            return fail();
        }
        child.isPrivate = true;
    } else {
        // Child public key = point(parse256(IL)) + Kpar

        // Parse parent public key
        secp256k1_pubkey parent_pubkey;
        if (!secp256k1_ec_pubkey_parse(ctx, &parent_pubkey, parent.key.data(), parent.key.size())) {
            return fail();
        }

        // Add IL as tweak to parent public key
        if (!secp256k1_ec_pubkey_tweak_add(ctx, &parent_pubkey, IL.data())) {
            return fail();
        }

        // Serialize child public key
        uint8_t child_pubkey_serialized[33];
        size_t child_pubkey_len = sizeof(child_pubkey_serialized);
        if (!secp256k1_ec_pubkey_serialize(ctx, child_pubkey_serialized, &child_pubkey_len,
                                           &parent_pubkey, SECP256K1_EC_COMPRESSED) ||
            child_pubkey_len != sizeof(child_pubkey_serialized)) {
            SecureClear(child_pubkey_serialized, sizeof(child_pubkey_serialized));
            return fail();
        }

        child.key.assign(child_pubkey_serialized, child_pubkey_serialized + child_pubkey_len);
        child.isPrivate = false;
        SecureClear(child_pubkey_serialized, sizeof(child_pubkey_serialized));
    }

    child.depth = static_cast<uint8_t>(parent.depth + 1);
    child.childNumber = index;
    child.fingerprint = parent_fingerprint;

    SecureWipeVector(data);
    SecureWipeVector(I);
    SecureWipeVector(IL);
    SecureWipeVector(IR);

    return true;
}

bool BIP32_DerivePath(const BIP32ExtendedKey& master, const std::string& path,
                      BIP32ExtendedKey& derived) {
    // Parse path like "m/44'/0'/0'/0/0"
    if (path.empty() || path[0] != 'm') {
        return false;
    }
    if (path.size() > 1 && path[1] != '/') {
        return false;
    }

    derived = master;

    size_t pos = 1;
    while (pos < path.size()) {
        if (path[pos] != '/') {
            return false;
        }
        ++pos;

        const size_t digit_start = pos;
        uint64_t index = 0;
        while (pos < path.size() && std::isdigit(static_cast<unsigned char>(path[pos]))) {
            index = (index * 10u) + static_cast<uint32_t>(path[pos] - '0');
            if (index > 0x7FFFFFFFULL) {
                return false;
            }
            ++pos;
        }
        if (pos == digit_start) {
            return false;
        }

        bool hardened = false;
        if (pos < path.size() && (path[pos] == '\'' || path[pos] == 'h')) {
            hardened = true;
            ++pos;
        }

        uint32_t child_index = static_cast<uint32_t>(index);
        if (hardened) {
            child_index |= 0x80000000;
        }

        BIP32ExtendedKey child;
        if (!BIP32_DeriveChild(derived, child_index, child)) {
            return false;
        }
        derived = child;
    }

    return true;
}

// Internal helper for address generation with custom version byte
static bool BIP32_GetAddressWithVersion(const BIP32ExtendedKey& extKey, std::string& address,
                                        uint8_t version) {
    address.clear();
    std::vector<uint8_t> pubkey;

    if (extKey.isPrivate) {
        if (!DerivePublicKey(extKey.key, pubkey)) {
            return false;
        }
    } else {
        if (extKey.key.size() != 33) {
            return false;
        }
        auto* ctx = GetSecp256k1Context();
        if (ctx == nullptr) {
            return false;
        }
        secp256k1_pubkey pubkey_struct;
        if (!secp256k1_ec_pubkey_parse(ctx, &pubkey_struct, extKey.key.data(), extKey.key.size())) {
            return false;
        }
        pubkey = extKey.key;
    }

    std::array<uint8_t, 32> sha_hash;
    if (!SHA256(pubkey.data(), pubkey.size(), sha_hash)) {
        return false;
    }

    // RIPEMD-160 hash of SHA256 (Hash160)
    std::array<uint8_t, 20> pubkey_hash;
    if (!RIPEMD160(sha_hash.data(), sha_hash.size(), pubkey_hash)) {
        return false;
    }

    // Add version byte
    std::vector<uint8_t> versioned_hash;
    versioned_hash.reserve(21);
    versioned_hash.push_back(version);
    versioned_hash.insert(versioned_hash.end(), pubkey_hash.begin(), pubkey_hash.end());

    // Base58Check encode
    address = EncodeBase58Check(versioned_hash);

    return !address.empty();
}

bool BIP32_GetBitcoinAddress(const BIP32ExtendedKey& extKey, std::string& address, bool testnet) {
    // Bitcoin version bytes: 0x00 for mainnet P2PKH, 0x6F for testnet P2PKH
    return BIP32_GetAddressWithVersion(extKey, address, testnet ? 0x6F : 0x00);
}

bool BIP32_GetWIF(const BIP32ExtendedKey& extKey, std::string& wif, bool testnet) {
    wif.clear();
    auto* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        return false;
    }
    if (!extKey.isPrivate || extKey.key.size() != 32 ||
        !secp256k1_ec_seckey_verify(ctx, extKey.key.data())) {
        return false;
    }

    // WIF format:
    // 1. Version byte (0x80 for mainnet, 0xEF for testnet)
    // 2. Private key (32 bytes)
    // 3. Compression flag (0x01 for compressed)
    // 4. Base58Check encode

    std::vector<uint8_t> data;
    data.push_back(testnet ? 0xEF : 0x80);                          // Version byte
    data.insert(data.end(), extKey.key.begin(), extKey.key.end());  // Private key
    data.push_back(0x01);  // Compression flag (compressed pubkey)

    wif = EncodeBase58Check(data);

    // Securely wipe the data
    SecureWipeVector(data);

    return !wif.empty();
}

// === Transaction Signing Functions ===

bool SignHash(const std::vector<uint8_t>& private_key, const std::array<uint8_t, 32>& hash,
              ECDSASignature& signature) {
    signature = ECDSASignature{};
    if (private_key.size() != 32) {
        return false;
    }

    auto* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        return false;
    }

    // Create signature
    secp256k1_ecdsa_signature sig;
    if (!secp256k1_ecdsa_sign(ctx, &sig, hash.data(), private_key.data(), nullptr, nullptr)) {
        return false;
    }

    // Normalize signature to low-S form (required by Bitcoin)
    secp256k1_ecdsa_signature_normalize(ctx, &sig, &sig);

    // Serialize to DER format
    uint8_t der[74];  // Maximum DER signature size
    size_t der_len = sizeof(der);
    if (!secp256k1_ecdsa_signature_serialize_der(ctx, der, &der_len, &sig)) {
        SecureClear(der, sizeof(der));
        return false;
    }

    signature.der_encoded.assign(der, der + der_len);

    // Extract R and S components (compact form)
    uint8_t compact[64];
    if (!secp256k1_ecdsa_signature_serialize_compact(ctx, compact, &sig)) {
        signature = ECDSASignature{};
        SecureClear(der, sizeof(der));
        SecureClear(compact, sizeof(compact));
        return false;
    }
    signature.r.assign(compact, compact + 32);
    signature.s.assign(compact + 32, compact + 64);

    SecureClear(der, sizeof(der));
    SecureClear(compact, sizeof(compact));
    return true;
}

bool SignHashRecoverable(const std::vector<uint8_t>& private_key,
                         const std::array<uint8_t, 32>& hash, RecoverableSignature& signature) {
    signature = RecoverableSignature{};
    if (private_key.size() != 32) {
        return false;
    }

    auto* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        return false;
    }

    // Create recoverable signature
    secp256k1_ecdsa_recoverable_signature sig;
    if (!secp256k1_ecdsa_sign_recoverable(ctx, &sig, hash.data(), private_key.data(), nullptr,
                                          nullptr)) {
        return false;
    }

    // Serialize to compact format (64 bytes) + recovery id
    uint8_t compact[64];
    int recid = 0;
    if (!secp256k1_ecdsa_recoverable_signature_serialize_compact(ctx, compact, &recid, &sig)) {
        SecureClear(compact, sizeof(compact));
        return false;
    }

    // Ethereum transactions require a low-S signature (EIP-2), and the
    // recovery id must stay consistent with it. libsecp256k1 already emits
    // low-S, but normalize defensively: if s > n/2 replace it with n - s.
    // Negating s negates the recovered point R = (r, y) into (r, -y), so the
    // y-parity bit of the recovery id flips while the bit selecting
    // R + j*G is unchanged (-j == j mod 2).
    uint8_t* s_bytes = compact + 32;
    if (IsHighS(s_bytes)) {
        NegateS(s_bytes);
        recid ^= 1;
    }

    signature.r.assign(compact, compact + 32);
    signature.s.assign(compact + 32, compact + 64);
    signature.recovery_id = recid & 0x03;

    SecureClear(compact, sizeof(compact));
    return true;
}

bool VerifySignature(const std::vector<uint8_t>& public_key, const std::array<uint8_t, 32>& hash,
                     const ECDSASignature& signature) {
    if (public_key.empty() || signature.der_encoded.empty()) {
        return false;
    }

    auto* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        return false;
    }

    // Parse public key
    secp256k1_pubkey pubkey;
    if (!secp256k1_ec_pubkey_parse(ctx, &pubkey, public_key.data(), public_key.size())) {
        return false;
    }

    // Parse DER signature
    secp256k1_ecdsa_signature sig;
    if (!secp256k1_ecdsa_signature_parse_der(ctx, &sig, signature.der_encoded.data(),
                                             signature.der_encoded.size())) {
        return false;
    }

    // Verify signature
    return secp256k1_ecdsa_verify(ctx, &sig, hash.data(), &pubkey) == 1;
}

bool DerivePublicKey(const std::vector<uint8_t>& private_key, std::vector<uint8_t>& public_key) {
    public_key.clear();
    if (private_key.size() != 32) {
        return false;
    }

    secp256k1_context* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        return false;
    }

    // Create public key from private key
    secp256k1_pubkey pubkey;
    if (!secp256k1_ec_pubkey_create(ctx, &pubkey, private_key.data())) {
        return false;
    }

    // Serialize public key (compressed format)
    unsigned char pubkey_serialized[33];
    size_t pubkey_len = 33;
    if (!secp256k1_ec_pubkey_serialize(ctx, pubkey_serialized, &pubkey_len, &pubkey,
                                       SECP256K1_EC_COMPRESSED) ||
        pubkey_len != sizeof(pubkey_serialized)) {
        SecureClear(pubkey_serialized, sizeof(pubkey_serialized));
        return false;
    }

    // Copy to output vector
    public_key.assign(pubkey_serialized, pubkey_serialized + pubkey_len);

    return true;
}

// === Bitcoin Transaction Helper Functions ===

// Helper: Convert hex string to bytes
static bool HexToBytes(const std::string& hex, std::vector<uint8_t>& bytes) {
    bytes.clear();
    if (hex.size() % 2 != 0) {
        return false;
    }

    auto hex_value = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };

    bytes.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        const int high = hex_value(hex[i]);
        const int low = hex_value(hex[i + 1]);
        if (high < 0 || low < 0) {
            SecureWipeVector(bytes);
            return false;
        }
        bytes.push_back(static_cast<uint8_t>((high << 4) | low));
    }
    return true;
}

// Helper: Convert bytes to hex string
static std::string BytesToHex(const std::vector<uint8_t>& bytes) {
    std::ostringstream oss;
    for (uint8_t byte : bytes) {
        oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(byte);
    }
    return oss.str();
}

// Helper: Write variable-length integer (VarInt)
static void WriteVarInt(std::vector<uint8_t>& out, uint64_t value) {
    if (value < 0xFD) {
        out.push_back(static_cast<uint8_t>(value));
    } else if (value <= 0xFFFF) {
        out.push_back(0xFD);
        out.push_back(static_cast<uint8_t>(value & 0xFF));
        out.push_back(static_cast<uint8_t>((value >> 8) & 0xFF));
    } else if (value <= 0xFFFFFFFF) {
        out.push_back(0xFE);
        for (int i = 0; i < 4; i++) {
            out.push_back(static_cast<uint8_t>((value >> (i * 8)) & 0xFF));
        }
    } else {
        out.push_back(0xFF);
        for (int i = 0; i < 8; i++) {
            out.push_back(static_cast<uint8_t>((value >> (i * 8)) & 0xFF));
        }
    }
}

// Helper: Write uint32 in little-endian
static void WriteUInt32LE(std::vector<uint8_t>& out, uint32_t value) {
    for (int i = 0; i < 4; i++) {
        out.push_back(static_cast<uint8_t>((value >> (i * 8)) & 0xFF));
    }
}

// Helper: Write uint64 in little-endian
static void WriteUInt64LE(std::vector<uint8_t>& out, uint64_t value) {
    for (int i = 0; i < 8; i++) {
        out.push_back(static_cast<uint8_t>((value >> (i * 8)) & 0xFF));
    }
}

bool CreateP2PKHScript(const std::string& address, std::vector<uint8_t>& script) {
    // Decode address to get public key hash
    std::vector<uint8_t> payload;
    if (!DecodeBase58Check(address, payload)) {
        return false;
    }

    // Version 0x00 is Mainnet, 0x6F is Testnet.
    // The payload includes the version byte as the first byte.
    // We need to extract the 20-byte hash (skip the version byte).
    if (payload.empty())
        return false;

    // Basic validation: ensure payload is 21 bytes (1 version + 20 hash)
    if (payload.size() != 21)
        return false;

    std::vector<uint8_t> pubKeyHash(payload.begin() + 1, payload.end());

    // P2PKH script: OP_DUP OP_HASH160 <pubKeyHash> OP_EQUALVERIFY OP_CHECKSIG
    script.clear();
    script.push_back(0x76);  // OP_DUP
    script.push_back(0xA9);  // OP_HASH160
    script.push_back(0x14);  // Push 20 bytes
    script.insert(script.end(), pubKeyHash.begin(), pubKeyHash.end());
    script.push_back(0x88);  // OP_EQUALVERIFY
    script.push_back(0xAC);  // OP_CHECKSIG

    return true;
}

bool CreateTransactionSigHash(const BitcoinTransaction& tx, size_t input_index,
                              const std::string& prev_script_pubkey,
                              std::array<uint8_t, 32>& sighash) {
    if (input_index >= tx.inputs.size()) {
        return false;
    }

    std::vector<uint8_t> serialized;

    // Version
    WriteUInt32LE(serialized, tx.version);

    // Input count
    WriteVarInt(serialized, tx.inputs.size());

    // Inputs
    for (size_t i = 0; i < tx.inputs.size(); i++) {
        const auto& input = tx.inputs[i];

        // Previous output (txid + vout)
        std::vector<uint8_t> txid_bytes;
        if (!HexToBytes(input.txid, txid_bytes) || txid_bytes.size() != 32) {
            return false;
        }
        std::reverse(txid_bytes.begin(), txid_bytes.end());  // Reverse for little-endian
        serialized.insert(serialized.end(), txid_bytes.begin(), txid_bytes.end());
        WriteUInt32LE(serialized, input.vout);

        // Script
        if (i == input_index) {
            // For the input being signed, use prev_script_pubkey
            std::vector<uint8_t> script_bytes;
            if (!HexToBytes(prev_script_pubkey, script_bytes)) {
                return false;
            }
            WriteVarInt(serialized, script_bytes.size());
            serialized.insert(serialized.end(), script_bytes.begin(), script_bytes.end());
        } else {
            // For other inputs, use empty script
            WriteVarInt(serialized, 0);
        }

        // Sequence
        WriteUInt32LE(serialized, input.sequence);
    }

    // Output count
    WriteVarInt(serialized, tx.outputs.size());

    // Outputs
    for (const auto& output : tx.outputs) {
        WriteUInt64LE(serialized, output.amount);
        std::vector<uint8_t> script_bytes;
        if (!HexToBytes(output.script_pubkey, script_bytes)) {
            return false;
        }
        WriteVarInt(serialized, script_bytes.size());
        serialized.insert(serialized.end(), script_bytes.begin(), script_bytes.end());
    }

    // Locktime
    WriteUInt32LE(serialized, tx.locktime);

    // Sighash type (SIGHASH_ALL = 0x01)
    WriteUInt32LE(serialized, 0x00000001);

    // Double SHA256 to get sighash
    std::array<uint8_t, 32> hash1, hash2;
    if (!SHA256(serialized.data(), serialized.size(), hash1)) {
        return false;
    }
    if (!SHA256(hash1.data(), hash1.size(), hash2)) {
        return false;
    }

    sighash = hash2;
    return true;
}

bool SignTransactionInput(BitcoinTransaction& tx, size_t input_index,
                          const std::vector<uint8_t>& private_key,
                          const std::vector<uint8_t>& public_key,
                          const std::string& prev_script_pubkey) {
    if (input_index >= tx.inputs.size()) {
        return false;
    }

    // Create sighash
    std::array<uint8_t, 32> sighash;
    if (!CreateTransactionSigHash(tx, input_index, prev_script_pubkey, sighash)) {
        return false;
    }

    // Sign the hash
    ECDSASignature signature;
    if (!SignHash(private_key, sighash, signature)) {
        return false;
    }

    // Create scriptSig: <signature> <pubkey>
    std::vector<uint8_t> script_sig;

    // Push signature (with SIGHASH_ALL byte)
    std::vector<uint8_t> sig_with_hashtype = signature.der_encoded;
    sig_with_hashtype.push_back(0x01);  // SIGHASH_ALL
    script_sig.push_back(static_cast<uint8_t>(sig_with_hashtype.size()));
    script_sig.insert(script_sig.end(), sig_with_hashtype.begin(), sig_with_hashtype.end());

    // Push public key
    script_sig.push_back(static_cast<uint8_t>(public_key.size()));
    script_sig.insert(script_sig.end(), public_key.begin(), public_key.end());

    // Convert to hex and update input
    tx.inputs[input_index].script_sig = BytesToHex(script_sig);

    return true;
}

bool SerializeTransaction(const BitcoinTransaction& tx, std::string& raw_hex) {
    std::vector<uint8_t> serialized;

    // Version
    WriteUInt32LE(serialized, tx.version);

    // Input count
    WriteVarInt(serialized, tx.inputs.size());

    // Inputs
    for (const auto& input : tx.inputs) {
        // Previous output (txid + vout)
        std::vector<uint8_t> txid_bytes;
        if (!HexToBytes(input.txid, txid_bytes) || txid_bytes.size() != 32) {
            return false;
        }
        std::reverse(txid_bytes.begin(), txid_bytes.end());  // Reverse for little-endian
        serialized.insert(serialized.end(), txid_bytes.begin(), txid_bytes.end());
        WriteUInt32LE(serialized, input.vout);

        // Script
        std::vector<uint8_t> script_bytes;
        if (!HexToBytes(input.script_sig, script_bytes)) {
            return false;
        }
        WriteVarInt(serialized, script_bytes.size());
        serialized.insert(serialized.end(), script_bytes.begin(), script_bytes.end());

        // Sequence
        WriteUInt32LE(serialized, input.sequence);
    }

    // Output count
    WriteVarInt(serialized, tx.outputs.size());

    // Outputs
    for (const auto& output : tx.outputs) {
        WriteUInt64LE(serialized, output.amount);
        std::vector<uint8_t> script_bytes;
        if (!HexToBytes(output.script_pubkey, script_bytes)) {
            return false;
        }
        WriteVarInt(serialized, script_bytes.size());
        serialized.insert(serialized.end(), script_bytes.begin(), script_bytes.end());
    }

    // Locktime
    WriteUInt32LE(serialized, tx.locktime);

    raw_hex = BytesToHex(serialized);
    return true;
}

bool CalculateTransactionID(const std::string& raw_hex, std::string& txid) {
    txid.clear();
    std::vector<uint8_t> raw_bytes;
    if (!HexToBytes(raw_hex, raw_bytes) || raw_bytes.empty()) {
        return false;
    }

    // Double SHA256
    std::array<uint8_t, 32> hash1, hash2;
    if (!SHA256(raw_bytes.data(), raw_bytes.size(), hash1)) {
        return false;
    }
    if (!SHA256(hash1.data(), hash1.size(), hash2)) {
        return false;
    }

    // Reverse for display (Bitcoin displays txid in reverse byte order)
    std::vector<uint8_t> reversed(hash2.rbegin(), hash2.rend());
    txid = BytesToHex(reversed);

    return true;
}

// === BIP44 Helper Functions ===

bool BIP44_DeriveAddressKey(const BIP32ExtendedKey& master, uint32_t account, bool change,
                            uint32_t address_index, BIP32ExtendedKey& address_key, bool testnet) {
    // BIP44 path: m / purpose' / coin_type' / account' / change / address_index
    // purpose = 44' (hardened)
    // coin_type = 0' for Bitcoin mainnet, 1' for testnet (hardened)
    // account = account' (hardened)
    // change = 0 for receiving, 1 for change (not hardened)
    // address_index = index (not hardened)

    std::ostringstream path_builder;
    path_builder << "m/44'/";
    path_builder << (testnet ? "1'" : "0'") << "/";
    path_builder << account << "'/";
    path_builder << (change ? "1" : "0") << "/";
    path_builder << address_index;

    std::string path = path_builder.str();
    return BIP32_DerivePath(master, path, address_key);
}

bool BIP44_GetAddress(const BIP32ExtendedKey& master, uint32_t account, bool change,
                      uint32_t address_index, std::string& address, bool testnet) {
    BIP32ExtendedKey address_key;
    if (!BIP44_DeriveAddressKey(master, account, change, address_index, address_key, testnet)) {
        return false;
    }

    return BIP32_GetBitcoinAddress(address_key, address, testnet);
}

bool BIP44_GenerateAddresses(const BIP32ExtendedKey& master, uint32_t account, bool change,
                             uint32_t start_index, uint32_t count,
                             std::vector<std::string>& addresses, bool testnet) {
    addresses.clear();
    addresses.reserve(count);

    for (uint32_t i = 0; i < count; i++) {
        std::string address;
        if (!BIP44_GetAddress(master, account, change, start_index + i, address, testnet)) {
            return false;
        }
        addresses.push_back(address);
    }

    return true;
}

// === UTXO Management Functions ===

bool SelectCoins(const std::vector<UTXO>& available_utxos, uint64_t target_amount,
                 uint64_t fee_per_byte, CoinSelection& selection) {
    // Simple coin selection: Largest first algorithm
    // Sort UTXOs by amount (largest first)
    std::vector<UTXO> sorted_utxos = available_utxos;
    std::sort(sorted_utxos.begin(), sorted_utxos.end(), [](const UTXO& a, const UTXO& b) {
        return a.amount > b.amount;
    });

    selection.selected_utxos.clear();
    selection.total_input = 0;
    selection.target_amount = target_amount;
    selection.fee = 0;
    selection.change_amount = 0;
    selection.has_change = false;

    // Keep adding UTXOs until we have enough
    for (const auto& utxo : sorted_utxos) {
        selection.selected_utxos.push_back(utxo);
        selection.total_input += utxo.amount;

        // Estimate fee with current number of inputs and outputs
        size_t output_count = 1;  // At least one output (recipient)
        selection.fee = CalculateFee(selection.selected_utxos.size(), output_count, fee_per_byte);

        uint64_t required_total = target_amount + selection.fee;

        if (selection.total_input >= required_total) {
            // We have enough! Check if we need change output
            selection.change_amount = selection.total_input - required_total;

            // Only create change output if it's economical (dust threshold ~546 satoshis)
            const uint64_t DUST_THRESHOLD = 546;
            if (selection.change_amount >= DUST_THRESHOLD) {
                selection.has_change = true;
                output_count = 2;  // Add change output
                // Recalculate fee with change output
                selection.fee =
                    CalculateFee(selection.selected_utxos.size(), output_count, fee_per_byte);
                selection.change_amount = selection.total_input - target_amount - selection.fee;
            } else {
                // Change too small, add it to fee
                selection.has_change = false;
                selection.change_amount = 0;
            }

            return true;
        }
    }

    // Not enough funds
    return false;
}

uint64_t EstimateTransactionSize(size_t input_count, size_t output_count) {
    // Rough estimate of transaction size in bytes
    // Version: 4 bytes
    // Input count: ~1 byte (VarInt)
    // Inputs: ~148 bytes each (txid=32 + vout=4 + script_sig=~107 + sequence=4)
    // Output count: ~1 byte (VarInt)
    // Outputs: ~34 bytes each (amount=8 + script_pubkey=~26)
    // Locktime: 4 bytes

    uint64_t size = 4;          // Version
    size += 1;                  // Input count
    size += input_count * 148;  // Inputs
    size += 1;                  // Output count
    size += output_count * 34;  // Outputs
    size += 4;                  // Locktime

    return size;
}

uint64_t CalculateFee(size_t input_count, size_t output_count, uint64_t fee_per_byte) {
    uint64_t tx_size = EstimateTransactionSize(input_count, output_count);
    return tx_size * fee_per_byte;
}

bool CreateUnsignedTransaction(const std::vector<UTXO>& inputs,
                               const std::string& recipient_address, uint64_t send_amount,
                               const std::string& change_address, uint64_t change_amount,
                               BitcoinTransaction& tx) {
    tx.version = 1;
    tx.locktime = 0;
    tx.inputs.clear();
    tx.outputs.clear();

    // Add inputs
    for (const auto& utxo : inputs) {
        TransactionInput input;
        input.txid = utxo.txid;
        input.vout = utxo.vout;
        input.script_sig = "";        // Empty for unsigned transaction
        input.sequence = 0xFFFFFFFF;  // Final
        tx.inputs.push_back(input);
    }

    // Add recipient output
    TransactionOutput recipient_output;
    recipient_output.amount = send_amount;
    recipient_output.address = recipient_address;

    // Create P2PKH script for recipient
    std::vector<uint8_t> recipient_script;
    if (!CreateP2PKHScript(recipient_address, recipient_script)) {
        return false;
    }
    recipient_output.script_pubkey = BytesToHex(recipient_script);
    tx.outputs.push_back(recipient_output);

    // Add change output if needed
    if (change_amount > 0 && !change_address.empty()) {
        TransactionOutput change_output;
        change_output.amount = change_amount;
        change_output.address = change_address;

        std::vector<uint8_t> change_script;
        if (!CreateP2PKHScript(change_address, change_script)) {
            return false;
        }
        change_output.script_pubkey = BytesToHex(change_script);
        tx.outputs.push_back(change_output);
    }

    return true;
}

// === Ethereum Address Generation ===

// === EIP-55 Checksum Implementation ===

bool EIP55_ToChecksumAddress(const std::string& address, std::string& checksummed) {
    // Remove 0x prefix if present
    std::string addr = address;
    if (addr.size() >= 2 && addr[0] == '0' && (addr[1] == 'x' || addr[1] == 'X')) {
        addr = addr.substr(2);
    }

    // Validate address length (should be 40 hex characters)
    if (addr.size() != 40) {
        return false;
    }

    // Validate hex characters
    for (char c : addr) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }

    // Convert to lowercase for hashing
    std::string lowercase_addr = addr;
    std::transform(lowercase_addr.begin(), lowercase_addr.end(), lowercase_addr.begin(),
                   [](unsigned char c) {
                       return std::tolower(c);
                   });

    // Hash the lowercase address
    std::array<uint8_t, 32> hash;
    if (!Keccak256(reinterpret_cast<const uint8_t*>(lowercase_addr.c_str()), lowercase_addr.size(),
                   hash)) {
        return false;
    }

    // Apply EIP-55 checksum: capitalize letters where hash nibble >= 8
    std::ostringstream oss;
    oss << "0x";

    for (size_t i = 0; i < lowercase_addr.size(); i++) {
        char c = lowercase_addr[i];

        // Only apply checksum to letters (a-f), not digits (0-9)
        if (std::isalpha(static_cast<unsigned char>(c))) {
            // Get the corresponding nibble from the hash
            size_t hash_byte_index = i / 2;
            uint8_t hash_byte = hash[hash_byte_index];

            // Get the nibble (high or low 4 bits)
            uint8_t nibble = (i % 2 == 0) ? (hash_byte >> 4) : (hash_byte & 0x0F);

            // Capitalize if nibble >= 8
            if (nibble >= 8) {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
        }

        oss << c;
    }

    checksummed = oss.str();
    return true;
}

bool EIP55_ValidateChecksumAddress(const std::string& address) {
    // Remove 0x prefix if present
    std::string addr = address;
    if (addr.size() >= 2 && addr[0] == '0' && (addr[1] == 'x' || addr[1] == 'X')) {
        addr = addr.substr(2);
    }

    // Validate address length
    if (addr.size() != 40) {
        return false;
    }

    for (char c : addr) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }

    // Check if all lowercase or all uppercase (valid but unchecksummed)
    bool all_lower = true;
    bool all_upper = true;
    for (char c : addr) {
        if (std::isalpha(static_cast<unsigned char>(c))) {
            if (std::isupper(static_cast<unsigned char>(c))) {
                all_lower = false;
            } else {
                all_upper = false;
            }
        }
    }

    // If all lowercase or all uppercase, accept it (unchecksummed addresses are valid)
    if (all_lower || all_upper) {
        return true;
    }

    // Mixed case: verify EIP-55 checksum
    std::string checksummed;
    if (!EIP55_ToChecksumAddress(addr, checksummed)) {
        return false;
    }

    // Remove 0x prefix from checksummed address for comparison
    if (checksummed.size() >= 2 && checksummed[0] == '0' && checksummed[1] == 'x') {
        checksummed = checksummed.substr(2);
    }

    // Compare addresses
    return addr == checksummed;
}

bool BIP32_GetEthereumAddress(const BIP32ExtendedKey& extKey, std::string& address) {
    // Ethereum address generation:
    // 1. Get public key (uncompressed, 64 bytes without 0x04 prefix)
    // 2. Keccak256 hash the public key
    // 3. Take last 20 bytes of hash
    // 4. Convert to hex with 0x prefix

    std::vector<uint8_t> pubkey;

    if (extKey.isPrivate) {
        if (extKey.key.size() != 32) {
            return false;
        }
    } else if (extKey.key.size() != 33 && extKey.key.size() != 65) {
        return false;
    }

    auto* ctx = GetSecp256k1Context();
    if (ctx == nullptr) {
        return false;
    }
    secp256k1_pubkey pubkey_struct;
    if (extKey.isPrivate) {
        if (!secp256k1_ec_pubkey_create(ctx, &pubkey_struct, extKey.key.data())) {
            return false;
        }
    } else if (!secp256k1_ec_pubkey_parse(ctx, &pubkey_struct, extKey.key.data(),
                                          extKey.key.size())) {
        return false;
    }

    uint8_t pubkey_serialized[65];
    size_t pubkey_len = sizeof(pubkey_serialized);
    if (!secp256k1_ec_pubkey_serialize(ctx, pubkey_serialized, &pubkey_len, &pubkey_struct,
                                       SECP256K1_EC_UNCOMPRESSED) ||
        pubkey_len != 65) {
        SecureClear(pubkey_serialized, sizeof(pubkey_serialized));
        return false;
    }

    pubkey.assign(pubkey_serialized + 1, pubkey_serialized + 65);

    // Keccak256 hash of public key (64 bytes)
    std::array<uint8_t, 32> hash;
    if (!Keccak256(pubkey.data(), pubkey.size(), hash)) {
        return false;
    }

    // Take last 20 bytes of hash (generate lowercase address first)
    std::ostringstream oss;
    oss << "0x";
    for (size_t i = 12; i < 32; i++) {
        oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(hash[i]);
    }

    std::string lowercase_address = oss.str();

    // Apply EIP-55 checksum to the address
    if (!EIP55_ToChecksumAddress(lowercase_address, address)) {
        return false;
    }

    return !address.empty();
}

bool BIP44_DeriveEthereumAddressKey(const BIP32ExtendedKey& master, uint32_t account, bool change,
                                    uint32_t address_index, BIP32ExtendedKey& address_key) {
    // Ethereum BIP44 path: m/44'/60'/account'/change/address_index
    // 60 is the coin type for Ethereum
    std::ostringstream path_builder;
    path_builder << "m/44'/60'/" << account << "'/" << (change ? "1" : "0") << "/" << address_index;

    std::string path = path_builder.str();
    return BIP32_DerivePath(master, path, address_key);
}

bool BIP44_GetEthereumAddress(const BIP32ExtendedKey& master, uint32_t account, bool change,
                              uint32_t address_index, std::string& address) {
    BIP32ExtendedKey address_key;
    if (!BIP44_DeriveEthereumAddressKey(master, account, change, address_index, address_key)) {
        return false;
    }

    return BIP32_GetEthereumAddress(address_key, address);
}

bool BIP44_GenerateEthereumAddresses(const BIP32ExtendedKey& master, uint32_t account, bool change,
                                     uint32_t start_index, uint32_t count,
                                     std::vector<std::string>& addresses) {
    addresses.clear();
    addresses.reserve(count);

    for (uint32_t i = 0; i < count; i++) {
        std::string address;
        if (!BIP44_GetEthereumAddress(master, account, change, start_index + i, address)) {
            return false;
        }
        addresses.push_back(address);
    }

    return true;
}

// === Multi-Chain Helper Functions ===

uint32_t GetCoinType(ChainType chain) {
    switch (chain) {
        case ChainType::BITCOIN:
            return 0;
        case ChainType::BITCOIN_TESTNET:
        case ChainType::BITCOIN_SEGWIT:
        case ChainType::BITCOIN_SEGWIT_TESTNET:
            return 1;
        case ChainType::LITECOIN:
            return 2;  // BIP44 coin type for Litecoin
        case ChainType::LITECOIN_TESTNET:
            return 1;  // Testnet uses coin type 1
        case ChainType::ETHEREUM:
        case ChainType::ETHEREUM_TESTNET:
            return 60;
        case ChainType::BNB_CHAIN:
            return 714;
        case ChainType::POLYGON:
            return 966;
        case ChainType::AVALANCHE:
            return 9000;  // Avalanche C-Chain uses Ethereum derivation path
        case ChainType::ARBITRUM:
        case ChainType::OPTIMISM:
        case ChainType::BASE:
            return 60;  // EVM-compatible chains use Ethereum coin type
    }

    return 0;
}

std::string GetChainName(ChainType chain) {
    switch (chain) {
        case ChainType::BITCOIN:
            return "Bitcoin (Legacy)";
        case ChainType::BITCOIN_TESTNET:
            return "Bitcoin Testnet (Legacy)";
        case ChainType::BITCOIN_SEGWIT:
            return "Bitcoin (SegWit)";
        case ChainType::BITCOIN_SEGWIT_TESTNET:
            return "Bitcoin Testnet (SegWit)";
        case ChainType::LITECOIN:
            return "Litecoin";
        case ChainType::LITECOIN_TESTNET:
            return "Litecoin Testnet";
        case ChainType::ETHEREUM:
            return "Ethereum";
        case ChainType::ETHEREUM_TESTNET:
            return "Ethereum Testnet";
        case ChainType::BNB_CHAIN:
            return "BNB Chain";
        case ChainType::POLYGON:
            return "Polygon";
        case ChainType::AVALANCHE:
            return "Avalanche C-Chain";
        case ChainType::ARBITRUM:
            return "Arbitrum";
        case ChainType::OPTIMISM:
            return "Optimism";
        case ChainType::BASE:
            return "Base";
    }

    return "Unknown";
}

bool DeriveChainAddress(const BIP32ExtendedKey& master, ChainType chain, uint32_t account,
                        bool change, uint32_t address_index, std::string& address) {
    // Determine if this is a Bitcoin-like chain or EVM-compatible chain
    switch (chain) {
        case ChainType::BITCOIN:
            return BIP44_GetAddress(master, account, change, address_index, address, false);

        case ChainType::BITCOIN_TESTNET:
            return BIP44_GetAddress(master, account, change, address_index, address, true);

        case ChainType::BITCOIN_SEGWIT:
            return BIP84_GetAddress(master, account, change, address_index, address, false);

        case ChainType::BITCOIN_SEGWIT_TESTNET:
            return BIP84_GetAddress(master, account, change, address_index, address, true);

        case ChainType::LITECOIN: {
            BIP32ExtendedKey address_key;
            if (!BIP44_DeriveAddressKey(master, account, change, address_index, address_key,
                                        false)) {
                return false;
            }
            return BIP32_GetAddressWithVersion(address_key, address, 0x30);
        }

        case ChainType::LITECOIN_TESTNET: {
            BIP32ExtendedKey address_key;
            if (!BIP44_DeriveAddressKey(master, account, change, address_index, address_key,
                                        true)) {
                return false;
            }
            return BIP32_GetAddressWithVersion(address_key, address, 0x6F);
        }

        case ChainType::ETHEREUM:
        case ChainType::ETHEREUM_TESTNET:
        case ChainType::BNB_CHAIN:
        case ChainType::POLYGON:
        case ChainType::AVALANCHE:
        case ChainType::ARBITRUM:
        case ChainType::OPTIMISM:
        case ChainType::BASE:
            return BIP44_GetEthereumAddress(master, account, change, address_index, address);
    }

    return false;
}

// === Chain-Aware Address Validation ===

bool IsEVMChain(ChainType chain) {
    switch (chain) {
        case ChainType::ETHEREUM:
        case ChainType::ETHEREUM_TESTNET:
        case ChainType::BNB_CHAIN:
        case ChainType::POLYGON:
        case ChainType::AVALANCHE:
        case ChainType::ARBITRUM:
        case ChainType::OPTIMISM:
        case ChainType::BASE:
            return true;
        case ChainType::BITCOIN:
        case ChainType::BITCOIN_TESTNET:
        case ChainType::BITCOIN_SEGWIT:
        case ChainType::BITCOIN_SEGWIT_TESTNET:
        case ChainType::LITECOIN:
        case ChainType::LITECOIN_TESTNET:
            return false;
    }

    return false;
}

bool IsBitcoinChain(ChainType chain) {
    switch (chain) {
        case ChainType::BITCOIN:
        case ChainType::BITCOIN_TESTNET:
        case ChainType::BITCOIN_SEGWIT:
        case ChainType::BITCOIN_SEGWIT_TESTNET:
        case ChainType::LITECOIN:
        case ChainType::LITECOIN_TESTNET:
            return true;
        case ChainType::ETHEREUM:
        case ChainType::ETHEREUM_TESTNET:
        case ChainType::BNB_CHAIN:
        case ChainType::POLYGON:
        case ChainType::AVALANCHE:
        case ChainType::ARBITRUM:
        case ChainType::OPTIMISM:
        case ChainType::BASE:
            return false;
    }

    return false;
}

bool IsValidAddressFormat(const std::string& address, ChainType chain) {
    if (IsEVMChain(chain)) {
        // EVM address validation: 0x + 40 hex characters
        if (address.size() < 2 || address[0] != '0' || (address[1] != 'x' && address[1] != 'X')) {
            return false;
        }

        std::string addr = address.substr(2);
        if (addr.size() != 40) {
            return false;
        }

        // Validate hex characters
        for (char c : addr) {
            if (!std::isxdigit(static_cast<unsigned char>(c))) {
                return false;
            }
        }

        // Validate EIP-55 checksum if address has mixed case
        return EIP55_ValidateChecksumAddress(address);
    } else if (IsBitcoinChain(chain)) {
        if (address.empty() || address.size() > 90) {
            return false;
        }
        for (char c : address) {
            if (std::isspace(static_cast<unsigned char>(c))) {
                return false;
            }
        }

        const bool litecoin = chain == ChainType::LITECOIN || chain == ChainType::LITECOIN_TESTNET;
        const bool testnet = chain == ChainType::BITCOIN_TESTNET ||
                             chain == ChainType::BITCOIN_SEGWIT_TESTNET ||
                             chain == ChainType::LITECOIN_TESTNET;

        const std::string segwit_hrp =
            litecoin ? (testnet ? "tltc" : "ltc") : (testnet ? "tb" : "bc");
        const std::string segwit_prefix = segwit_hrp + "1";

        if (address.size() >= segwit_prefix.size() &&
            address.compare(0, segwit_prefix.size(), segwit_prefix) == 0) {
            std::string hrp;
            int witness_version = -1;
            std::vector<uint8_t> witness_program;
            if (!Bech32_Decode(address, hrp, witness_version, witness_program)) {
                return false;
            }
            return hrp == segwit_hrp;
        }

        std::vector<uint8_t> payload;
        if (!DecodeBase58Check(address, payload) || payload.size() != 21) {
            return false;
        }

        const uint8_t version = payload[0];
        if (litecoin) {
            if (testnet) {
                return version == 0x6F || version == 0x3A || version == 0xC4;
            }
            return version == 0x30 || version == 0x32 || version == 0x05;
        }
        if (testnet) {
            return version == 0x6F || version == 0xC4;
        }
        return version == 0x00 || version == 0x05;
    }

    return false;
}

std::optional<ChainType> DetectAddressChain(const std::string& address) {
    if (address.empty()) {
        return std::nullopt;
    }

    // Check for EVM address (0x + 40 hex characters)
    if (address.size() == 42 && address[0] == '0' && (address[1] == 'x' || address[1] == 'X')) {
        std::string addr = address.substr(2);
        bool valid_hex = true;
        for (char c : addr) {
            if (!std::isxdigit(static_cast<unsigned char>(c))) {
                valid_hex = false;
                break;
            }
        }

        if (valid_hex) {
            // Validate EIP-55 checksum
            if (EIP55_ValidateChecksumAddress(address)) {
                // Default to Ethereum for valid EVM addresses
                // Note: Cannot distinguish between different EVM chains by address alone
                return ChainType::ETHEREUM;
            }
        }
    }

    // Check for Bitcoin mainnet addresses
    if (address.size() >= 26 && address.size() <= 35) {
        char first = address[0];
        if (first == '1' || first == '3') {
            return ChainType::BITCOIN;
        } else if (address.substr(0, 3) == "bc1") {
            return ChainType::BITCOIN;
        } else if (first == 'm' || first == 'n' || first == '2') {
            return ChainType::BITCOIN_TESTNET;
        } else if (address.substr(0, 3) == "tb1") {
            return ChainType::BITCOIN_TESTNET;
        }
    }

    return std::nullopt;
}

// === TOTP (Time-based One-Time Password) Functions ===

bool HMAC_SHA1(const std::vector<uint8_t>& key, const uint8_t* data, size_t data_len,
               std::vector<uint8_t>& out) {
    out.clear();
    if (key.size() > static_cast<size_t>(INT_MAX) || data_len > static_cast<size_t>(INT_MAX) ||
        (data_len > 0 && data == nullptr)) {
        return false;
    }
#ifdef _WIN32
    return BCryptHmac(BCRYPT_SHA1_ALGORITHM, 20, key.data(), key.size(), data, data_len, out);
#else
    static const uint8_t empty_input = 0;
    const uint8_t* input = data_len > 0 ? data : &empty_input;
    std::array<uint8_t, EVP_MAX_MD_SIZE> digest{};
    unsigned int out_len = 0;
    if (HMAC(EVP_sha1(), key.empty() ? nullptr : key.data(), static_cast<int>(key.size()), input,
             static_cast<int>(data_len), digest.data(), &out_len) == nullptr ||
        out_len != 20) {
        SecureClear(digest.data(), digest.size());
        return false;
    }
    out.assign(digest.data(), digest.data() + out_len);
    SecureClear(digest.data(), digest.size());
    return true;
#endif
}

bool GenerateTOTPSecret(std::vector<uint8_t>& secret, size_t length) {
    if (length < 16) {
        length = 20;
    }
    secret.resize(length);
    if (!RandBytes(secret.data(), secret.size())) {
        SecureWipeVector(secret);
        return false;
    }
    return true;
}

// Base32 alphabet (RFC 4648)
static const char BASE32_ALPHABET[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

std::string Base32Encode(const std::vector<uint8_t>& data) {
    if (data.empty())
        return "";

    std::string result;
    result.reserve((data.size() * 8 + 4) / 5);

    uint32_t buffer = 0;
    int bitsLeft = 0;

    for (uint8_t byte : data) {
        buffer = (buffer << 8) | byte;
        bitsLeft += 8;
        while (bitsLeft >= 5) {
            bitsLeft -= 5;
            result += BASE32_ALPHABET[(buffer >> bitsLeft) & 0x1F];
        }
    }

    if (bitsLeft > 0) {
        result += BASE32_ALPHABET[(buffer << (5 - bitsLeft)) & 0x1F];
    }

    // Add padding to make length multiple of 8
    while (result.size() % 8 != 0) {
        result += '=';
    }

    return result;
}

std::vector<uint8_t> Base32Decode(const std::string& encoded) {
    std::vector<uint8_t> result;
    if (encoded.empty() || encoded.size() > 1024)
        return result;

    size_t data_end = encoded.size();
    while (data_end > 0 && encoded[data_end - 1] == '=') {
        --data_end;
    }
    const size_t padding = encoded.size() - data_end;

    const size_t rem = data_end % 8;
    if (rem == 1 || rem == 3 || rem == 6) {
        return result;
    }
    if (padding != 0) {
        const size_t expected_padding = (8 - rem) % 8;
        if (encoded.size() % 8 != 0 || padding != expected_padding) {
            return result;
        }
    }

    uint32_t buffer = 0;
    int bitsLeft = 0;

    for (size_t i = 0; i < data_end; ++i) {
        char c = encoded[i];
        int value = -1;
        if (c >= 'A' && c <= 'Z') {
            value = c - 'A';
        } else if (c >= 'a' && c <= 'z') {
            value = c - 'a';
        } else if (c >= '2' && c <= '7') {
            value = c - '2' + 26;
        }

        if (value < 0) {
            SecureWipeVector(result);
            return std::vector<uint8_t>();
        }

        buffer = (buffer << 5) | static_cast<uint32_t>(value);
        bitsLeft += 5;

        if (bitsLeft >= 8) {
            bitsLeft -= 8;
            result.push_back(static_cast<uint8_t>((buffer >> bitsLeft) & 0xFF));
        }
    }

    if (bitsLeft >= 5) {
        SecureWipeVector(result);
        return std::vector<uint8_t>();
    }
    if (bitsLeft > 0 && (buffer & ((1u << bitsLeft) - 1)) != 0) {
        SecureWipeVector(result);
        return std::vector<uint8_t>();
    }

    return result;
}

// === Bech32 (BIP173/BIP350) implementation ===

namespace Bech32 {
static const char* CHARSET = "qpzry9x8gf2tvdw0s3jn54khce6mua7l";

static uint32_t PolyMod(const std::vector<uint8_t>& values) {
    uint32_t chk = 1;
    for (uint8_t v : values) {
        uint8_t b = (chk >> 25);
        chk = (chk & 0x1ffffff) << 5 ^ v;
        if ((b >> 0) & 1)
            chk ^= 0x3b6a57b2;
        if ((b >> 1) & 1)
            chk ^= 0x26508e6d;
        if ((b >> 2) & 1)
            chk ^= 0x1ea119fa;
        if ((b >> 3) & 1)
            chk ^= 0x3d4233dd;
        if ((b >> 4) & 1)
            chk ^= 0x2a1462b3;
    }
    return chk;
}

static std::vector<uint8_t> HrpExpand(const std::string& hrp) {
    std::vector<uint8_t> ret;
    ret.reserve(hrp.size() * 2 + 1);
    for (char c : hrp)
        ret.push_back(static_cast<uint8_t>(static_cast<unsigned char>(c) >> 5));
    ret.push_back(0);
    for (char c : hrp)
        ret.push_back(static_cast<uint8_t>(static_cast<unsigned char>(c) & 31u));
    return ret;
}

static bool ConvertBits(const std::vector<uint8_t>& data, int frombits, int tobits, bool pad,
                        std::vector<uint8_t>& out) {
    uint32_t acc = 0;
    int bits = 0;
    uint32_t maxv = (1 << tobits) - 1;
    for (uint8_t value : data) {
        acc = (acc << frombits) | value;
        bits += frombits;
        while (bits >= tobits) {
            bits -= tobits;
            out.push_back(static_cast<uint8_t>((acc >> bits) & maxv));
        }
    }
    if (pad) {
        if (bits > 0) {
            out.push_back(static_cast<uint8_t>((acc << (tobits - bits)) & maxv));
        }
    } else if (bits >= frombits || ((acc << (tobits - bits)) & maxv)) {
        return false;
    }
    return true;
}

const uint32_t BECH32_CONST = 1;
const uint32_t BECH32M_CONST = 0x2bc830a3;

}  // namespace Bech32

std::string Bech32_Encode(const std::string& hrp, int witness_version,
                          const std::vector<uint8_t>& witness_program) {
    // Validate witness version (BIP141 allows 0-16)
    if (witness_version < 0 || witness_version > 16) {
        return "";
    }
    if (witness_version == 0) {
        if (witness_program.size() != 20 && witness_program.size() != 32) {
            return "";
        }
    } else if (witness_program.size() < 2 || witness_program.size() > 40) {
        return "";
    }

    if (hrp.empty() || hrp.size() > 83) {
        return "";
    }
    for (char c : hrp) {
        if (c < 33 || c > 126 || (c >= 'A' && c <= 'Z')) {
            return "";
        }
    }

    std::vector<uint8_t> data;
    data.push_back(static_cast<uint8_t>(witness_version));
    if (!Bech32::ConvertBits(witness_program, 8, 5, true, data)) {
        return "";
    }

    std::vector<uint8_t> combined = Bech32::HrpExpand(hrp);
    combined.insert(combined.end(), data.begin(), data.end());
    combined.resize(combined.size() + 6, 0);

    uint32_t spec_const = (witness_version == 0) ? Bech32::BECH32_CONST : Bech32::BECH32M_CONST;
    uint32_t mod = Bech32::PolyMod(combined) ^ spec_const;

    std::string ret = hrp + "1";
    for (uint8_t p : data) {
        // SECURITY FIX: Validate index is within CHARSET bounds (0-31)
        if (p >= 32) {
            return "";  // Invalid Bech32 data
        }
        ret += Bech32::CHARSET[p];
    }
    for (int i = 0; i < 6; ++i) {
        ret += Bech32::CHARSET[(mod >> (5 * (5 - i))) & 31];
    }
    if (ret.size() > 90) {
        return "";
    }
    return ret;
}

bool Bech32_Decode(const std::string& address, std::string& hrp, int& witness_version,
                   std::vector<uint8_t>& witness_program) {
    hrp.clear();
    witness_version = -1;
    witness_program.clear();

    if (address.size() > 90) {
        return false;
    }

    size_t pos = address.rfind('1');
    if (pos == std::string::npos || pos == 0 || pos + 7 > address.size()) {
        return false;
    }

    hrp = address.substr(0, pos);
    for (char c : hrp) {
        if (c < 33 || c > 126 || (c >= 'A' && c <= 'Z'))
            return false;
    }

    std::vector<uint8_t> data;
    for (size_t i = pos + 1; i < address.size(); ++i) {
        const char* p = strchr(Bech32::CHARSET, address[i]);
        if (!p)
            return false;
        data.push_back(static_cast<uint8_t>(p - Bech32::CHARSET));
    }

    std::vector<uint8_t> combined = Bech32::HrpExpand(hrp);
    combined.insert(combined.end(), data.begin(), data.end());

    uint32_t mod = Bech32::PolyMod(combined);
    uint32_t spec_const = 0;
    if (mod == Bech32::BECH32_CONST)
        spec_const = Bech32::BECH32_CONST;
    else if (mod == Bech32::BECH32M_CONST)
        spec_const = Bech32::BECH32M_CONST;
    else
        return false;

    if (data.empty())
        return false;
    witness_version = data[0];
    if (witness_version > 16)
        return false;

    // Check Bech32/Bech32m consistency
    if (witness_version == 0 && spec_const != Bech32::BECH32_CONST)
        return false;
    if (witness_version > 0 && spec_const != Bech32::BECH32M_CONST)
        return false;

    std::vector<uint8_t> program_5bit(data.begin() + 1, data.end() - 6);
    if (!Bech32::ConvertBits(program_5bit, 5, 8, false, witness_program)) {
        return false;
    }

    if (witness_program.size() < 2 || witness_program.size() > 40)
        return false;
    if (witness_version == 0 && witness_program.size() != 20 && witness_program.size() != 32)
        return false;

    return true;
}

// === BIP84 implementation ===

bool BIP84_DeriveAddressKey(const BIP32ExtendedKey& master, uint32_t account, bool change,
                            uint32_t address_index, BIP32ExtendedKey& address_key, bool testnet) {
    // BIP84 path: m / 84' / coin_type' / account' / change / address_index
    std::ostringstream path_builder;
    path_builder << "m/84'/";
    path_builder << (testnet ? "1'" : "0'") << "/";
    path_builder << account << "'/";
    path_builder << (change ? "1" : "0") << "/";
    path_builder << address_index;

    return BIP32_DerivePath(master, path_builder.str(), address_key);
}

bool BIP32_GetSegWitAddress(const BIP32ExtendedKey& extKey, std::string& address, bool testnet) {
    address.clear();
    std::vector<uint8_t> pubkey;

    if (extKey.isPrivate) {
        if (!DerivePublicKey(extKey.key, pubkey)) {
            return false;
        }
    } else {
        if (extKey.key.size() != 33) {
            return false;
        }
        auto* ctx = GetSecp256k1Context();
        if (ctx == nullptr) {
            return false;
        }
        secp256k1_pubkey pubkey_struct;
        if (!secp256k1_ec_pubkey_parse(ctx, &pubkey_struct, extKey.key.data(), extKey.key.size())) {
            return false;
        }
        pubkey = extKey.key;
    }

    // Hash160 of public key
    std::array<uint8_t, 32> sha_hash;
    if (!SHA256(pubkey.data(), pubkey.size(), sha_hash)) {
        return false;
    }

    std::array<uint8_t, 20> pubkey_hash;
    if (!RIPEMD160(sha_hash.data(), sha_hash.size(), pubkey_hash)) {
        return false;
    }

    std::vector<uint8_t> witness_program(pubkey_hash.begin(), pubkey_hash.end());
    address = Bech32_Encode(testnet ? "tb" : "bc", 0, witness_program);

    return !address.empty();
}

bool BIP84_GetAddress(const BIP32ExtendedKey& master, uint32_t account, bool change,
                      uint32_t address_index, std::string& address, bool testnet) {
    BIP32ExtendedKey address_key;
    if (!BIP84_DeriveAddressKey(master, account, change, address_index, address_key, testnet)) {
        return false;
    }
    return BIP32_GetSegWitAddress(address_key, address, testnet);
}

// === BIP143 SegWit Signature Hashing ===

bool CreateSegWitSigHash(const BitcoinTransaction& tx, size_t input_index,
                         const std::string& prev_script_pubkey, uint64_t amount,
                         std::array<uint8_t, 32>& sighash) {
    // SECURITY FIX: Validate input_index is within bounds
    if (input_index >= tx.inputs.size()) {
        return false;
    }

    // BIP143 SigHash algorithm for SegWit v0
    // Format:
    // 1. nVersion (4-byte)
    // 2. hashPrevouts (32-byte)
    // 3. hashSequence (32-byte)
    // 4. outpoint (32-byte hash + 4-byte index)
    // 5. scriptCode of the input (serialized as a len-prefixed string)
    // 6. value of the output spent by this input (8-byte)
    // 7. nSequence of the input (4-byte)
    // 8. hashOutputs (32-byte)
    // 9. nLocktime (4-byte)
    // 10. sighash type (4-byte)

    std::vector<uint8_t> data;

    // 1. nVersion
    data.push_back(tx.version & 0xFF);
    data.push_back((tx.version >> 8) & 0xFF);
    data.push_back((tx.version >> 16) & 0xFF);
    data.push_back((tx.version >> 24) & 0xFF);

    // 2. hashPrevouts
    std::vector<uint8_t> prevouts_raw;
    for (const auto& input : tx.inputs) {
        std::vector<uint8_t> txid_bytes;
        if (!HexToBytes(input.txid, txid_bytes) || txid_bytes.size() != 32) {
            return false;
        }
        std::reverse(txid_bytes.begin(), txid_bytes.end());
        prevouts_raw.insert(prevouts_raw.end(), txid_bytes.begin(), txid_bytes.end());
        WriteUInt32LE(prevouts_raw, input.vout);
    }
    std::array<uint8_t, 32> hashPrevouts;
    std::array<uint8_t, 32> mid_hash;
    if (!SHA256(prevouts_raw.data(), prevouts_raw.size(), mid_hash) ||
        !SHA256(mid_hash.data(), mid_hash.size(), hashPrevouts)) {
        return false;
    }
    data.insert(data.end(), hashPrevouts.begin(), hashPrevouts.end());

    // 3. hashSequence
    std::vector<uint8_t> sequences_raw;
    for (const auto& input : tx.inputs) {
        WriteUInt32LE(sequences_raw, input.sequence);
    }
    std::array<uint8_t, 32> hashSequence;
    if (!SHA256(sequences_raw.data(), sequences_raw.size(), mid_hash) ||
        !SHA256(mid_hash.data(), mid_hash.size(), hashSequence)) {
        return false;
    }
    data.insert(data.end(), hashSequence.begin(), hashSequence.end());

    // 4. outpoint
    const auto& current_input = tx.inputs[input_index];
    std::vector<uint8_t> txid_bytes;
    if (!HexToBytes(current_input.txid, txid_bytes) || txid_bytes.size() != 32) {
        return false;
    }
    std::reverse(txid_bytes.begin(), txid_bytes.end());
    data.insert(data.end(), txid_bytes.begin(), txid_bytes.end());
    WriteUInt32LE(data, current_input.vout);

    // 5. scriptCode
    // For P2WPKH, scriptCode is 0x1976a914<hash160>88ac
    std::vector<uint8_t> script_pubkey_bytes;
    if (!HexToBytes(prev_script_pubkey, script_pubkey_bytes)) {
        return false;
    }
    if (script_pubkey_bytes.size() == 22 && script_pubkey_bytes[0] == 0x00 &&
        script_pubkey_bytes[1] == 0x14) {
        // It's a P2WPKH output
        WriteVarInt(data, 25);
        data.push_back(0x76);
        data.push_back(0xa9);
        data.push_back(0x14);
        data.insert(data.end(), script_pubkey_bytes.begin() + 2, script_pubkey_bytes.end());
        data.push_back(0x88);
        data.push_back(0xac);
    } else {
        // Fallback or generic handling
        WriteVarInt(data, script_pubkey_bytes.size());
        data.insert(data.end(), script_pubkey_bytes.begin(), script_pubkey_bytes.end());
    }

    // 6. amount
    for (int i = 0; i < 8; ++i) {
        data.push_back((amount >> (8 * i)) & 0xFF);
    }

    // 7. nSequence
    data.push_back(current_input.sequence & 0xFF);
    data.push_back((current_input.sequence >> 8) & 0xFF);
    data.push_back((current_input.sequence >> 16) & 0xFF);
    data.push_back((current_input.sequence >> 24) & 0xFF);

    // 8. hashOutputs
    std::vector<uint8_t> outputs_raw;
    for (const auto& output : tx.outputs) {
        // amount (8-byte)
        for (int i = 0; i < 8; ++i) {
            outputs_raw.push_back((output.amount >> (8 * i)) & 0xFF);
        }
        // scriptPubKey
        std::vector<uint8_t> spk;
        if (!HexToBytes(output.script_pubkey, spk)) {
            return false;
        }
        WriteVarInt(outputs_raw, spk.size());
        outputs_raw.insert(outputs_raw.end(), spk.begin(), spk.end());
    }
    std::array<uint8_t, 32> hashOutputs;
    if (!SHA256(outputs_raw.data(), outputs_raw.size(), mid_hash) ||
        !SHA256(mid_hash.data(), mid_hash.size(), hashOutputs)) {
        return false;
    }
    data.insert(data.end(), hashOutputs.begin(), hashOutputs.end());

    // 9. nLocktime
    data.push_back(tx.locktime & 0xFF);
    data.push_back((tx.locktime >> 8) & 0xFF);
    data.push_back((tx.locktime >> 16) & 0xFF);
    data.push_back((tx.locktime >> 24) & 0xFF);

    // 10. SIGHASH_ALL (0x01000000)
    data.push_back(0x01);
    data.push_back(0x00);
    data.push_back(0x00);
    data.push_back(0x00);

    // Final double SHA256
    if (!SHA256(data.data(), data.size(), mid_hash) ||
        !SHA256(mid_hash.data(), mid_hash.size(), sighash)) {
        return false;
    }

    return true;
}

std::string GenerateTOTP(const std::vector<uint8_t>& secret, uint64_t timestamp, uint32_t timestep,
                         uint32_t digits) {
    static const uint32_t kPowersOfTen[] = {1,      10,      100,      1000,     10000,
                                            100000, 1000000, 10000000, 100000000};
    if (secret.empty() || timestep == 0 || digits < 6 || digits > 8) {
        return "";
    }

    if (timestamp == 0) {
        timestamp = static_cast<uint64_t>(std::time(nullptr));
    }

    uint64_t counter = timestamp / timestep;

    uint8_t counter_bytes[8];
    for (int i = 7; i >= 0; --i) {
        counter_bytes[i] = static_cast<uint8_t>(counter & 0xFF);
        counter >>= 8;
    }

    std::vector<uint8_t> hmac_result;
    if (!HMAC_SHA1(secret, counter_bytes, sizeof(counter_bytes), hmac_result) ||
        hmac_result.size() != 20) {
        SecureWipeVector(hmac_result);
        return "";
    }

    const size_t offset = static_cast<size_t>(hmac_result[19] & 0x0Fu);
    uint32_t binary = (static_cast<uint32_t>(hmac_result[offset] & 0x7Fu) << 24) |
                      (static_cast<uint32_t>(hmac_result[offset + 1] & 0xFFu) << 16) |
                      (static_cast<uint32_t>(hmac_result[offset + 2] & 0xFFu) << 8) |
                      static_cast<uint32_t>(hmac_result[offset + 3] & 0xFFu);
    SecureWipeVector(hmac_result);

    const uint32_t otp = binary % kPowersOfTen[digits];

    std::ostringstream oss;
    oss << std::setw(static_cast<int>(digits)) << std::setfill('0') << otp;
    return oss.str();
}

bool VerifyTOTP(const std::vector<uint8_t>& secret, const std::string& code, uint32_t window,
                uint32_t timestep, uint32_t digits) {
    if (secret.empty() || code.size() != digits || timestep == 0) {
        return false;
    }
    for (char c : code) {
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }

    const uint64_t current_time = static_cast<uint64_t>(std::time(nullptr));

    for (int64_t i = -static_cast<int64_t>(window); i <= static_cast<int64_t>(window); ++i) {
        const int64_t time_offset = i * static_cast<int64_t>(timestep);
        const uint64_t check_time = time_offset < 0
                                        ? current_time - static_cast<uint64_t>(-time_offset)
                                        : current_time + static_cast<uint64_t>(time_offset);
        std::string expected_code = GenerateTOTP(secret, check_time, timestep, digits);

        if (code.size() == expected_code.size()) {
            volatile unsigned char diff = 0;
            for (size_t j = 0; j < code.size(); ++j) {
                diff = static_cast<unsigned char>(diff | (code[j] ^ expected_code[j]));
            }
            if (diff == 0) {
                return true;
            }
        }
    }

    return false;
}

std::string GenerateTOTPUri(const std::string& secret_base32, const std::string& account_name,
                            const std::string& issuer) {
    auto percentEncode = [](const std::string& value) {
        std::ostringstream encoded;
        encoded << std::uppercase << std::hex;
        for (unsigned char c : value) {
            const bool isUnreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                      (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
                                      c == '~';
            if (isUnreserved) {
                encoded << static_cast<char>(c);
            } else {
                encoded << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(c);
            }
        }
        return encoded.str();
    };

    const std::string encodedIssuer = percentEncode(issuer);
    const std::string encodedAccount = percentEncode(account_name);

    std::ostringstream uri;
    uri << "otpauth://totp/" << encodedIssuer << ":" << encodedAccount
        << "?secret=" << secret_base32 << "&issuer=" << encodedIssuer
        << "&algorithm=SHA1&digits=6&period=30";
    return uri.str();
}

// === Secure Random String Generation ===
std::string GenerateSecureRandomString(size_t byteLength) {
    std::vector<uint8_t> buffer(byteLength);
    ScopedWipe wipe(buffer);
    if (buffer.empty() || !RandBytes(buffer.data(), buffer.size())) {
        return "";
    }

    std::ostringstream oss;
    oss << std::hex << std::setfill('0');
    for (const auto& byte : buffer) {
        oss << std::setw(2) << static_cast<int>(byte);
    }

    return oss.str();
}

}  // namespace Crypto
