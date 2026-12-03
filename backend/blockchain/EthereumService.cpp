#include "EthereumService.h"
#include "../core/include/Crypto.h"
#include "../utils/include/RLPEncoder.h"
#include <cpr/cpr.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string_view>

using json = nlohmann::json;

namespace EthereumService {
namespace {

constexpr size_t kMaxResponseBytes = 8 * 1024 * 1024;
constexpr size_t kMaxRawTransactionBytes = 1024 * 1024;
constexpr uint32_t kMaxHistoryLimit = 1000;
constexpr uint64_t kMaxGasLimit = 30000000ULL;
constexpr size_t kMaxTokenSymbolLength = 32;
constexpr size_t kMaxTokenNameLength = 128;
constexpr char kMaxUint256[] =
    "115792089237316195423570985008687907853269984665640564039457584007913129639935";

bool IsValidApiToken(const std::string& token) {
    if (token.size() > 128) {
        return false;
    }
    for (unsigned char c : token) {
        if (!std::isalnum(c) && c != '-' && c != '_') {
            return false;
        }
    }
    return true;
}

bool IsValidEndpoint(const std::string& endpoint) {
    if (endpoint.size() > 4096) {
        return false;
    }
    for (unsigned char c : endpoint) {
        if (std::iscntrl(c) || std::isspace(c)) {
            return false;
        }
    }
    return true;
}

bool IsValidEthereumAddress(const std::string& address) {
    return Crypto::IsValidAddressFormat(address, Crypto::ChainType::ETHEREUM);
}

bool IsZeroAddress(const std::string& address) {
    return address.size() == 42 && address.find_first_not_of('0', 2) == std::string::npos;
}

std::string Lowercase(std::string value) {
    for (char& c : value) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return value;
}

std::string StripHexPrefix(const std::string& value) {
    if (value.size() >= 2 && value[0] == '0' && (value[1] == 'x' || value[1] == 'X')) {
        return value.substr(2);
    }
    return value;
}

bool IsHexString(const std::string& value, size_t min_bytes, size_t max_bytes) {
    if (value.empty() || value.size() % 2 != 0 || value.size() < min_bytes * 2 ||
        value.size() > max_bytes * 2) {
        return false;
    }
    for (unsigned char c : value) {
        if (!std::isxdigit(c)) {
            return false;
        }
    }
    return true;
}

bool IsTransactionHash(const std::string& hash) {
    return hash.size() == 66 && hash[0] == '0' && hash[1] == 'x' &&
           IsHexString(hash.substr(2), 32, 32);
}

bool IsDecimalString(const std::string& value, bool allowFraction = false) {
    if (value.empty() || value.size() > 128) {
        return false;
    }
    bool seenDot = false;
    for (unsigned char c : value) {
        if (c == '.' && allowFraction && !seenDot) {
            seenDot = true;
            continue;
        }
        if (!std::isdigit(c)) {
            return false;
        }
    }
    return !value.empty() && value.back() != '.';
}

bool IsCanonicalUint256(const std::string& value) {
    if (!IsDecimalString(value) || value.size() > 78) {
        return false;
    }
    if (value.size() > 1 && value[0] == '0') {
        return false;
    }
    const size_t maxLength = sizeof(kMaxUint256) - 1;
    return value.size() < maxLength ||
           (value.size() == maxLength && value.compare(kMaxUint256) <= 0);
}

bool DecimalLessOrEqual(const std::string& lhs, const std::string& rhs) {
    if (lhs.size() != rhs.size()) {
        return lhs.size() < rhs.size();
    }
    return lhs <= rhs;
}

std::optional<std::string> ParseUint256Decimal(const std::string& value) {
    if (value.empty() || value.size() > 78 ||
        !std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return std::isdigit(c) != 0;
        })) {
        return std::nullopt;
    }

    const size_t first_nonzero = value.find_first_not_of('0');
    std::string normalized =
        first_nonzero == std::string::npos ? "0" : value.substr(first_nonzero);
    const size_t maxLength = sizeof(kMaxUint256) - 1;
    if (normalized.size() > maxLength ||
        (normalized.size() == maxLength && normalized.compare(kMaxUint256) > 0)) {
        return std::nullopt;
    }
    return normalized;
}

bool IsSafeTokenText(const std::string& value, size_t max_length, bool allow_empty) {
    if ((!allow_empty && value.empty()) || value.size() > max_length) {
        return false;
    }
    for (unsigned char c : value) {
        if (c < 0x20 || c == 0x7F || c == '<' || c == '>') {
            return false;
        }
    }
    return true;
}

std::optional<std::vector<uint8_t>> DecimalToBigEndian32(const std::string& decimal) {
    if (!IsCanonicalUint256(decimal)) {
        return std::nullopt;
    }

    std::vector<uint8_t> bytes(32, 0);
    for (char c : decimal) {
        uint32_t carry = static_cast<uint32_t>(c - '0');
        for (int i = 31; i >= 0; --i) {
            const uint32_t current = static_cast<uint32_t>(bytes[i]) * 10U + carry;
            bytes[i] = static_cast<uint8_t>(current & 0xFF);
            carry = current >> 8;
        }
        if (carry != 0) {
            return std::nullopt;
        }
    }
    return bytes;
}

std::optional<std::string> BuildERC20TransferData(const std::string& recipient_address,
                                                  const std::string& amount_raw) {
    if (!IsValidEthereumAddress(recipient_address) || IsZeroAddress(recipient_address) ||
        !IsCanonicalUint256(amount_raw) || amount_raw == "0") {
        return std::nullopt;
    }

    const auto amount = DecimalToBigEndian32(amount_raw);
    const auto address = RLP::Encoder::HexToBytes(recipient_address);
    if (!amount || address.size() != 20) {
        return std::nullopt;
    }

    std::vector<uint8_t> data;
    data.reserve(4 + 12 + 20 + 32);
    data.push_back(0xA9);
    data.push_back(0x05);
    data.push_back(0x9C);
    data.push_back(0xBB);
    data.insert(data.end(), 12, 0x00);
    data.insert(data.end(), address.begin(), address.end());
    data.insert(data.end(), amount->begin(), amount->end());
    return RLP::Encoder::BytesToHex(data);
}

bool IsValidPrivateKeyHex(const std::string& privateKey) {
    const std::string normalized = StripHexPrefix(privateKey);
    return IsHexString(normalized, 32, 32);
}

std::optional<std::vector<uint8_t>> DecodePrivateKey(const std::string& privateKey) {
    if (!IsValidPrivateKeyHex(privateKey)) {
        return std::nullopt;
    }
    return RLP::Encoder::HexToBytes(privateKey);
}

std::optional<uint64_t> ParseHexUint64(std::string value) {
    value = StripHexPrefix(value);
    if (value.empty() || value.size() > 16) {
        return std::nullopt;
    }
    uint64_t result = 0;
    for (unsigned char c : value) {
        if (!std::isxdigit(c)) {
            return std::nullopt;
        }
        const uint64_t digit = c <= '9' ? c - '0' : (std::tolower(c) - 'a' + 10);
        result = (result << 4) | digit;
    }
    return result;
}

class ScopedWipe {
  public:
    explicit ScopedWipe(std::vector<uint8_t>& buffer) : buffer_(buffer) {
    }
    ~ScopedWipe() {
        Crypto::SecureWipeVector(buffer_);
    }
    ScopedWipe(const ScopedWipe&) = delete;
    ScopedWipe& operator=(const ScopedWipe&) = delete;

  private:
    std::vector<uint8_t>& buffer_;
};

std::optional<std::string> DeriveAddress(const std::vector<uint8_t>& privateKey) {
    Crypto::BIP32ExtendedKey key{};
    key.key = privateKey;
    key.isPrivate = true;
    ScopedWipe wipe(key.key);

    std::string address;
    if (!Crypto::BIP32_GetEthereumAddress(key, address)) {
        return std::nullopt;
    }
    return address;
}

bool PrivateKeyMatchesAddress(const std::vector<uint8_t>& privateKey,
                              const std::string& expectedAddress) {
    auto derived = DeriveAddress(privateKey);
    return derived && Lowercase(*derived) == Lowercase(expectedAddress);
}

bool IsValidSigningRequest(const std::string& from, const std::string& recipient,
                           const std::string& value, const std::string& privateKey,
                           uint64_t gasLimit, uint64_t chainId) {
    return IsValidEthereumAddress(from) && !IsZeroAddress(from) &&
           IsValidEthereumAddress(recipient) && !IsZeroAddress(recipient) &&
           IsCanonicalUint256(value) && IsValidPrivateKeyHex(privateKey) && gasLimit > 0 &&
           gasLimit <= kMaxGasLimit && chainId > 0;
}

}  // namespace

// ===== EtherscanProvider Implementation =====

EtherscanProvider::EtherscanProvider(const std::string& network, const std::string& apiToken)
    : m_network(network), m_apiToken(apiToken) {
    if (!IsValidApiToken(m_apiToken)) {
        m_apiToken.clear();
    }
    updateBaseUrl();
}

EtherscanProvider::~EtherscanProvider() {
    Crypto::SecureClear(m_apiToken.data(), m_apiToken.size());
}

void EtherscanProvider::updateBaseUrl() {
    static const std::map<std::string, std::string> networkToUrl = {
        {"mainnet", "https://api.etherscan.io/api"},
        {"sepolia", "https://api-sepolia.etherscan.io/api"},
        {"goerli", "https://api-goerli.etherscan.io/api"}};

    const auto it = networkToUrl.find(m_network);
    // Never silently fall back to mainnet: a network typo must not change the
    // chain used for queries or transaction broadcasts.
    m_baseUrl = (it != networkToUrl.end()) ? it->second : "";
}

std::string EtherscanProvider::makeRequest(const std::string& endpoint,
                                           const std::string& postHex) {
    if (m_baseUrl.empty() || !IsValidEndpoint(endpoint) || !IsValidApiToken(m_apiToken)) {
        return "";
    }

    std::string url = m_baseUrl + endpoint;
    if (!m_apiToken.empty()) {
        url += "&apikey=" + m_apiToken;
    }

    cpr::Header headers{{"Accept", "application/json"},
                        {"User-Agent", "CriptoGualet/1.0"}};
    try {
        std::string response_body;
        cpr::WriteCallback writer{[&response_body](const std::string_view& data, intptr_t) {
            if (data.size() > kMaxResponseBytes - response_body.size()) {
                return false;
            }
            response_body.append(data.data(), data.size());
            return true;
        }};

        cpr::Response response;
        if (postHex.empty()) {
            response = cpr::Get(cpr::Url{url}, cpr::Timeout{10000}, cpr::ConnectTimeout{5000},
                                headers, writer, cpr::VerifySsl{true}, cpr::Redirect{false});
        } else {
            response = cpr::Post(cpr::Url{url}, cpr::Payload{{"hex", postHex}}, headers, writer,
                                 cpr::Timeout{15000}, cpr::ConnectTimeout{5000},
                                 cpr::VerifySsl{true}, cpr::Redirect{false});
        }

        if (response.error.code == cpr::ErrorCode::OK && response.status_code == 200) {
            return response_body;
        }
    } catch (const std::exception&) {
    }
    return "";
}

std::optional<AddressBalance> EtherscanProvider::GetAddressBalance(const std::string& address) {
    if (!IsValidEthereumAddress(address) || IsZeroAddress(address)) {
        return std::nullopt;
    }
    std::string endpoint = "?module=account&action=balance&address=" + address + "&tag=latest";
    std::string response = makeRequest(endpoint);
    if (response.empty())
        return std::nullopt;

    try {
        json data = json::parse(response);
        if (data.value("status", "") == "1" && data.contains("result") &&
            data["result"].is_string()) {
            const auto balanceWei = ParseUint256Decimal(data["result"].get<std::string>());
            if (!balanceWei) {
                return std::nullopt;
            }
            AddressBalance balance;
            balance.address = address;
            balance.balance_wei = *balanceWei;
            balance.balance_eth = EthereumClient::WeiToEth(*balanceWei);
            return balance;
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

std::optional<std::vector<Transaction>> EtherscanProvider::GetTransactionHistory(
    const std::string& address, uint32_t limit) {
    if (!IsValidEthereumAddress(address) || IsZeroAddress(address) || limit == 0 ||
        limit > kMaxHistoryLimit) {
        return std::nullopt;
    }
    std::string endpoint =
        "?module=account&action=txlist&address=" + address +
        "&startblock=0&endblock=99999999&page=1&offset=" + std::to_string(limit) + "&sort=desc";
    std::string response = makeRequest(endpoint);
    if (response.empty())
        return std::nullopt;

    try {
        json data = json::parse(response);
        if (data.value("status", "") == "1" && data.contains("result") &&
            data["result"].is_array()) {
            std::vector<Transaction> transactions;
            for (const auto& tx_json : data["result"]) {
                if (!tx_json.is_object()) {
                    continue;
                }
                Transaction tx{};
                tx.hash = tx_json.value("hash", "");
                tx.from = tx_json.value("from", "");
                tx.to = tx_json.value("to", "");
                const auto valueWei = ParseUint256Decimal(tx_json.value("value", "0"));
                const auto gasPriceWei = ParseUint256Decimal(tx_json.value("gasPrice", "0"));
                const auto gasUsed = ParseUint256Decimal(tx_json.value("gasUsed", "0"));
                tx.block_number = tx_json.value("blockNumber", "0");
                tx.timestamp = tx_json.value("timeStamp", "0");
                if (!IsTransactionHash(tx.hash) || !IsValidEthereumAddress(tx.from) ||
                    (!tx.to.empty() && !IsValidEthereumAddress(tx.to)) || !valueWei ||
                    !gasPriceWei || !gasUsed || !IsDecimalString(tx.block_number) ||
                    tx.block_number.size() > 20 || !IsDecimalString(tx.timestamp) ||
                    tx.timestamp.size() > 20) {
                    continue;
                }
                tx.value_wei = *valueWei;
                tx.gas_price_wei = *gasPriceWei;
                tx.gas_used = *gasUsed;
                tx.value_eth = EthereumClient::WeiToEth(tx.value_wei);
                tx.is_error = (tx_json.value("isError", "0") == "1");
                tx.status = tx_json.value("txreceipt_status", "1");
                transactions.push_back(std::move(tx));
                if (transactions.size() >= limit) {
                    break;
                }
            }
            return transactions;
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

std::optional<GasPrice> EtherscanProvider::GetGasPrice() {
    std::string endpoint = "?module=gastracker&action=gasoracle";
    std::string response = makeRequest(endpoint);
    if (response.empty())
        return std::nullopt;

    try {
        json data = json::parse(response);
        if (data.value("status", "") == "1" && data.contains("result") &&
            data["result"].is_object()) {
            GasPrice gasPrice;
            const auto& result = data["result"];
            gasPrice.safe_gas_price = result.value("SafeGasPrice", "0");
            gasPrice.propose_gas_price = result.value("ProposeGasPrice", "0");
            gasPrice.fast_gas_price = result.value("FastGasPrice", "0");
            if (!IsDecimalString(gasPrice.safe_gas_price, true) ||
                !IsDecimalString(gasPrice.propose_gas_price, true) ||
                !IsDecimalString(gasPrice.fast_gas_price, true) ||
                gasPrice.safe_gas_price.size() > 32 ||
                gasPrice.propose_gas_price.size() > 32 ||
                gasPrice.fast_gas_price.size() > 32) {
                return std::nullopt;
            }
            return gasPrice;
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

std::optional<uint64_t> EtherscanProvider::GetTransactionCount(const std::string& address) {
    if (!IsValidEthereumAddress(address) || IsZeroAddress(address)) {
        return std::nullopt;
    }
    std::string endpoint =
        "?module=proxy&action=eth_getTransactionCount&address=" + address + "&tag=latest";
    std::string response = makeRequest(endpoint);
    if (response.empty())
        return std::nullopt;

    try {
        json data = json::parse(response);
        if (data.contains("result") && data["result"].is_string()) {
            return ParseHexUint64(data["result"].get<std::string>());
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

std::optional<TokenInfo> EtherscanProvider::GetTokenInfo(const std::string& contractAddress) {
    if (!IsValidEthereumAddress(contractAddress) || IsZeroAddress(contractAddress)) {
        return std::nullopt;
    }
    std::string endpoint = "?module=token&action=tokeninfo&contractaddress=" + contractAddress;
    std::string response = makeRequest(endpoint);
    if (response.empty())
        return std::nullopt;

    try {
        json data = json::parse(response);
        if (data.value("status", "") == "1" && data.contains("result") &&
            data["result"].is_array() && !data["result"].empty() && data["result"][0].is_object()) {
            const auto& token_data = data["result"][0];
            TokenInfo info;
            info.contract_address = token_data.value("contractAddress", "");
            info.name = token_data.value("tokenName", "");
            info.symbol = token_data.value("symbol", "");
            const std::string decimals = token_data.value("divisor", "0");
            if (!IsValidEthereumAddress(info.contract_address) ||
                Lowercase(info.contract_address) != Lowercase(contractAddress) ||
                !IsSafeTokenText(info.symbol, kMaxTokenSymbolLength, false) ||
                !IsSafeTokenText(info.name, kMaxTokenNameLength, false) ||
                !IsDecimalString(decimals) || decimals.size() > 3) {
                return std::nullopt;
            }
            info.decimals = std::stoi(decimals);
            if (info.decimals < 0 || info.decimals > 255) {
                return std::nullopt;
            }
            return info;
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

std::optional<std::string> EtherscanProvider::GetTokenBalance(const std::string& contractAddress,
                                                              const std::string& userAddress) {
    if (!IsValidEthereumAddress(contractAddress) || IsZeroAddress(contractAddress) ||
        !IsValidEthereumAddress(userAddress) || IsZeroAddress(userAddress)) {
        return std::nullopt;
    }
    std::string endpoint =
        "?module=account&action=tokenbalance&contractaddress=" + contractAddress +
        "&address=" + userAddress + "&tag=latest";
    std::string response = makeRequest(endpoint);
    if (response.empty())
        return std::nullopt;

    try {
        json data = json::parse(response);
        if (data.value("status", "") == "1" && data.contains("result") &&
            data["result"].is_string()) {
            return ParseUint256Decimal(data["result"].get<std::string>());
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

std::optional<std::string> EtherscanProvider::BroadcastTransaction(
    const std::string& signed_tx_hex) {
    const std::string normalized = StripHexPrefix(signed_tx_hex);
    if (!IsHexString(normalized, 1, kMaxRawTransactionBytes)) {
        return std::nullopt;
    }

    // Signed transactions belong in the POST body, not in URLs that may be
    // retained by proxies, browser tooling, or HTTP logs.
    std::string endpoint = "?module=proxy&action=eth_sendRawTransaction";
    std::string response = makeRequest(endpoint, "0x" + normalized);
    if (response.empty())
        return std::nullopt;

    try {
        json data = json::parse(response);
        if (data.contains("result") && data["result"].is_string()) {
            const std::string hash = data["result"].get<std::string>();
            if (IsTransactionHash(hash)) {
                return hash;
            }
        }
    } catch (const std::exception&) {
    }
    return std::nullopt;
}

std::pair<bool, std::string> EtherscanProvider::TestConnection() {
    auto gp = GetGasPrice();
    if (gp)
        return {true, "Successfully connected to Etherscan"};
    return {false, "Failed to connect to Etherscan"};
}

// ===== EthereumClient Implementation =====

EthereumClient::EthereumClient(const std::string& network) : m_network(network) {
    m_providers.push_back(std::make_unique<EtherscanProvider>(network));
}

EthereumClient::~EthereumClient() {
    ClearProviders();
    Crypto::SecureClear(m_apiToken.data(), m_apiToken.size());
}

void EthereumClient::SetApiToken(const std::string& token) {
    Crypto::SecureClear(m_apiToken.data(), m_apiToken.size());
    m_apiToken = IsValidApiToken(token) ? token : "";
    SetNetwork(m_network);  // Re-initialize with new token
}

void EthereumClient::SetNetwork(const std::string& network) {
    m_network = network;
    ClearProviders();
    m_providers.push_back(std::make_unique<EtherscanProvider>(network, m_apiToken));
}

void EthereumClient::AddProvider(std::unique_ptr<IEthereumProvider> provider) {
    if (provider) {
        m_providers.insert(m_providers.begin(), std::move(provider));
    }
}

void EthereumClient::ClearProviders() {
    m_providers.clear();
}

std::optional<AddressBalance> EthereumClient::GetAddressBalance(const std::string& address) {
    if (!IsValidEthereumAddress(address) || IsZeroAddress(address)) {
        return std::nullopt;
    }
    for (auto& provider : m_providers) {
        auto result = provider->GetAddressBalance(address);
        if (result)
            return result;
    }
    return std::nullopt;
}

std::optional<std::vector<Transaction>> EthereumClient::GetTransactionHistory(
    const std::string& address, uint32_t limit) {
    if (!IsValidEthereumAddress(address) || IsZeroAddress(address) || limit == 0 ||
        limit > kMaxHistoryLimit) {
        return std::nullopt;
    }
    for (auto& provider : m_providers) {
        auto result = provider->GetTransactionHistory(address, limit);
        if (result)
            return result;
    }
    return std::nullopt;
}

std::optional<GasPrice> EthereumClient::GetGasPrice() {
    for (auto& provider : m_providers) {
        auto result = provider->GetGasPrice();
        if (result)
            return result;
    }
    return std::nullopt;
}

std::optional<uint64_t> EthereumClient::GetTransactionCount(const std::string& address) {
    if (!IsValidEthereumAddress(address) || IsZeroAddress(address)) {
        return std::nullopt;
    }
    for (auto& provider : m_providers) {
        auto result = provider->GetTransactionCount(address);
        if (result)
            return result;
    }
    return std::nullopt;
}

std::optional<TokenInfo> EthereumClient::GetTokenInfo(const std::string& contractAddress) {
    if (!IsValidEthereumAddress(contractAddress) || IsZeroAddress(contractAddress)) {
        return std::nullopt;
    }
    for (auto& provider : m_providers) {
        auto result = provider->GetTokenInfo(contractAddress);
        if (result)
            return result;
    }
    return std::nullopt;
}

std::optional<std::string> EthereumClient::GetTokenBalance(const std::string& contractAddress,
                                                           const std::string& userAddress) {
    if (!IsValidEthereumAddress(contractAddress) || IsZeroAddress(contractAddress) ||
        !IsValidEthereumAddress(userAddress) || IsZeroAddress(userAddress)) {
        return std::nullopt;
    }
    for (auto& provider : m_providers) {
        auto result = provider->GetTokenBalance(contractAddress, userAddress);
        if (result)
            return result;
    }
    return std::nullopt;
}

std::optional<std::string> EthereumClient::BroadcastTransaction(const std::string& signed_tx_hex) {
    if (!IsHexString(StripHexPrefix(signed_tx_hex), 1, kMaxRawTransactionBytes)) {
        return std::nullopt;
    }
    for (auto& provider : m_providers) {
        auto result = provider->BroadcastTransaction(signed_tx_hex);
        if (result)
            return result;
    }
    return std::nullopt;
}

std::optional<std::string> EthereumClient::CreateSignedTransaction(
    const std::string& from_address, const std::string& recipientAddress,
    const std::string& value_wei, const std::string& gas_price_wei, uint64_t gas_limit,
    const std::string& private_key_hex, uint64_t chain_id, const std::string& data_hex) {
    const std::string normalized_data = StripHexPrefix(data_hex);
    if (!IsValidSigningRequest(from_address, recipientAddress, value_wei, private_key_hex,
                               gas_limit, chain_id) ||
        !IsCanonicalUint256(gas_price_wei) ||
        chain_id > ((std::numeric_limits<uint64_t>::max)() - 36) / 2 ||
        (!normalized_data.empty() &&
         !IsHexString(normalized_data, 1, kMaxRawTransactionBytes))) {
        return std::nullopt;
    }

    // Verify the key belongs to the sender before making any network request.
    auto private_key_opt = DecodePrivateKey(private_key_hex);
    if (!private_key_opt) {
        return std::nullopt;
    }
    std::vector<uint8_t> private_key_bytes = std::move(*private_key_opt);
    ScopedWipe wipePrivateKey(private_key_bytes);
    if (!PrivateKeyMatchesAddress(private_key_bytes, from_address)) {
        return std::nullopt;
    }

    auto nonce_opt = GetTransactionCount(from_address);
    if (!nonce_opt) {
        return std::nullopt;
    }
    const uint64_t nonce = *nonce_opt;

    std::vector<std::vector<uint8_t>> tx_fields;
    tx_fields.push_back(RLP::Encoder::EncodeUInt(nonce));
    tx_fields.push_back(RLP::Encoder::EncodeDecimal(gas_price_wei));
    tx_fields.push_back(RLP::Encoder::EncodeUInt(gas_limit));
    tx_fields.push_back(RLP::Encoder::EncodeHex(recipientAddress));
    tx_fields.push_back(RLP::Encoder::EncodeDecimal(value_wei));
    tx_fields.push_back(RLP::Encoder::EncodeHex(normalized_data));
    tx_fields.push_back(RLP::Encoder::EncodeUInt(chain_id));
    tx_fields.push_back(RLP::Encoder::EncodeBytes({}));
    tx_fields.push_back(RLP::Encoder::EncodeBytes({}));

    std::vector<uint8_t> rlp_encoded = RLP::Encoder::EncodeList(tx_fields);
    std::array<uint8_t, 32> tx_hash;
    if (!Crypto::Keccak256(rlp_encoded.data(), rlp_encoded.size(), tx_hash)) {
        return std::nullopt;
    }

    Crypto::RecoverableSignature signature;
    if (!Crypto::SignHashRecoverable(private_key_bytes, tx_hash, signature) ||
        (signature.recovery_id < 0 || signature.recovery_id > 1)) {
        return std::nullopt;
    }

    const uint64_t v = chain_id * 2 + 35 + static_cast<uint64_t>(signature.recovery_id);
    std::vector<std::vector<uint8_t>> signed_fields;
    signed_fields.push_back(RLP::Encoder::EncodeUInt(nonce));
    signed_fields.push_back(RLP::Encoder::EncodeDecimal(gas_price_wei));
    signed_fields.push_back(RLP::Encoder::EncodeUInt(gas_limit));
    signed_fields.push_back(RLP::Encoder::EncodeHex(recipientAddress));
    signed_fields.push_back(RLP::Encoder::EncodeDecimal(value_wei));
    signed_fields.push_back(RLP::Encoder::EncodeHex(normalized_data));
    signed_fields.push_back(RLP::Encoder::EncodeUInt(v));
    signed_fields.push_back(RLP::Encoder::EncodeBytes(signature.r));
    signed_fields.push_back(RLP::Encoder::EncodeBytes(signature.s));

    std::vector<uint8_t> signed_rlp = RLP::Encoder::EncodeList(signed_fields);
    return RLP::Encoder::BytesToHex(signed_rlp);
}

std::optional<std::string> EthereumClient::CreateEIP1559Transaction(
    const std::string& from_address, const std::string& recipientAddress,
    const std::string& value_wei, const std::string& max_fee_per_gas_wei,
    const std::string& max_priority_fee_per_gas_wei, uint64_t gas_limit,
    const std::string& private_key_hex, uint64_t chain_id, const std::string& data_hex) {
    const std::string normalized_data = StripHexPrefix(data_hex);
    if (!IsValidSigningRequest(from_address, recipientAddress, value_wei, private_key_hex,
                               gas_limit, chain_id) ||
        !IsCanonicalUint256(max_fee_per_gas_wei) ||
        !IsCanonicalUint256(max_priority_fee_per_gas_wei) ||
        !DecimalLessOrEqual(max_priority_fee_per_gas_wei, max_fee_per_gas_wei) ||
        (!normalized_data.empty() &&
         !IsHexString(normalized_data, 1, kMaxRawTransactionBytes))) {
        return std::nullopt;
    }

    auto private_key_opt = DecodePrivateKey(private_key_hex);
    if (!private_key_opt) {
        return std::nullopt;
    }
    std::vector<uint8_t> private_key_bytes = std::move(*private_key_opt);
    ScopedWipe wipePrivateKey(private_key_bytes);
    if (!PrivateKeyMatchesAddress(private_key_bytes, from_address)) {
        return std::nullopt;
    }

    auto nonce_opt = GetTransactionCount(from_address);
    if (!nonce_opt) {
        return std::nullopt;
    }
    const uint64_t nonce = *nonce_opt;

    std::vector<std::vector<uint8_t>> tx_fields;
    tx_fields.push_back(RLP::Encoder::EncodeUInt(chain_id));
    tx_fields.push_back(RLP::Encoder::EncodeUInt(nonce));
    tx_fields.push_back(RLP::Encoder::EncodeDecimal(max_priority_fee_per_gas_wei));
    tx_fields.push_back(RLP::Encoder::EncodeDecimal(max_fee_per_gas_wei));
    tx_fields.push_back(RLP::Encoder::EncodeUInt(gas_limit));
    tx_fields.push_back(RLP::Encoder::EncodeHex(recipientAddress));
    tx_fields.push_back(RLP::Encoder::EncodeDecimal(value_wei));
    tx_fields.push_back(RLP::Encoder::EncodeHex(normalized_data));
    tx_fields.push_back(RLP::Encoder::EncodeList({}));

    std::vector<uint8_t> rlp_fields = RLP::Encoder::EncodeList(tx_fields);
    std::vector<uint8_t> hash_input;
    hash_input.push_back(0x02);
    hash_input.insert(hash_input.end(), rlp_fields.begin(), rlp_fields.end());

    std::array<uint8_t, 32> tx_hash;
    if (!Crypto::Keccak256(hash_input.data(), hash_input.size(), tx_hash)) {
        return std::nullopt;
    }

    Crypto::RecoverableSignature signature;
    if (!Crypto::SignHashRecoverable(private_key_bytes, tx_hash, signature) ||
        (signature.recovery_id < 0 || signature.recovery_id > 1)) {
        return std::nullopt;
    }

    std::vector<std::vector<uint8_t>> signed_fields = tx_fields;
    signed_fields.push_back(RLP::Encoder::EncodeUInt(static_cast<uint64_t>(signature.recovery_id)));
    signed_fields.push_back(RLP::Encoder::EncodeBytes(signature.r));
    signed_fields.push_back(RLP::Encoder::EncodeBytes(signature.s));

    std::vector<uint8_t> signed_rlp_fields = RLP::Encoder::EncodeList(signed_fields);
    std::vector<uint8_t> final_payload;
    final_payload.push_back(0x02);
    final_payload.insert(final_payload.end(), signed_rlp_fields.begin(), signed_rlp_fields.end());

    return RLP::Encoder::BytesToHex(final_payload);
}

std::optional<std::string> EthereumClient::EncodeERC20TransferData(
    const std::string& recipient_address, const std::string& amount_raw) {
    return BuildERC20TransferData(recipient_address, amount_raw);
}

std::optional<std::string> EthereumClient::CreateERC20TransferTransaction(
    const std::string& from_address, const std::string& contract_address,
    const std::string& recipient_address, const std::string& amount_raw,
    const std::string& gas_price_wei, uint64_t gas_limit,
    const std::string& private_key_hex, uint64_t chain_id) {
    if (!IsValidEthereumAddress(contract_address) || IsZeroAddress(contract_address) ||
        amount_raw == "0") {
        return std::nullopt;
    }

    const auto data = BuildERC20TransferData(recipient_address, amount_raw);
    if (!data) {
        return std::nullopt;
    }
    return CreateSignedTransaction(from_address, contract_address, "0", gas_price_wei, gas_limit,
                                   private_key_hex, chain_id, *data);
}

std::optional<std::string> EthereumClient::CreateEIP1559ERC20TransferTransaction(
    const std::string& from_address, const std::string& contract_address,
    const std::string& recipient_address, const std::string& amount_raw,
    const std::string& max_fee_per_gas_wei,
    const std::string& max_priority_fee_per_gas_wei, uint64_t gas_limit,
    const std::string& private_key_hex, uint64_t chain_id) {
    if (!IsValidEthereumAddress(contract_address) || IsZeroAddress(contract_address) ||
        amount_raw == "0") {
        return std::nullopt;
    }

    const auto data = BuildERC20TransferData(recipient_address, amount_raw);
    if (!data) {
        return std::nullopt;
    }
    return CreateEIP1559Transaction(from_address, contract_address, "0", max_fee_per_gas_wei,
                                    max_priority_fee_per_gas_wei, gas_limit, private_key_hex,
                                    chain_id, *data);
}

bool EthereumClient::IsValidAddress(const std::string& address) {
    return IsValidEthereumAddress(address) && !IsZeroAddress(address);
}

double EthereumClient::WeiToEth(const std::string& wei_str) {
    if (wei_str.empty() || wei_str == "0")
        return 0.0;
    if (!IsDecimalString(wei_str) || wei_str.size() > 78) {
        return 0.0;
    }
    try {
        if (wei_str.length() > 18) {
            std::string integer_part = wei_str.substr(0, wei_str.length() - 18);
            std::string decimal_part = wei_str.substr(wei_str.length() - 18);
            return std::stod(integer_part + "." + decimal_part);
        }
        std::string decimal_str = std::string(18 - wei_str.length(), '0') + wei_str;
        return std::stod("0." + decimal_str);
    } catch (const std::exception&) {
        return 0.0;
    }
}

std::string EthereumClient::EthToWei(double eth) {
    const long double wei = static_cast<long double>(eth) * 1e18L;
    if (!std::isfinite(eth) || eth <= 0.0 || !std::isfinite(wei) ||
        wei > 1.157920892373161954e77L) {
        return "0";
    }
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(18) << eth;
    std::string s = oss.str();
    size_t dot = s.find('.');
    std::string integer = (dot == std::string::npos) ? s : s.substr(0, dot);
    std::string decimal = (dot == std::string::npos) ? "" : s.substr(dot + 1);
    if (decimal.length() < 18)
        decimal += std::string(18 - decimal.length(), '0');
    else
        decimal = decimal.substr(0, 18);
    std::string res = integer + decimal;
    size_t first = res.find_first_not_of('0');
    return (first == std::string::npos) ? "0" : res.substr(first);
}

std::string EthereumClient::GweiToWei(double gwei) {
    const long double wei = static_cast<long double>(gwei) * 1e9L;
    if (!std::isfinite(gwei) || gwei <= 0.0 || !std::isfinite(wei) ||
        wei > 1.157920892373161954e77L) {
        return "0";
    }
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(0) << wei;
    return oss.str();
}

}  // namespace EthereumService
