#include "include/BitcoinProvider.h"
#include "../core/include/Crypto.h"
#include "include/BlockCypher.h"
#include <cpr/cpr.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <nlohmann/json.hpp>
#include <string_view>

using json = nlohmann::json;

namespace BitcoinProviders {
namespace {
constexpr uint64_t kSatoshisPerBtc = 100000000ULL;
constexpr size_t kMaxResponseBytes = 8 * 1024 * 1024;
constexpr uint32_t kMaxHistoryLimit = 1000;

bool IsValidLimit(uint32_t limit) {
    return limit > 0 && limit <= kMaxHistoryLimit;
}

bool IsSafeAddressInput(const std::string& address) {
    if (address.empty() || address.size() > 128) {
        return false;
    }
    for (unsigned char c : address) {
        if (std::iscntrl(c) || std::isspace(c)) {
            return false;
        }
    }
    return true;
}

bool IsValidRpcUrl(const std::string& url, bool allowInsecureHttp) {
    if (url.empty() || url.size() > 2048 || url.find('@') != std::string::npos ||
        url.find('#') != std::string::npos) {
        return false;
    }
    for (unsigned char c : url) {
        if (std::iscntrl(c) || std::isspace(c)) {
            return false;
        }
    }

    const bool isHttps = url.rfind("https://", 0) == 0;
    const bool isHttp = url.rfind("http://", 0) == 0;
    if (!isHttps && !(allowInsecureHttp && isHttp)) {
        return false;
    }

    const size_t schemeLength = isHttps ? 8 : 7;
    const std::string_view remainder(url.data() + schemeLength, url.size() - schemeLength);
    const size_t hostEnd = remainder.find_first_of("/?");
    const std::string_view host = remainder.substr(0, hostEnd);
    return !host.empty() && host != ":";
}

std::optional<uint64_t> ParseBtcString(const std::string& text) {
    if (text.empty()) {
        return std::nullopt;
    }

    const size_t dot = text.find('.');
    if (dot != std::string::npos && text.find('.', dot + 1) != std::string::npos) {
        return std::nullopt;
    }

    const std::string_view whole(text.data(), dot == std::string::npos ? text.size() : dot);
    const std::string_view fraction =
        dot == std::string::npos ? std::string_view{}
                                 : std::string_view(text.data() + dot + 1, text.size() - dot - 1);
    if (whole.empty() || (dot != std::string::npos && (fraction.empty() || fraction.size() > 8))) {
        return std::nullopt;
    }

    uint64_t whole_value = 0;
    for (char c : whole) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (whole_value > ((std::numeric_limits<uint64_t>::max)() - digit) / 10) {
            return std::nullopt;
        }
        whole_value = whole_value * 10 + digit;
    }

    uint64_t fraction_value = 0;
    for (char c : fraction) {
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        fraction_value = fraction_value * 10 + static_cast<uint64_t>(c - '0');
    }
    for (size_t i = fraction.size(); i < 8; ++i) {
        fraction_value *= 10;
    }

    if (whole_value > ((std::numeric_limits<uint64_t>::max)() - fraction_value) / kSatoshisPerBtc) {
        return std::nullopt;
    }
    return whole_value * kSatoshisPerBtc + fraction_value;
}

std::optional<uint64_t> BtcToSatoshis(const json& value) {
    if (value.is_number_unsigned()) {
        const uint64_t whole = value.get<uint64_t>();
        if (whole > (std::numeric_limits<uint64_t>::max)() / kSatoshisPerBtc) {
            return std::nullopt;
        }
        return whole * kSatoshisPerBtc;
    }
    if (value.is_number_integer()) {
        const int64_t whole = value.get<int64_t>();
        if (whole < 0 || static_cast<uint64_t>(whole) >
                             (std::numeric_limits<uint64_t>::max)() / kSatoshisPerBtc) {
            return std::nullopt;
        }
        return static_cast<uint64_t>(whole) * kSatoshisPerBtc;
    }
    if (value.is_number_float()) {
        const double btc = value.get<double>();
        if (!std::isfinite(btc) || btc < 0.0) {
            return std::nullopt;
        }
        const long double satoshis =
            std::round(static_cast<long double>(btc) * static_cast<long double>(kSatoshisPerBtc));
        if (satoshis < 0.0L || satoshis >= 18446744073709551616.0L) {
            return std::nullopt;
        }
        return static_cast<uint64_t>(satoshis);
    }
    if (value.is_string()) {
        return ParseBtcString(value.get<std::string>());
    }
    return std::nullopt;
}

class BlockCypherProvider : public BitcoinProvider {
  public:
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    BlockCypherProvider(const std::string& network, const std::string& apiToken)
        : m_client(std::make_unique<BlockCypher::BlockCypherClient>(network)) {
        if (!apiToken.empty()) {
            m_client->SetApiToken(apiToken);
        }
    }

    std::optional<AddressInfo> getAddressInfo(const std::string& address, uint32_t limit) override {
        if (!m_client || !IsValidLimit(limit)) {
            return std::nullopt;
        }

        AddressInfo info;
        info.address = address;

        auto balance = m_client->GetAddressBalance(address);
        if (balance) {
            info.confirmedBalance = balance->balance;
            info.unconfirmedBalance = balance->unconfirmed_balance;
            info.transactionCount = balance->n_tx;
        }

        auto txs = m_client->GetAddressTransactions(address, limit);
        if (txs) {
            info.recentTransactions = txs.value();
            if (info.transactionCount == 0) {
                info.transactionCount = static_cast<uint32_t>(info.recentTransactions.size());
            }
        }

        if (!balance && !txs) {
            return std::nullopt;
        }

        return info;
    }

    std::optional<uint64_t> getBalance(const std::string& address) override {
        if (!m_client) {
            return std::nullopt;
        }

        auto balance = m_client->GetAddressBalance(address);
        if (!balance) {
            return std::nullopt;
        }

        return balance->balance;
    }

    std::optional<uint64_t> estimateFeeRate() override {
        if (!m_client) {
            return std::nullopt;
        }

        return m_client->EstimateFees();
    }

    std::pair<bool, std::string> testConnection() override {
        if (!m_client) {
            return {false, "Client not initialized."};
        }
        auto fees = m_client->EstimateFees();
        if (fees) {
            return {true, "Successfully connected to BlockCypher."};
        }
        return {false, "Failed to connect to BlockCypher. Check internet connection."};
    }

    std::string name() const override {
        return "BlockCypher";
    }

  private:
    std::unique_ptr<BlockCypher::BlockCypherClient> m_client;
};

class BitcoinRpcProvider : public BitcoinProvider {
  public:
    explicit BitcoinRpcProvider(const ProviderConfig& config)
        : m_rpcUrl(config.rpcUrl),
          m_rpcUsername(config.rpcUsername),
          m_rpcPassword(config.rpcPassword),
          m_allowInsecureHttp(config.allowInsecureHttp) {
    }

    ~BitcoinRpcProvider() override {
        Crypto::SecureClear(m_rpcPassword.data(), m_rpcPassword.size());
        Crypto::SecureClear(m_rpcUsername.data(), m_rpcUsername.size());
    }

    std::optional<AddressInfo> getAddressInfo(const std::string& address, uint32_t limit) override {
        if (!IsSafeAddressInput(address) || !IsValidLimit(limit)) {
            return std::nullopt;
        }

        auto confirmedResult = call("getreceivedbyaddress", {address, 1});
        auto totalResult = call("getreceivedbyaddress", {address, 0});
        if (!confirmedResult && !totalResult) {
            return std::nullopt;
        }

        std::optional<uint64_t> confirmed;
        std::optional<uint64_t> total;
        if (confirmedResult) {
            confirmed = BtcToSatoshis(*confirmedResult);
            if (!confirmed) {
                return std::nullopt;
            }
        }
        if (totalResult) {
            total = BtcToSatoshis(*totalResult);
            if (!total) {
                return std::nullopt;
            }
        }
        if (confirmed && total && *total < *confirmed) {
            return std::nullopt;
        }

        AddressInfo info;
        info.address = address;
        info.confirmedBalance = confirmed.value_or(0);
        const uint64_t unconfirmed = total.value_or(info.confirmedBalance) - info.confirmedBalance;
        if (unconfirmed > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)())) {
            return std::nullopt;
        }
        info.unconfirmedBalance = static_cast<int64_t>(unconfirmed);

        auto txsResult = call("listtransactions", {"*", static_cast<int>(limit), 0, true});
        if (txsResult && txsResult->is_array()) {
            for (const auto& tx : *txsResult) {
                if (!tx.is_object()) {
                    continue;
                }
                if (tx.contains("address") && tx["address"].is_string() &&
                    tx["address"].get<std::string>() == address && tx.contains("txid") &&
                    tx["txid"].is_string()) {
                    const std::string txid = tx["txid"].get<std::string>();
                    if (txid.size() == 64 &&
                        std::all_of(txid.begin(), txid.end(), [](unsigned char c) {
                            return std::isxdigit(c) != 0;
                        })) {
                        info.recentTransactions.push_back(txid);
                    }
                }
            }
        }

        info.transactionCount = static_cast<uint32_t>(info.recentTransactions.size());
        return info;
    }

    std::optional<uint64_t> getBalance(const std::string& address) override {
        if (!IsSafeAddressInput(address)) {
            return std::nullopt;
        }
        auto confirmedResult = call("getreceivedbyaddress", {address, 1});
        if (!confirmedResult) {
            return std::nullopt;
        }
        return BtcToSatoshis(*confirmedResult);
    }

    std::optional<uint64_t> estimateFeeRate() override {
        auto result = call("estimatesmartfee", {6});
        if (!result || !result->is_object() || !result->contains("feerate")) {
            return std::nullopt;
        }

        auto feeRate = BtcToSatoshis((*result)["feerate"]);
        if (!feeRate || *feeRate == 0) {
            return std::nullopt;
        }
        return feeRate;
    }

    std::pair<bool, std::string> testConnection() override {
        auto result = call("getblockchaininfo", {});
        if (result) {
            return {true, "Successfully connected to Bitcoin RPC."};
        }
        return {false, "Failed to connect to Bitcoin RPC node. Check URL and credentials."};
    }

    std::string name() const override {
        return "Bitcoin RPC";
    }

  private:
    std::optional<json> call(const std::string& method, json params) {
        if (!IsValidRpcUrl(m_rpcUrl, m_allowInsecureHttp)) {
            return std::nullopt;
        }

        try {
            json payload = {
                {"jsonrpc", "1.0"}, {"id", "criptogualet"}, {"method", method}, {"params", params}};
            cpr::Header headers{{"Content-Type", "application/json"},
                                {"User-Agent", "CriptoGualet/1.0"}};

            std::string response_body;
            cpr::WriteCallback writer{[&response_body](const std::string_view& data, intptr_t) {
                if (data.size() > kMaxResponseBytes - response_body.size()) {
                    return false;
                }
                response_body.append(data.data(), data.size());
                return true;
            }};

            cpr::Response response;
            // NOLINTBEGIN(bugprone-branch-clone): Conditional auth parameter
            if (!m_rpcUsername.empty()) {
                response = cpr::Post(
                    cpr::Url{m_rpcUrl}, cpr::Body{payload.dump()}, headers,
                    cpr::Authentication{m_rpcUsername, m_rpcPassword, cpr::AuthMode::BASIC}, writer,
                    cpr::Timeout{10000}, cpr::ConnectTimeout{5000}, cpr::VerifySsl{true},
                    cpr::Redirect{false});
            } else {
                response = cpr::Post(cpr::Url{m_rpcUrl}, cpr::Body{payload.dump()}, headers, writer,
                                     cpr::Timeout{10000}, cpr::ConnectTimeout{5000},
                                     cpr::VerifySsl{true}, cpr::Redirect{false});
            }
            // NOLINTEND(bugprone-branch-clone)

            if (response.error.code != cpr::ErrorCode::OK || response.status_code < 200 ||
                response.status_code >= 300 || response_body.empty()) {
                return std::nullopt;
            }

            json parsed = json::parse(response_body);
            if (!parsed.is_object() || !parsed.contains("id") || parsed["id"] != "criptogualet" ||
                !parsed.contains("error") || !parsed["error"].is_null() ||
                !parsed.contains("result")) {
                return std::nullopt;
            }
            return parsed["result"];
        } catch (const std::exception&) {
            return std::nullopt;
        }
    }

    std::string m_rpcUrl;
    std::string m_rpcUsername;
    std::string m_rpcPassword;
    bool m_allowInsecureHttp;
};

}  // namespace

std::unique_ptr<BitcoinProvider> CreateProvider(const ProviderConfig& config) {
    switch (config.type) {
        case ProviderType::BitcoinRpc:
            if (!IsValidRpcUrl(config.rpcUrl, config.allowInsecureHttp)) {
                return nullptr;
            }
            return std::make_unique<BitcoinRpcProvider>(config);
        case ProviderType::BlockCypher:
        default:
            return std::make_unique<BlockCypherProvider>(config.network, config.apiToken);
    }
}

}  // namespace BitcoinProviders
