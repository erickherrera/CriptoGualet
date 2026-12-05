#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace TransportSecurity {

enum class Method {
    Get,
    Post,
};

// One outbound HTTP request. The transport layer, not the caller, decides the
// TLS version, certificate validation, redirect policy, and key-exchange
// groups. Callers supply only endpoint and payload data.
struct Request {
    Method method = Method::Get;
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;

    // Optional HTTP Basic authentication. Used only by the local Bitcoin RPC
    // client; the credentials are never logged.
    std::string basic_auth_user;
    std::string basic_auth_password;

    std::int32_t timeout_ms = 15000;
    std::int32_t connect_timeout_ms = 5000;
    size_t max_response_bytes = 8 * 1024 * 1024;

    // Plain HTTP is permitted only for loopback endpoints and only when the
    // caller explicitly opts in (e.g. a local bitcoind RPC listener).
    bool allow_insecure_loopback = false;
};

struct Response {
    bool transport_ok = false;
    long status_code = 0;
    std::string body;
    std::string error;

    bool Ok() const {
        return transport_ok && status_code >= 200 && status_code < 300;
    }
};

struct TlsPolicy {
    std::string min_version;
    std::string groups;
    bool hybrid_key_exchange = false;
};

// Reads the process-wide policy from CryptoPolicy. Kept as a separate function
// so callers can display the active transport configuration in diagnostics.
TlsPolicy GetTlsPolicy();

// True for HTTPS, or for explicit loopback HTTP when allow_insecure_loopback is
// set. Rejects missing hosts, userinfo, control characters, and fragments.
bool IsSecureEndpoint(const std::string& url, bool allow_insecure_loopback);

// Performs a single request with certificate and hostname verification,
// redirects disabled, a bounded response body, and the active TLS policy.
Response Perform(const Request& request);

std::string DescribeTlsPolicy();

}  // namespace TransportSecurity
