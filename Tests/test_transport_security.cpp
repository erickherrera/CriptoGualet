#include <cstdlib>
#include <iostream>
#include <string>

#include "../backend/blockchain/include/TransportSecurity.h"
#include "../backend/core/include/CryptoPolicy.h"

namespace {
int g_failures = 0;

void Check(bool condition, const std::string& description) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << description << '\n';
    if (!condition) {
        ++g_failures;
    }
}
}  // namespace

int main() {
    std::cout << "Transport security policy audit\n";
    std::cout << "-------------------------------\n";

    Check(TransportSecurity::IsSecureEndpoint("https://api.example.com/v1", false),
          "HTTPS endpoints are accepted");
    Check(!TransportSecurity::IsSecureEndpoint("http://api.example.com/v1", true),
          "public plaintext HTTP is rejected even with opt-in");
    Check(TransportSecurity::IsSecureEndpoint("http://127.0.0.1:8332", true),
          "explicit loopback HTTP is accepted");
    Check(TransportSecurity::IsSecureEndpoint("http://localhost:8332", true),
          "localhost HTTP is accepted with opt-in");
    Check(!TransportSecurity::IsSecureEndpoint("http://localhost:8332", false),
          "loopback HTTP requires explicit opt-in");
    Check(!TransportSecurity::IsSecureEndpoint("https://user:pass@example.com", false),
          "userinfo in URLs is rejected");
    Check(!TransportSecurity::IsSecureEndpoint("https://example.com/#fragment", false),
          "URL fragments are rejected");
    Check(!TransportSecurity::IsSecureEndpoint("https://", false), "missing host is rejected");
    Check(!TransportSecurity::IsSecureEndpoint("https://example.com/\nInjected", false),
          "control characters are rejected");

    const TransportSecurity::TlsPolicy defaultTls = TransportSecurity::GetTlsPolicy();
    Check(defaultTls.min_version == "1.2" || defaultTls.min_version == "1.3",
          "TLS minimum version is populated");

    Crypto::Policy hybrid = Crypto::GetPolicy();
    hybrid.profile = "pqc-transition";
    hybrid.tls_min_version = "1.3";
    hybrid.tls_groups = "X25519MLKEM768:X25519:P-256";
    hybrid.hybrid_key_exchange = true;
    Check(Crypto::SetPolicyForTesting(hybrid), "hybrid policy activates for transport test");

    const TransportSecurity::TlsPolicy hybridTls = TransportSecurity::GetTlsPolicy();
    Check(hybridTls.min_version == "1.3", "hybrid policy raises TLS minimum to 1.3");
    Check(hybridTls.groups.find("X25519MLKEM768") != std::string::npos,
          "hybrid group list includes X25519MLKEM768");
    Check(hybridTls.hybrid_key_exchange, "transport reports hybrid key exchange enabled");
    Check(TransportSecurity::DescribeTlsPolicy().find("hybrid_key_exchange=true") !=
              std::string::npos,
          "transport diagnostics show hybrid mode");

    TransportSecurity::Request rejected;
    rejected.url = "http://api.example.com";
    rejected.allow_insecure_loopback = true;
    const TransportSecurity::Response rejectedResponse = TransportSecurity::Perform(rejected);
    Check(!rejectedResponse.transport_ok, "transport rejects public plaintext HTTP");

    TransportSecurity::Request badHeader;
    badHeader.url = "https://example.com/";
    badHeader.headers.emplace_back("X-Test", "value\r\nInjected: yes");
    const TransportSecurity::Response badHeaderResponse = TransportSecurity::Perform(badHeader);
    Check(!badHeaderResponse.transport_ok, "transport rejects CRLF header injection");

    // Optional live check. CI and normal local runs stay offline and
    // deterministic; release engineering enables this during the canary.
    if (std::getenv("CRIPTOGUALET_PQC_NETWORK_TEST") != nullptr) {
        TransportSecurity::Request live;
        live.url = "https://api.blockcypher.com/v1/btc/main";
        live.timeout_ms = 15000;
        live.connect_timeout_ms = 5000;
        const TransportSecurity::Response liveResponse = TransportSecurity::Perform(live);
        Check(liveResponse.transport_ok, "live hybrid TLS request completed (status " +
                                             std::to_string(liveResponse.status_code) + ")");

        Crypto::ResetPolicyForTesting();
        const TransportSecurity::Response balancedResponse = TransportSecurity::Perform(live);
        Check(balancedResponse.transport_ok, "live balanced TLS request completed (status " +
                                                 std::to_string(balancedResponse.status_code) +
                                                 ")");
    }

    Crypto::ResetPolicyForTesting();

    if (g_failures != 0) {
        std::cerr << g_failures << " transport security check(s) failed\n";
        return 1;
    }
    std::cout << "All transport security checks passed\n";
    return 0;
}
