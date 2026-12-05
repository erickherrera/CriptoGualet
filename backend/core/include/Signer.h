#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "Crypto.h"

namespace Crypto {

// Signature algorithms are a policy dimension, not a property of a wallet
// feature. The current implementation is secp256k1 ECDSA because the supported
// public chains require it. Adding a PQC or hybrid chain means adding a new
// Signer implementation and selecting it through CryptoPolicy.
enum class SignatureScheme {
    Secp256k1Ecdsa,
};

class Signer {
  public:
    virtual ~Signer() = default;

    virtual SignatureScheme Scheme() const = 0;
    virtual const char* Name() const = 0;

    virtual bool Sign(const std::vector<uint8_t>& privateKey, const std::array<uint8_t, 32>& hash,
                      ECDSASignature& signature) const = 0;
    virtual bool SignRecoverable(const std::vector<uint8_t>& privateKey,
                                 const std::array<uint8_t, 32>& hash,
                                 RecoverableSignature& signature) const = 0;
    virtual bool Verify(const std::vector<uint8_t>& publicKey, const std::array<uint8_t, 32>& hash,
                        const ECDSASignature& signature) const = 0;
    virtual bool DerivePublicKey(const std::vector<uint8_t>& privateKey,
                                 std::vector<uint8_t>& publicKey) const = 0;
};

// Returns the signer selected by the active CryptoPolicy.
const Signer& GetSigner();

}  // namespace Crypto
