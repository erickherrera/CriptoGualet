#include "TransportSecurity.h"

#include "../core/include/CryptoPolicy.h"

#include <cpr/cpr.h>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <sstream>

namespace TransportSecurity {
namespace {

struct ParsedUrl {
    std::string scheme;
    std::string host;
    bool valid = false;
};

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return value;
}

ParsedUrl ParseUrl(const std::string& url) {
    ParsedUrl parsed;
    if (url.empty() || url.size() > 2048) {
        return parsed;
    }
    for (unsigned char c : url) {
        if (std::iscntrl(c) || std::isspace(c)) {
            return parsed;
        }
    }
    if (url.find('#') != std::string::npos) {
        return parsed;
    }

    const size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos || schemeEnd == 0) {
        return parsed;
    }
    parsed.scheme = Lower(url.substr(0, schemeEnd));

    const size_t authorityStart = schemeEnd + 3;
    const size_t authorityEnd = url.find_first_of("/?", authorityStart);
    std::string authority = url.substr(authorityStart, authorityEnd == std::string::npos
                                                           ? std::string::npos
                                                           : authorityEnd - authorityStart);
    if (authority.empty() || authority.find('@') != std::string::npos) {
        return parsed;
    }

    if (!authority.empty() && authority.front() == '[') {
        const size_t close = authority.find(']');
        if (close == std::string::npos || close == 1) {
            return parsed;
        }
        parsed.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size() && authority[close + 1] != ':') {
            return parsed;
        }
    } else {
        const size_t colon = authority.find(':');
        parsed.host = authority.substr(0, colon);
    }

    parsed.host = Lower(parsed.host);
    if (!parsed.host.empty() && parsed.host.back() == '.') {
        parsed.host.pop_back();
    }
    parsed.valid = !parsed.host.empty();
    return parsed;
}

bool IsLoopbackHost(const std::string& host) {
    if (host == "localhost" || host == "::1") {
        return true;
    }
    if (host.rfind("127.", 0) != 0) {
        return false;
    }

    int dots = 0;
    size_t partStart = 0;
    for (size_t i = 0; i <= host.size(); ++i) {
        if (i == host.size() || host[i] == '.') {
            if (i == partStart || i - partStart > 3) {
                return false;
            }
            int part = 0;
            for (size_t j = partStart; j < i; ++j) {
                if (!std::isdigit(static_cast<unsigned char>(host[j]))) {
                    return false;
                }
                part = part * 10 + (host[j] - '0');
            }
            if (part > 255) {
                return false;
            }
            if (i < host.size()) {
                ++dots;
            }
            partStart = i + 1;
        }
    }
    return dots == 3;
}

bool IsValidHeaderName(const std::string& name) {
    if (name.empty() || name.size() > 256) {
        return false;
    }
    for (unsigned char c : name) {
        if (!std::isalnum(c) && c != '-' && c != '_') {
            return false;
        }
    }
    return true;
}

bool IsValidHeaderValue(const std::string& value) {
    if (value.size() > 8192) {
        return false;
    }
    for (unsigned char c : value) {
        if (c == '\r' || c == '\n' || c == '\0') {
            return false;
        }
    }
    return true;
}

long CurlTlsVersion(const std::string& minVersion) {
    return minVersion == "1.3" ? CURL_SSLVERSION_TLSv1_3 : CURL_SSLVERSION_TLSv1_2;
}

}  // namespace

TlsPolicy GetTlsPolicy() {
    const Crypto::Policy policy = Crypto::GetPolicy();
    TlsPolicy tls;
    tls.min_version = policy.tls_min_version;
    tls.groups = policy.tls_groups;
    tls.hybrid_key_exchange = policy.hybrid_key_exchange;
    return tls;
}

bool IsSecureEndpoint(const std::string& url, bool allow_insecure_loopback) {
    const ParsedUrl parsed = ParseUrl(url);
    if (!parsed.valid) {
        return false;
    }
    if (parsed.scheme == "https") {
        return true;
    }
    return parsed.scheme == "http" && allow_insecure_loopback && IsLoopbackHost(parsed.host);
}

Response Perform(const Request& request) {
    Response result;

    if (!IsSecureEndpoint(request.url, request.allow_insecure_loopback)) {
        result.error = "endpoint rejected by transport policy";
        return result;
    }
    if (request.timeout_ms <= 0 || request.connect_timeout_ms <= 0 ||
        request.connect_timeout_ms > request.timeout_ms) {
        result.error = "invalid timeout configuration";
        return result;
    }
    if (request.max_response_bytes == 0) {
        result.error = "invalid response size limit";
        return result;
    }
    for (const auto& header : request.headers) {
        if (!IsValidHeaderName(header.first) || !IsValidHeaderValue(header.second)) {
            result.error = "invalid request header";
            return result;
        }
    }

    const TlsPolicy tls = GetTlsPolicy();
    cpr::Session session;
    session.SetUrl(cpr::Url{request.url});
    session.SetTimeout(cpr::Timeout{request.timeout_ms});
    session.SetConnectTimeout(cpr::ConnectTimeout{request.connect_timeout_ms});
    session.SetRedirect(cpr::Redirect{false});

    cpr::SslOptions ssl;
    ssl.verify_host = true;
    ssl.verify_peer = true;
    ssl.enable_alpn = true;
    ssl.ssl_version = CurlTlsVersion(tls.min_version);
    session.SetSslOptions(ssl);

    cpr::Header headers;
    for (const auto& header : request.headers) {
        headers[header.first] = header.second;
    }
    if (!headers.empty()) {
        session.SetHeader(headers);
    }

    if (!request.basic_auth_user.empty()) {
        session.SetAuth(cpr::Authentication{request.basic_auth_user, request.basic_auth_password,
                                            cpr::AuthMode::BASIC});
    }

    if (request.method == Method::Post) {
        session.SetBody(cpr::Body{request.body});
    }

    const auto handle = session.GetCurlHolder();
    if (!handle || handle->handle == nullptr) {
        result.error = "TLS session initialization failed";
        return result;
    }

#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(handle->handle, CURLOPT_PROTOCOLS_STR,
                     request.allow_insecure_loopback ? "http,https" : "https");
#else
    curl_easy_setopt(
        handle->handle, CURLOPT_PROTOCOLS,
        request.allow_insecure_loopback ? (CURLPROTO_HTTP | CURLPROTO_HTTPS) : CURLPROTO_HTTPS);
#endif

#if LIBCURL_VERSION_NUM >= 0x074900
    if (!tls.groups.empty()) {
        const CURLcode groupResult =
            curl_easy_setopt(handle->handle, CURLOPT_SSL_EC_CURVES, tls.groups.c_str());
        if (groupResult != CURLE_OK && tls.hybrid_key_exchange) {
            // A hybrid deployment must fail closed rather than silently
            // negotiating a classical-only group.
            result.error = "configured hybrid TLS group is not supported by this TLS backend";
            return result;
        }
    }
#else
    if (tls.hybrid_key_exchange) {
        result.error = "hybrid TLS group configuration requires libcurl 7.73 or newer";
        return result;
    }
#endif

    bool exceededLimit = false;
    cpr::WriteCallback writer{[&result, &exceededLimit, limit = request.max_response_bytes](
                                  const std::string_view& data, intptr_t) {
        if (data.size() > limit - result.body.size()) {
            exceededLimit = true;
            return false;
        }
        result.body.append(data.data(), data.size());
        return true;
    }};
    session.SetWriteCallback(writer);

    const cpr::Response response = request.method == Method::Post ? session.Post() : session.Get();

    if (exceededLimit) {
        result.body.clear();
        result.error = "response exceeds configured size limit";
        return result;
    }
    if (response.error.code != cpr::ErrorCode::OK) {
        result.body.clear();
        result.error = "transport error";
        return result;
    }

    result.transport_ok = true;
    result.status_code = response.status_code;
    return result;
}

std::string DescribeTlsPolicy() {
    const TlsPolicy tls = GetTlsPolicy();
    std::ostringstream out;
    out << "tls_min=" << tls.min_version << '\n';
    out << "tls_groups=" << (tls.groups.empty() ? "<library default>" : tls.groups) << '\n';
    out << "hybrid_key_exchange=" << (tls.hybrid_key_exchange ? "true" : "false") << '\n';
    return out.str();
}

}  // namespace TransportSecurity
