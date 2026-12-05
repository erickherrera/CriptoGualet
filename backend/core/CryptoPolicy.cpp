#include "CryptoPolicy.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <sstream>

namespace Crypto {
namespace {

std::mutex& PolicyMutex() {
    static std::mutex mutex;
    return mutex;
}

std::optional<Policy>& PolicyOverride() {
    static std::optional<Policy> override;
    return override;
}

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

std::string GetEnv(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    size_t valueSize = 0;
    if (_dupenv_s(&value, &valueSize, name) != 0 || value == nullptr) {
        return {};
    }
    std::string result(value);
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string() : std::string(value);
#endif
}

bool ParseBool(const std::string& value, bool fallback) {
    const std::string lowered = Lower(value);
    if (lowered == "1" || lowered == "true" || lowered == "yes" || lowered == "on") {
        return true;
    }
    if (lowered == "0" || lowered == "false" || lowered == "no" || lowered == "off") {
        return false;
    }
    return fallback;
}

bool ContainsMlKem(const std::string& groups) {
    const std::string upper = [&groups] {
        std::string value = groups;
        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });
        return value;
    }();
    return upper.find("MLKEM") != std::string::npos || upper.find("ML-KEM") != std::string::npos;
}

Policy LoadPolicyFromEnvironment() {
    Policy policy;
    const std::string profileEnv = GetEnv("CRIPTOGUALET_CRYPTO_PROFILE");
    const std::string requestedProfile = Lower(profileEnv.empty() ? "balanced" : profileEnv);

    policy.profile = requestedProfile;
    if (requestedProfile == "compatibility") {
        policy.tls_min_version = "1.2";
        policy.tls_groups.clear();
        policy.hybrid_key_exchange = false;
    } else if (requestedProfile == "pqc-transition" || requestedProfile == "pqc") {
        policy.profile = "pqc-transition";
        policy.tls_min_version = "1.3";
        policy.tls_groups = "X25519MLKEM768:X25519:P-256";
        policy.hybrid_key_exchange = true;
    } else {
        // "balanced" and invalid names use the defaults above. Invalid names
        // deliberately survive into ValidatePolicy() so a typo is visible.
        policy.tls_min_version = "1.2";
        policy.tls_groups = "X25519:P-256";
        policy.hybrid_key_exchange = false;
    }

    const std::string minVersion = GetEnv("CRIPTOGUALET_TLS_MIN_VERSION");
    if (!minVersion.empty()) {
        policy.tls_min_version = minVersion;
    }

    const std::string groups = GetEnv("CRIPTOGUALET_TLS_GROUPS");
    if (!groups.empty()) {
        policy.tls_groups = groups;
    }

    const std::string hybrid = GetEnv("CRIPTOGUALET_PQC_HYBRID");
    if (!hybrid.empty()) {
        policy.hybrid_key_exchange = ParseBool(hybrid, policy.hybrid_key_exchange);
    }

    // A hybrid group list without an explicit switch is treated as an opt-in.
    // This prevents a half-configured deployment from claiming hybrid support
    // while negotiating a classical group.
    if (ContainsMlKem(policy.tls_groups)) {
        policy.hybrid_key_exchange = true;
        if (minVersion.empty()) {
            policy.tls_min_version = "1.3";
        }
    }
    if (policy.hybrid_key_exchange && groups.empty() && !ContainsMlKem(policy.tls_groups)) {
        policy.tls_groups = "X25519MLKEM768:X25519:P-256";
        if (minVersion.empty()) {
            policy.tls_min_version = "1.3";
        }
    }

    return policy;
}

std::string MarkdownCell(std::string value) {
    std::replace(value.begin(), value.end(), '|', '/');
    std::replace(value.begin(), value.end(), '\n', ' ');
    return value;
}

AlgorithmRecord MakeRecord(std::string id, std::string name, std::string family, std::string where,
                           std::string protects, QuantumRisk risk, DataLifetime lifetime,
                           MigrationPriority priority, bool protocolFixed, std::string migration) {
    AlgorithmRecord record;
    record.id = std::move(id);
    record.name = std::move(name);
    record.family = std::move(family);
    record.where = std::move(where);
    record.protects = std::move(protects);
    record.risk = risk;
    record.lifetime = lifetime;
    record.priority = priority;
    record.protocol_fixed = protocolFixed;
    record.migration = std::move(migration);
    return record;
}

}  // namespace

const char* ToString(QuantumRisk risk) {
    switch (risk) {
        case QuantumRisk::None:
            return "none";
        case QuantumRisk::GroverReduced:
            return "Grover-reduced";
        case QuantumRisk::ShorBroken:
            return "Shor-broken";
        case QuantumRisk::Unknown:
            return "unknown";
    }
    return "unknown";
}

const char* ToString(DataLifetime lifetime) {
    switch (lifetime) {
        case DataLifetime::Session:
            return "session";
        case DataLifetime::Short:
            return "short (<5y)";
        case DataLifetime::Long:
            return "long (5-15y)";
        case DataLifetime::Decades:
            return "decades (15y+)";
    }
    return "unknown";
}

const char* ToString(MigrationPriority priority) {
    switch (priority) {
        case MigrationPriority::P0:
            return "P0";
        case MigrationPriority::P1:
            return "P1";
        case MigrationPriority::P2:
            return "P2";
        case MigrationPriority::P3:
            return "P3";
    }
    return "P3";
}

Policy GetPolicy() {
    std::lock_guard<std::mutex> lock(PolicyMutex());
    if (PolicyOverride().has_value()) {
        return *PolicyOverride();
    }

    // Load once. Environment variables are process-start configuration; they
    // are intentionally not re-read on every request.
    static const Policy policy = LoadPolicyFromEnvironment();
    return policy;
}

bool SetPolicyForTesting(const Policy& policy) {
    std::string error;
    if (!ValidatePolicy(policy, &error)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(PolicyMutex());
    PolicyOverride() = policy;
    return true;
}

void ResetPolicyForTesting() {
    std::lock_guard<std::mutex> lock(PolicyMutex());
    PolicyOverride().reset();
}

bool ValidatePolicy(const Policy& policy, std::string* error) {
    auto fail = [error](const std::string& message) {
        if (error != nullptr) {
            *error = message;
        }
        return false;
    };

    if (policy.profile != "compatibility" && policy.profile != "balanced" &&
        policy.profile != "pqc-transition") {
        return fail("unknown crypto profile: " + policy.profile);
    }
    if (policy.profile == "pqc-transition" && !policy.hybrid_key_exchange) {
        return fail("pqc-transition profile requires hybrid key exchange");
    }
    if (policy.profile == "compatibility" && policy.hybrid_key_exchange) {
        return fail("compatibility profile must not enable hybrid key exchange");
    }

    if (policy.aead != "AES-256-GCM") {
        return fail("unsupported AEAD: " + policy.aead);
    }
    if (policy.aead_key_bytes != 32 || policy.aead_nonce_bytes != 12 ||
        policy.aead_tag_bytes != 16) {
        return fail("AES-256-GCM parameters must be 32-byte key, 12-byte nonce, 16-byte tag");
    }

    if (policy.hash != "SHA-256") {
        return fail("unsupported hash: " + policy.hash);
    }
    // The current on-disk format has no algorithm identifier. Only the
    // registered implementation can be selected until the versioned envelope
    // lands; the policy still centralizes the choice and makes the constraint
    // explicit.
    if (policy.kdf != "PBKDF2-HMAC-SHA512") {
        return fail("unsupported KDF for the current data format: " + policy.kdf);
    }
    if (policy.kdf_iterations < 210000 || policy.kdf_iterations > 10000000) {
        return fail("KDF iterations must be between 210000 and 10000000");
    }
    if (policy.mac != "HMAC-SHA256") {
        return fail("unsupported MAC for the current data format: " + policy.mac);
    }
    if (policy.signature != "ECDSA-secp256k1") {
        return fail("unsupported signature algorithm: " + policy.signature);
    }
    if (policy.totp_mac != "HMAC-SHA1") {
        return fail("unsupported TOTP MAC: " + policy.totp_mac);
    }
    if (policy.tls_min_version != "1.2" && policy.tls_min_version != "1.3") {
        return fail("TLS minimum version must be 1.2 or 1.3");
    }
    if (policy.hybrid_key_exchange) {
        if (policy.tls_min_version != "1.3") {
            return fail("hybrid key exchange requires TLS 1.3");
        }
        if (!ContainsMlKem(policy.tls_groups)) {
            return fail("hybrid key exchange requires an ML-KEM group such as X25519MLKEM768");
        }
    } else if (ContainsMlKem(policy.tls_groups)) {
        return fail("ML-KEM group configured without hybrid_key_exchange enabled");
    }

    return true;
}

std::vector<AlgorithmRecord> Inventory() {
    std::vector<AlgorithmRecord> records;

    records.push_back(
        MakeRecord("ecc-secp256k1", "ECDSA on secp256k1", "ECC",
                   "backend/core/Crypto.cpp; backend/core/Signer.cpp; BIP32/BIP44 derivation",
                   "Wallet private keys, transaction authorization, on-chain identity",
                   QuantumRisk::ShorBroken, DataLifetime::Decades, MigrationPriority::P0, true,
                   "Protocol-fixed for BTC/ETH/LTC. Track BIP-360/P2QRH and chain-level PQC "
                   "signatures; signing is isolated behind the implemented Signer interface; "
                   "avoid address reuse."));

    records.push_back(MakeRecord(
        "rsa-pki", "RSA / ECDSA certificate authentication", "RSA/ECC",
        "TLS trust chains for BlockCypher, Etherscan, CoinGecko; GitHub and code-signing PKI",
        "Server authentication, release integrity, long-lived trust", QuantumRisk::ShorBroken,
        DataLifetime::Decades, MigrationPriority::P0, false,
        "Pilot ML-DSA-65/87 certificates and composite code-signing certificates; require "
        "PQC support in procurement; keep classical chain validation for compatibility."));

    records.push_back(MakeRecord(
        "tls-ecdhe", "TLS ECDHE / hybrid key exchange", "ECC/ML-KEM",
        "TransportSecurity via CPR/libcurl; Qt Network image downloads and RPC test",
        "Session confidentiality and integrity for API traffic", QuantumRisk::ShorBroken,
        DataLifetime::Session, MigrationPriority::P1, false,
        "Prefer TLS 1.3 with X25519MLKEM768, then X25519/P-256 fallback; verify negotiated "
        "group in staging; require vendor hybrid support."));

    records.push_back(MakeRecord(
        "aes-256-gcm", "AES-256-GCM", "AES",
        "backend/core/Crypto.cpp (seed encryption, database blob encryption)",
        "BIP39 seed and long-lived wallet records at rest", QuantumRisk::GroverReduced,
        DataLifetime::Decades, MigrationPriority::P2, false,
        "Keep 256-bit keys. The seed-vault v2 envelope now carries algorithm IDs, MAC/KDF "
        "parameters, and iterations; extend the same format to DB blobs and backups."));

    records.push_back(MakeRecord(
        "sqlcipher", "SQLCipher AES-256-CBC + HMAC-SHA512", "AES/SHA-2",
        "backend/database/src/DatabaseManager.cpp",
        "User accounts, wallet metadata, transaction history, TOTP state",
        QuantumRisk::GroverReduced, DataLifetime::Long, MigrationPriority::P2, false,
        "Pin and monitor SQLCipher; document KDF/PRAGMA settings; test backup and key rotation "
        "paths before changing the cipher mode."));

    records.push_back(MakeRecord(
        "pbkdf2-sha512", "PBKDF2-HMAC-SHA512", "KDF",
        "backend/core/Crypto.cpp; backend/repository/src/WalletRepository.cpp",
        "Wallet and database encryption keys derived from the user password",
        QuantumRisk::GroverReduced, DataLifetime::Decades, MigrationPriority::P2, false,
        "Raise work factor as hardware improves; evaluate Argon2id for new records while "
        "keeping PBKDF2 verification for existing data."));

    records.push_back(MakeRecord(
        "pbkdf2-sha256", "PBKDF2-HMAC-SHA256", "KDF",
        "backend/core/Auth.cpp (password hashes, machine-bound seed key)",
        "Password verification and local seed-vault wrapping", QuantumRisk::GroverReduced,
        DataLifetime::Long, MigrationPriority::P2, false,
        "Version the stored hash format; migrate new passwords to Argon2id; raise or retire "
        "the legacy 100k-iteration helper; retain verification until users rotate."));

    records.push_back(MakeRecord(
        "hmac-sha256", "HMAC-SHA256", "MAC",
        "backend/core/Crypto.cpp (seed verifier); backend/core/Auth.cpp (backup codes)",
        "Integrity and domain-separated verification of long-lived secrets",
        QuantumRisk::GroverReduced, DataLifetime::Long, MigrationPriority::P2, false,
        "No algorithm change required; keep domain separation and constant-time comparison."));

    records.push_back(MakeRecord(
        "sha-256", "SHA-256", "SHA-2",
        "backend/core/Crypto.cpp (checksums, BIP32, address hashing); backup-code hashes",
        "Address integrity, key derivation inputs, backup-code verification",
        QuantumRisk::GroverReduced, DataLifetime::Long, MigrationPriority::P2, false,
        "No change required for 256-bit security; use SHA-512 where a larger collision "
        "margin is needed."));

    records.push_back(MakeRecord(
        "hmac-sha1-totp", "HMAC-SHA1 (TOTP only)", "SHA-1",
        "backend/core/Crypto.cpp (RFC 6238 TOTP)", "Second-factor authentication codes",
        QuantumRisk::GroverReduced, DataLifetime::Long, MigrationPriority::P2, true,
        "RFC 6238 requires SHA-1. Isolate it from general hashing and plan WebAuthn/passkeys "
        "as a phishing-resistant, crypto-agile alternative."));

    records.push_back(MakeRecord(
        "keccak-256", "Keccak-256", "Keccak",
        "backend/core/Crypto.cpp (Ethereum address derivation)", "Ethereum account identifiers",
        QuantumRisk::GroverReduced, DataLifetime::Decades, MigrationPriority::P3, true,
        "Protocol-fixed; no action beyond monitoring Ethereum's PQC roadmap."));

    records.push_back(
        MakeRecord("windows-dpapi", "Windows DPAPI", "OS cryptography",
                   "backend/core/Auth.cpp (seed_vault); backend/core/Crypto.cpp",
                   "Machine-bound encrypted seed files", QuantumRisk::Unknown,
                   DataLifetime::Decades, MigrationPriority::P2, false,
                   "Confirm Microsoft's PQC/HSM roadmap per supported Windows version; add a "
                   "PQ-hybrid envelope around the DPAPI blob so the outer layer can be rotated."));

    records.push_back(
        MakeRecord("shared-symbols-legacy", "CryptoAPI PROV_RSA_FULL RNG + duplicate SHA-256",
                   "OS RNG/SHA-2", "backend/utils/SharedSymbols.cpp",
                   "Legacy address helper; the provider name does not mean RSA signing is used",
                   QuantumRisk::Unknown, DataLifetime::Session, MigrationPriority::P1, false,
                   "Not part of the wallet signing path. Retire the helper or route it through "
                   "Crypto::RandBytes/SHA256 and BCryptGenRandom; do not add new callers."));

    const Policy policy = GetPolicy();
    records.push_back(MakeRecord(
        "active-tls-policy", "Active TLS policy (" + policy.tls_groups + ")", "TLS",
        "CryptoPolicy -> TransportSecurity -> CPR/libcurl",
        "Current process-wide transport configuration", QuantumRisk::ShorBroken,
        DataLifetime::Session,
        policy.hybrid_key_exchange ? MigrationPriority::P2 : MigrationPriority::P1, false,
        policy.hybrid_key_exchange
            ? "Hybrid key exchange is enabled; the classical X25519 component remains "
              "Shor-broken, but ML-KEM protects the session if X25519 falls. Verify every "
              "endpoint in staging and monitor for fallback to classical groups."
            : "Set CRIPTOGUALET_CRYPTO_PROFILE=pqc-transition after provider validation to "
              "enable X25519MLKEM768."));

    return records;
}

std::string DescribePolicy() {
    const Policy policy = GetPolicy();
    std::string error;
    const bool valid = ValidatePolicy(policy, &error);

    std::ostringstream out;
    out << "profile=" << policy.profile << '\n';
    out << "aead=" << policy.aead << " (" << policy.aead_key_bytes * 8 << "-bit key, "
        << policy.aead_nonce_bytes << "-byte nonce, " << policy.aead_tag_bytes << "-byte tag)\n";
    out << "hash=" << policy.hash << '\n';
    out << "kdf=" << policy.kdf << " (" << policy.kdf_iterations << " iterations)\n";
    out << "mac=" << policy.mac << '\n';
    out << "signature=" << policy.signature << " (protocol-fixed)\n";
    out << "totp=" << policy.totp_mac << " (protocol requirement)\n";
    out << "tls_min=" << policy.tls_min_version << '\n';
    out << "tls_groups=" << (policy.tls_groups.empty() ? "<library default>" : policy.tls_groups)
        << '\n';
    out << "hybrid_key_exchange=" << (policy.hybrid_key_exchange ? "true" : "false") << '\n';
    out << "valid=" << (valid ? "true" : "false");
    if (!valid) {
        out << " (" << error << ')';
    }
    out << '\n';
    return out.str();
}

std::string DescribeInventoryMarkdown() {
    std::ostringstream out;
    out << "| ID | Algorithm | Where | Risk | Data lifetime | Priority | Fixed | Migration |\n";
    out << "| --- | --- | --- | --- | --- | --- | --- | --- |\n";
    for (const auto& record : Inventory()) {
        out << "| " << MarkdownCell(record.id) << " | " << MarkdownCell(record.name) << " | "
            << MarkdownCell(record.where) << " | " << ToString(record.risk) << " | "
            << ToString(record.lifetime) << " | " << ToString(record.priority) << " | "
            << (record.protocol_fixed ? "yes" : "no") << " | " << MarkdownCell(record.migration)
            << " |\n";
    }
    return out.str();
}

}  // namespace Crypto
