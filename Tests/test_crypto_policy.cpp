#include <algorithm>
#include <array>
#include <iostream>
#include <string>
#include <vector>

#include "../backend/core/include/Crypto.h"
#include "../backend/core/include/CryptoPolicy.h"
#include "../backend/core/include/Signer.h"

namespace {
int g_failures = 0;

void Check(bool condition, const std::string& description) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << description << '\n';
    if (!condition) {
        ++g_failures;
    }
}

bool HasRecord(const std::vector<Crypto::AlgorithmRecord>& records, const std::string& id) {
    return std::any_of(records.begin(), records.end(), [&id](const Crypto::AlgorithmRecord& r) {
        return r.id == id;
    });
}
}  // namespace

int main() {
    std::cout << "Crypto policy and inventory audit\n";
    std::cout << "---------------------------------\n";

    const Crypto::Policy defaultPolicy = Crypto::GetPolicy();
    std::string error;
    Check(Crypto::ValidatePolicy(defaultPolicy, &error), "default policy validates: " + error);
    Check(defaultPolicy.aead == "AES-256-GCM", "default AEAD is AES-256-GCM");
    Check(defaultPolicy.kdf_iterations >= 210000, "default KDF work factor is acceptable");
    Check(defaultPolicy.signature == "ECDSA-secp256k1",
          "protocol-fixed secp256k1 is explicit in policy");
    Check(defaultPolicy.tls_min_version == "1.2" || defaultPolicy.tls_min_version == "1.3",
          "TLS minimum version is configured");

    const std::vector<Crypto::AlgorithmRecord> inventory = Crypto::Inventory();
    Check(!inventory.empty(), "inventory is populated");
    Check(HasRecord(inventory, "ecc-secp256k1"), "inventory records secp256k1/ECDSA");
    Check(HasRecord(inventory, "rsa-pki"), "inventory records RSA/PKI dependency");
    Check(HasRecord(inventory, "tls-ecdhe"), "inventory records TLS key exchange");
    Check(HasRecord(inventory, "aes-256-gcm"), "inventory records AES-256-GCM");
    Check(HasRecord(inventory, "windows-dpapi"), "inventory records Windows DPAPI");
    Check(HasRecord(inventory, "shared-symbols-legacy"),
          "inventory records the legacy CryptoAPI/SharedSymbols path");

    const std::string policyText = Crypto::DescribePolicy();
    Check(policyText.find("valid=true") != std::string::npos, "policy diagnostics report validity");
    const std::string inventoryText = Crypto::DescribeInventoryMarkdown();
    Check(inventoryText.find("ecc-secp256k1") != std::string::npos,
          "inventory renders as Markdown");

    Crypto::Policy hybrid = defaultPolicy;
    hybrid.profile = "pqc-transition";
    hybrid.tls_min_version = "1.3";
    hybrid.tls_groups = "X25519MLKEM768:X25519:P-256";
    hybrid.hybrid_key_exchange = true;
    hybrid.kdf_iterations = 700000;
    error.clear();
    Check(Crypto::ValidatePolicy(hybrid, &error), "hybrid policy validates: " + error);
    Check(Crypto::SetPolicyForTesting(hybrid), "hybrid policy can be activated for testing");
    Check(Crypto::GetPolicy().hybrid_key_exchange, "active policy reports hybrid key exchange");

    // The policy gate must not break the approved AEAD implementation.
    const std::vector<uint8_t> key(32, 0x42);
    const std::vector<uint8_t> plaintext{'s', 'e', 'e', 'd'};
    const std::vector<uint8_t> aad{'v', '1'};
    std::vector<uint8_t> ciphertext;
    std::vector<uint8_t> iv;
    std::vector<uint8_t> tag;
    Check(Crypto::AES_GCM_Encrypt(key, plaintext, aad, ciphertext, iv, tag),
          "AES-GCM encrypts under active policy");
    std::vector<uint8_t> decrypted;
    Check(Crypto::AES_GCM_Decrypt(key, ciphertext, aad, iv, tag, decrypted),
          "AES-GCM decrypts under active policy");
    Check(decrypted == plaintext, "AES-GCM round trip preserves plaintext");

    // A seed vault must carry its own work factor so a policy change does not
    // strand existing records.
    const std::vector<std::string> mnemonic{"abandon", "ability", "able"};
    Crypto::EncryptedSeed encryptedSeed;
    Check(Crypto::EncryptSeedPhrase("test-password", mnemonic, encryptedSeed),
          "seed encryption uses the active work factor");
    Check(encryptedSeed.format_version == 2, "seed encryption emits the v2 envelope");
    Check(encryptedSeed.iteration_count == 700000, "seed envelope records the work factor used");
    std::vector<std::string> recovered;
    Check(Crypto::DecryptSeedPhrase("test-password", encryptedSeed, recovered),
          "seed decryption uses the recorded work factor");
    Check(recovered == mnemonic, "seed round trip preserves the mnemonic");

    Crypto::EncryptedSeed tamperedHeader = encryptedSeed;
    tamperedHeader.encrypted_data[9] = 99;  // unsupported KDF identifier
    std::vector<std::string> tamperedMnemonic;
    Check(!Crypto::DecryptSeedPhrase("test-password", tamperedHeader, tamperedMnemonic),
          "seed envelope rejects a tampered algorithm identifier");

    Crypto::EncryptedSeed tamperedCiphertext = encryptedSeed;
    tamperedCiphertext.encrypted_data.back() ^= 0x01;
    Check(!Crypto::DecryptSeedPhrase("test-password", tamperedCiphertext, tamperedMnemonic),
          "seed envelope rejects tampered ciphertext");

    // Legacy v1 blobs must remain readable after the v2 migration.
    Crypto::EncryptedSeed legacy;
    legacy.salt.assign(32, 0x5A);
    legacy.iteration_count = 600000;
    legacy.format_version = 1;
    std::vector<uint8_t> legacyKey;
    Check(Crypto::PBKDF2_HMAC_SHA512("legacy-password", legacy.salt.data(), legacy.salt.size(),
                                     600000, legacyKey, 32),
          "legacy seed key derives");
    const std::vector<uint8_t> legacyPlaintext{'a', 'b', 'a', 'n', 'd', 'o', 'n'};
    std::vector<uint8_t> legacyCiphertext;
    std::vector<uint8_t> legacyIv;
    std::vector<uint8_t> legacyTag;
    Check(Crypto::AES_GCM_Encrypt(legacyKey, legacyPlaintext, {}, legacyCiphertext, legacyIv,
                                  legacyTag),
          "legacy seed payload encrypts");
    legacy.encrypted_data.insert(legacy.encrypted_data.end(), legacyIv.begin(), legacyIv.end());
    legacy.encrypted_data.insert(legacy.encrypted_data.end(), legacyTag.begin(), legacyTag.end());
    legacy.encrypted_data.insert(legacy.encrypted_data.end(), legacyCiphertext.begin(),
                                 legacyCiphertext.end());
    std::vector<std::string> legacyRecovered;
    Check(Crypto::DecryptSeedPhrase("legacy-password", legacy, legacyRecovered),
          "legacy v1 seed envelope still decrypts");
    Check(legacyRecovered.size() == 1 && legacyRecovered[0] == "abandon",
          "legacy seed plaintext is preserved");

    const Crypto::Signer& signer = Crypto::GetSigner();
    Check(signer.Scheme() == Crypto::SignatureScheme::Secp256k1Ecdsa,
          "active signer reports the secp256k1 scheme");
    Check(std::string(signer.Name()) == "ECDSA-secp256k1", "active signer exposes its algorithm");
    std::vector<uint8_t> signerPrivateKey(32, 0);
    signerPrivateKey.back() = 1;
    std::vector<uint8_t> signerPublicKey;
    Check(signer.DerivePublicKey(signerPrivateKey, signerPublicKey), "signer derives a public key");
    const std::array<uint8_t, 32> signingHash{};
    Crypto::ECDSASignature signerSignature;
    Check(signer.Sign(signerPrivateKey, signingHash, signerSignature), "signer signs a hash");
    Check(signer.Verify(signerPublicKey, signingHash, signerSignature),
          "signer verifies its signature");

    Crypto::ResetPolicyForTesting();
    Check(!Crypto::GetPolicy().hybrid_key_exchange, "testing override can be reset");

    Crypto::Policy invalidProfile = defaultPolicy;
    invalidProfile.profile = "unknown-profile";
    Check(!Crypto::ValidatePolicy(invalidProfile, &error), "unknown profiles are rejected");

    Crypto::Policy invalidHybrid = hybrid;
    invalidHybrid.tls_min_version = "1.2";
    Check(!Crypto::ValidatePolicy(invalidHybrid, &error), "hybrid key exchange requires TLS 1.3");

    Crypto::Policy missingGroup = hybrid;
    missingGroup.tls_groups = "X25519:P-256";
    Check(!Crypto::ValidatePolicy(missingGroup, &error),
          "hybrid key exchange requires an ML-KEM group");

    if (g_failures != 0) {
        std::cerr << g_failures << " crypto policy check(s) failed\n";
        return 1;
    }
    std::cout << "All crypto policy checks passed\n";
    return 0;
}
