#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Crypto {

// Quantum exposure of an algorithm family. This is a planning classification,
// not a statement that a cryptanalytic break exists today.
enum class QuantumRisk {
    None,
    GroverReduced,  // Symmetric primitive: Grover halves the effective strength.
    ShorBroken,     // Public-key primitive: Shor's algorithm breaks it.
    Unknown,
};

// How long the protected data must remain confidential or authentic.
enum class DataLifetime {
    Session,
    Short,
    Long,
    Decades,
};

enum class MigrationPriority {
    P0,  // Long-lived secrets, PKI, code signing, release integrity.
    P1,  // Session confidentiality and high-value API traffic.
    P2,  // Symmetric data-at-rest controls that remain strong.
    P3,  // Protocol-fixed identifiers that cannot be changed unilaterally.
};

const char* ToString(QuantumRisk risk);
const char* ToString(DataLifetime lifetime);
const char* ToString(MigrationPriority priority);

// A single cryptographic use found in the application or its trust boundary.
// The inventory is intentionally explicit about protocol-fixed algorithms:
// a wallet cannot replace secp256k1 ECDSA for a public chain that requires it.
struct AlgorithmRecord {
    std::string id;
    std::string name;
    std::string family;
    std::string where;
    std::string protects;
    QuantumRisk risk = QuantumRisk::Unknown;
    DataLifetime lifetime = DataLifetime::Session;
    MigrationPriority priority = MigrationPriority::P3;
    bool protocol_fixed = false;
    std::string migration;
};

// Central, runtime-configurable cryptographic policy.
//
// Feature code must not choose algorithms directly. It should call the
// primitives in Crypto.h, which are backed by this policy. The policy can be
// selected at process start with:
//
//   CRIPTOGUALET_CRYPTO_PROFILE=compatibility|balanced|pqc-transition
//   CRIPTOGUALET_TLS_MIN_VERSION=1.2|1.3
//   CRIPTOGUALET_TLS_GROUPS=X25519MLKEM768:X25519:P-256
//   CRIPTOGUALET_PQC_HYBRID=1|0
//
// "balanced" is the safe default. "pqc-transition" enables TLS 1.3 with the
// X25519MLKEM768 hybrid group and should be rolled out only after the API
// providers in the deployment environment have been tested.
struct Policy {
    std::string profile = "balanced";

    std::string aead = "AES-256-GCM";
    size_t aead_key_bytes = 32;
    size_t aead_nonce_bytes = 12;
    size_t aead_tag_bytes = 16;

    std::string hash = "SHA-256";
    // Changing the KDF or MAC requires a versioned envelope that records the
    // algorithm identifier; the current format has no such field.
    std::string kdf = "PBKDF2-HMAC-SHA512";
    uint32_t kdf_iterations = 600000;
    std::string mac = "HMAC-SHA256";

    // Public-chain signature algorithm. This is protocol-fixed for the
    // supported chains and is reported here so its risk is visible rather than
    // hidden in feature code.
    std::string signature = "ECDSA-secp256k1";

    // RFC 6238 requires HMAC-SHA1. It is the only permitted SHA-1 use.
    std::string totp_mac = "HMAC-SHA1";

    // Transport policy applied by TransportSecurity.
    std::string tls_min_version = "1.2";
    std::string tls_groups = "X25519:P-256";
    bool hybrid_key_exchange = false;
};

// Returns the process-wide policy. Reads environment overrides once and then
// caches the result.
Policy GetPolicy();

// Test-only override. The override remains in effect until reset.
bool SetPolicyForTesting(const Policy& policy);
void ResetPolicyForTesting();

// Validates that the policy only names algorithms this build actually
// implements and that its parameters meet the project's minimums.
bool ValidatePolicy(const Policy& policy, std::string* error = nullptr);

// Returns the inventory of first-party and trust-boundary cryptographic uses.
std::vector<AlgorithmRecord> Inventory();

// Human-readable diagnostics used by tests and the system diagnostics view.
std::string DescribePolicy();
std::string DescribeInventoryMarkdown();

}  // namespace Crypto
