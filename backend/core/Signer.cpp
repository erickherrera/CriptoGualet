#include "Signer.h"

#include "CryptoPolicy.h"

namespace Crypto {
namespace {

class Secp256k1Signer final : public Signer {
  public:
    SignatureScheme Scheme() const override {
        return SignatureScheme::Secp256k1Ecdsa;
    }

    const char* Name() const override {
        return "ECDSA-secp256k1";
    }

    bool Sign(const std::vector<uint8_t>& privateKey, const std::array<uint8_t, 32>& hash,
              ECDSASignature& signature) const override {
        return SignHash(privateKey, hash, signature);
    }

    bool SignRecoverable(const std::vector<uint8_t>& privateKey,
                         const std::array<uint8_t, 32>& hash,
                         RecoverableSignature& signature) const override {
        return SignHashRecoverable(privateKey, hash, signature);
    }

    bool Verify(const std::vector<uint8_t>& publicKey, const std::array<uint8_t, 32>& hash,
                const ECDSASignature& signature) const override {
        return VerifySignature(publicKey, hash, signature);
    }

    bool DerivePublicKey(const std::vector<uint8_t>& privateKey,
                         std::vector<uint8_t>& publicKey) const override {
        return Crypto::DerivePublicKey(privateKey, publicKey);
    }
};

}  // namespace

const Signer& GetSigner() {
    // CryptoPolicy validates that only a supported signature scheme is active.
    // Keeping this as a function-local static makes the selection cheap and
    // gives future implementations a single routing point.
    static const Secp256k1Signer secp256k1;
    static_cast<void>(GetPolicy());
    return secp256k1;
}

}  // namespace Crypto
