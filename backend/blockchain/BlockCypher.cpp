#include "BlockCypher.h"
#include "../core/include/Crypto.h"
#include <cpr/cpr.h>
#include <cctype>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>

#include "Repository/Logger.h"

using json = nlohmann::json;

namespace BlockCypher {
namespace {

constexpr size_t kMaxResponseBytes = 8 * 1024 * 1024;
constexpr size_t kMaxRawTransactionBytes = 4 * 1000 * 1000;
constexpr size_t kMaxInputsOrOutputs = 100;
constexpr size_t kMaxParsedInputsOrOutputs = 10000;
constexpr uint32_t kMaxHistoryLimit = 1000;
constexpr uint64_t kMaxBitcoinAmount = 21000000ULL * 100000000ULL;
constexpr uint64_t kMaxLitecoinAmount = 84000000ULL * 100000000ULL;

uint64_t MaxAmountForNetwork(const std::string& network) {
    return network == "ltc/main" ? kMaxLitecoinAmount : kMaxBitcoinAmount;
}

bool IsSupportedNetwork(const std::string& network) {
    return network == "btc/main" || network == "btc/test3" || network == "ltc/main";
}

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
    if (endpoint.size() > 2048) {
        return false;
    }
    for (unsigned char c : endpoint) {
        if (std::iscntrl(c) || std::isspace(c)) {
            return false;
        }
    }
    return true;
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
    return IsHexString(hash, 32, 32);
}

bool IsSignature(const std::string& signature) {
    return IsHexString(signature, 8, 72);
}

bool IsPublicKey(const std::string& pubkey) {
    return IsHexString(pubkey, 33, 33) || IsHexString(pubkey, 65, 65);
}

std::string Lowercase(std::string value) {
    for (char& c : value) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return value;
}

template <typename T>
T ReadUnsigned(const json& object, const char* key, T fallback) {
    if (!object.contains(key)) {
        return fallback;
    }

    const auto& value = object[key];
    uint64_t parsed = 0;
    if (value.is_number_unsigned()) {
        parsed = value.get<uint64_t>();
    } else if (value.is_number_integer()) {
        const int64_t signed_value = value.get<int64_t>();
        if (signed_value < 0) {
            throw std::invalid_argument("negative unsigned JSON value");
        }
        parsed = static_cast<uint64_t>(signed_value);
    } else {
        throw std::invalid_argument("non-numeric unsigned JSON value");
    }

    if (parsed > static_cast<uint64_t>((std::numeric_limits<T>::max)())) {
        throw std::out_of_range("unsigned JSON value is too large");
    }
    return static_cast<T>(parsed);
}

int64_t ReadInt64(const json& object, const char* key, int64_t fallback) {
    if (!object.contains(key)) {
        return fallback;
    }

    const auto& value = object[key];
    if (value.is_number_unsigned()) {
        const uint64_t parsed = value.get<uint64_t>();
        if (parsed > static_cast<uint64_t>((std::numeric_limits<int64_t>::max)())) {
            throw std::out_of_range("signed JSON value is too large");
        }
        return static_cast<int64_t>(parsed);
    }
    if (value.is_number_integer()) {
        return value.get<int64_t>();
    }
    throw std::invalid_argument("non-numeric signed JSON value");
}

}  // namespace

BlockCypherClient::BlockCypherClient(const std::string& networkIdentifier,
                                     const std::string& apiToken)
    : base_url("https://api.blockcypher.com/v1/"), api_token(apiToken), network(networkIdentifier) {
    if (!IsSupportedNetwork(network)) {
        network.clear();
    }
    if (!IsValidApiToken(api_token)) {
        api_token.clear();
    }
}

BlockCypherClient::~BlockCypherClient() {
    Crypto::SecureClear(api_token.data(), api_token.size());
}

std::string BlockCypherClient::BuildUrl(const std::string& endpoint) {
    if (!IsSupportedNetwork(network) || !IsValidEndpoint(endpoint) || !IsValidApiToken(api_token)) {
        return "";
    }

    std::string url = base_url + network;
    if (!endpoint.empty()) {
        url += "/" + endpoint;
    }
    if (!api_token.empty()) {
        const char separator = (endpoint.find('?') != std::string::npos) ? '&' : '?';
        url += separator;
        url += "token=";
        url += api_token;
    }
    return url;
}

std::string BlockCypherClient::MakeRequest(const std::string& endpointPath,
                                           const std::string& httpMethod,
                                           const std::string& requestPayload) {
    try {
        const bool isGetRequest = (httpMethod == "GET");
        const bool isPostRequest = (httpMethod == "POST");
        if (!isGetRequest && !isPostRequest) {
            return "";
        }

        const std::string url = BuildUrl(endpointPath);
        if (url.empty()) {
            return "";
        }

        std::string response_body;
        cpr::WriteCallback writer{[&response_body](const std::string_view& data, intptr_t) {
            if (data.size() > kMaxResponseBytes - response_body.size()) {
                return false;
            }
            response_body.append(data.data(), data.size());
            return true;
        }};

        cpr::Response response;
        if (isGetRequest) {
            response = cpr::Get(cpr::Url{url}, cpr::Header{{"User-Agent", "CriptoGualet/1.0"}},
                                writer, cpr::Timeout{15000}, cpr::ConnectTimeout{5000},
                                cpr::VerifySsl{true}, cpr::Redirect{false});
        } else {
            response = cpr::Post(cpr::Url{url}, cpr::Body{requestPayload},
                                 cpr::Header{{"Content-Type", "application/json"},
                                             {"User-Agent", "CriptoGualet/1.0"}},
                                 writer, cpr::Timeout{15000}, cpr::ConnectTimeout{5000},
                                 cpr::VerifySsl{true}, cpr::Redirect{false});
        }

        if (response.error.code != cpr::ErrorCode::OK) {
            REPO_LOG_ERROR("BlockCypher", "Request transport failed");
            return "";
        }
        if (response.status_code >= 200 && response.status_code < 300) {
            return response_body;
        }

        // Do not log the URL or response body: either may contain credentials or
        // attacker-controlled data.
        REPO_LOG_ERROR("BlockCypher", "HTTP error " + std::to_string(response.status_code));
        return "";
    } catch (const std::exception&) {
        REPO_LOG_ERROR("BlockCypher", "Request failed");
        return "";
    }
}

std::optional<AddressBalance> BlockCypherClient::GetAddressBalance(const std::string& address) {
    if (!IsValidAddress(address)) {
        return std::nullopt;
    }

    try {
        std::string response = MakeRequest("addrs/" + address + "/balance");
        if (response.empty()) {
            return std::nullopt;
        }

        json j = json::parse(response);

        AddressBalance balance{};
        balance.address = j.value("address", "");
        if (balance.address != address) {
            return std::nullopt;
        }
        balance.balance = ReadUnsigned<uint64_t>(j, "balance", 0);
        balance.unconfirmed_balance = ReadInt64(j, "unconfirmed_balance", 0);
        balance.n_tx = ReadUnsigned<uint32_t>(j, "n_tx", 0);
        const uint64_t final_balance = ReadUnsigned<uint64_t>(j, "final_balance", balance.balance);
        balance.final_balance_str = std::to_string(final_balance);
        balance.unconfirmed_balance_str = std::to_string(balance.unconfirmed_balance);

        return balance;
    } catch (const std::exception& e) {
        REPO_LOG_ERROR("BlockCypher", "Error parsing address balance: " + std::string(e.what()));
        return std::nullopt;
    }
}

std::optional<std::vector<std::string>> BlockCypherClient::GetAddressTransactions(
    const std::string& address, uint32_t limit) {
    if (!IsValidAddress(address) || limit == 0 || limit > kMaxHistoryLimit) {
        return std::nullopt;
    }

    try {
        std::string endpoint = "addrs/" + address + "?limit=" + std::to_string(limit);
        std::string response = MakeRequest(endpoint);
        if (response.empty()) {
            return std::nullopt;
        }

        json j = json::parse(response);
        std::vector<std::string> tx_hashes;

        if (j.contains("txrefs") && j["txrefs"].is_array()) {
            for (const auto& tx_ref : j["txrefs"]) {
                if (tx_ref.is_object() && tx_ref.contains("tx_hash") &&
                    tx_ref["tx_hash"].is_string()) {
                    const std::string hash = tx_ref["tx_hash"].get<std::string>();
                    if (IsTransactionHash(hash)) {
                        tx_hashes.push_back(hash);
                    }
                }
                if (tx_hashes.size() >= limit) {
                    break;
                }
            }
        }

        return tx_hashes;
    } catch (const std::exception& e) {
        REPO_LOG_ERROR("BlockCypher",
                       "Error parsing address transactions: " + std::string(e.what()));
        return std::nullopt;
    }
}

namespace {
Transaction ParseTransactionJson(const json& j) {
    Transaction tx{};
    tx.hash = j.value("hash", "");
    tx.total = ReadUnsigned<uint64_t>(j, "total", 0);
    tx.fees = ReadUnsigned<uint64_t>(j, "fees", 0);
    tx.size = ReadUnsigned<uint32_t>(j, "size", 0);
    tx.vsize = ReadUnsigned<uint32_t>(j, "vsize", 0);
    tx.preference = j.value("preference", "");
    tx.relayed_by = j.value("relayed_by", "");
    tx.received = j.value("received", "");
    tx.ver = ReadUnsigned<uint32_t>(j, "ver", 0);
    tx.lock_time = ReadUnsigned<uint32_t>(j, "lock_time", 0);
    tx.double_spend = j.value("double_spend", false);
    tx.vin_sz = ReadUnsigned<uint32_t>(j, "vin_sz", 0);
    tx.vout_sz = ReadUnsigned<uint32_t>(j, "vout_sz", 0);
    tx.confirmations = ReadUnsigned<uint32_t>(j, "confirmations", 0);

    if (j.contains("inputs") && j["inputs"].is_array()) {
        if (j["inputs"].size() > kMaxParsedInputsOrOutputs) {
            throw std::invalid_argument("too many transaction inputs");
        }
        for (const auto& input_json : j["inputs"]) {
            if (!input_json.is_object()) {
                throw std::invalid_argument("transaction input is not an object");
            }
            TransactionInput input{};
            input.prev_hash = input_json.value("prev_hash", "");
            input.output_index = ReadUnsigned<uint32_t>(input_json, "output_index", 0);
            input.script = input_json.value("script", "");
            input.output_value = ReadUnsigned<uint64_t>(input_json, "output_value", 0);
            input.sequence = ReadUnsigned<uint32_t>(input_json, "sequence", 0);
            input.script_type = input_json.value("script_type", "");
            input.age = ReadUnsigned<uint32_t>(input_json, "age", 0);

            if (input_json.contains("addresses") && input_json["addresses"].is_array()) {
                if (input_json["addresses"].size() > kMaxParsedInputsOrOutputs) {
                    throw std::invalid_argument("too many input addresses");
                }
                for (const auto& addr : input_json["addresses"]) {
                    input.addresses.push_back(addr.get<std::string>());
                }
            }
            tx.inputs.push_back(std::move(input));
        }
    }

    if (j.contains("outputs") && j["outputs"].is_array()) {
        if (j["outputs"].size() > kMaxParsedInputsOrOutputs) {
            throw std::invalid_argument("too many transaction outputs");
        }
        for (const auto& output_json : j["outputs"]) {
            if (!output_json.is_object()) {
                throw std::invalid_argument("transaction output is not an object");
            }
            TransactionOutput output{};
            output.value = ReadUnsigned<uint64_t>(output_json, "value", 0);
            output.script = output_json.value("script", "");
            output.script_type = output_json.value("script_type", "");
            output.spent_by_index = ReadUnsigned<uint32_t>(output_json, "spent_by_index", 0);

            if (output_json.contains("addresses") && output_json["addresses"].is_array()) {
                if (output_json["addresses"].size() > kMaxParsedInputsOrOutputs) {
                    throw std::invalid_argument("too many output addresses");
                }
                for (const auto& addr : output_json["addresses"]) {
                    output.addresses.push_back(addr.get<std::string>());
                }
            }
            tx.outputs.push_back(std::move(output));
        }
    }

    return tx;
}
}  // namespace

std::optional<Transaction> BlockCypherClient::GetTransaction(const std::string& tx_hash) {
    if (!IsTransactionHash(tx_hash)) {
        return std::nullopt;
    }

    try {
        std::string response = MakeRequest("txs/" + tx_hash);
        if (response.empty()) {
            return std::nullopt;
        }

        Transaction tx = ParseTransactionJson(json::parse(response));
        if (!IsTransactionHash(tx.hash) || Lowercase(tx.hash) != Lowercase(tx_hash)) {
            return std::nullopt;
        }
        return tx;
    } catch (const std::exception& e) {
        REPO_LOG_ERROR("BlockCypher", "Error parsing transaction: " + std::string(e.what()));
        return std::nullopt;
    }
}

std::optional<CreateTransactionResponse> BlockCypherClient::CreateTransaction(
    const CreateTransactionRequest& request) {
    const uint64_t max_amount = MaxAmountForNetwork(network);
    if (request.input_addresses.empty() || request.input_addresses.size() > kMaxInputsOrOutputs ||
        request.outputs.empty() || request.outputs.size() > kMaxInputsOrOutputs ||
        request.fees > max_amount) {
        return std::nullopt;
    }

    uint64_t total_output = 0;
    for (const auto& address : request.input_addresses) {
        if (!IsValidAddress(address)) {
            return std::nullopt;
        }
    }
    for (const auto& output : request.outputs) {
        if (!IsValidAddress(output.first) || output.second == 0 || output.second > max_amount ||
            total_output > max_amount - output.second) {
            return std::nullopt;
        }
        total_output += output.second;
    }
    if (total_output > max_amount - request.fees) {
        return std::nullopt;
    }

    try {
        json payload;
        payload["inputs"] = json::array();
        for (const auto& addr : request.input_addresses) {
            payload["inputs"].push_back({{"addresses", {addr}}});
            if (request.enable_rbf) {
                // This must be set before BlockCypher derives the signing hashes.
                payload["inputs"].back()["sequence"] =
                    Crypto::TransactionInput::SEQUENCE_RBF_ENABLED;
            }
        }

        payload["outputs"] = json::array();
        for (const auto& output : request.outputs) {
            payload["outputs"].push_back({{"addresses", {output.first}}, {"value", output.second}});
        }
        if (request.fees > 0) {
            payload["fees"] = request.fees;
        }

        // Ask BlockCypher for the serialized transactions corresponding to
        // each signing hash so the wallet can verify them locally instead of
        // trusting the provider's opaque hashes.
        std::string response =
            MakeRequest("txs/new?includeToSignTx=true", "POST", payload.dump());
        if (response.empty()) {
            return std::nullopt;
        }

        json j = json::parse(response);
        CreateTransactionResponse create_response{};

        if (j.contains("errors") && j["errors"].is_array() && !j["errors"].empty()) {
            create_response.errors = j["errors"][0].value("error", "Unknown error");
            return create_response;
        }

        if (!j.contains("tx") || !j["tx"].is_object() || !j.contains("tosign") ||
            !j["tosign"].is_array() || j["tosign"].empty()) {
            return std::nullopt;
        }

        // Preserve the exact unsigned transaction envelope required by txs/send.
        // Do not fetch it again or reconstruct it from display fields.
        create_response.raw_tx_json = j["tx"].dump();
        create_response.tx = ParseTransactionJson(j["tx"]);

        for (const auto& item : j["tosign"]) {
            if (!item.is_string() || !IsTransactionHash(item.get<std::string>())) {
                return std::nullopt;
            }
            create_response.tosign.push_back(item.get<std::string>());
        }

        if (j.contains("tosign_tx")) {
            if (!j["tosign_tx"].is_array()) {
                return std::nullopt;
            }
            for (const auto& item : j["tosign_tx"]) {
                if (!item.is_string() ||
                    !IsHexString(item.get<std::string>(), 1, kMaxRawTransactionBytes)) {
                    return std::nullopt;
                }
                create_response.tosign_tx.push_back(item.get<std::string>());
            }
        }

        // Every input must have exactly one signing hash. Reject malformed
        // templates before the wallet starts signing them.
        if (create_response.tosign.size() != create_response.tx.inputs.size() ||
            create_response.tx.inputs.empty() || create_response.tx.outputs.empty() ||
            create_response.tx.inputs.size() > kMaxInputsOrOutputs ||
            create_response.tx.outputs.size() > kMaxInputsOrOutputs ||
            (!create_response.tosign_tx.empty() &&
             create_response.tosign_tx.size() != create_response.tosign.size())) {
            return std::nullopt;
        }

        if (j.contains("signatures") && j["signatures"].is_array()) {
            for (const auto& item : j["signatures"]) {
                if (!item.is_string() || !IsSignature(item.get<std::string>())) {
                    return std::nullopt;
                }
                create_response.signatures.push_back(item.get<std::string>());
            }
        }

        if (j.contains("pubkeys") && j["pubkeys"].is_array()) {
            for (const auto& item : j["pubkeys"]) {
                if (!item.is_string() || !IsPublicKey(item.get<std::string>())) {
                    return std::nullopt;
                }
                create_response.pubkeys.push_back(item.get<std::string>());
            }
        }

        return create_response;
    } catch (const std::exception& e) {
        REPO_LOG_ERROR("BlockCypher", "Error creating transaction: " + std::string(e.what()));
        return std::nullopt;
    }
}

std::optional<std::string> BlockCypherClient::SendSignedTransaction(
    const CreateTransactionResponse& signed_tx) {
    if (!signed_tx.errors.empty() || signed_tx.raw_tx_json.empty() ||
        signed_tx.raw_tx_json.size() > kMaxResponseBytes || signed_tx.tosign.empty() ||
        signed_tx.signatures.empty() ||
        signed_tx.tosign.size() != signed_tx.signatures.size() ||
        signed_tx.signatures.size() != signed_tx.pubkeys.size()) {
        return std::nullopt;
    }
    for (const auto& hash : signed_tx.tosign) {
        if (!IsTransactionHash(hash)) {
            return std::nullopt;
        }
    }
    for (const auto& signature : signed_tx.signatures) {
        if (!IsSignature(signature)) {
            return std::nullopt;
        }
    }
    for (const auto& pubkey : signed_tx.pubkeys) {
        if (!IsPublicKey(pubkey)) {
            return std::nullopt;
        }
    }

    try {
        json payload;
        payload["tx"] = json::parse(signed_tx.raw_tx_json);
        if (!payload["tx"].is_object()) {
            return std::nullopt;
        }
        payload["tosign"] = signed_tx.tosign;
        payload["signatures"] = signed_tx.signatures;
        payload["pubkeys"] = signed_tx.pubkeys;

        std::string response = MakeRequest("txs/send", "POST", payload.dump());
        if (response.empty()) {
            return std::nullopt;
        }

        json j = json::parse(response);
        if (j.contains("errors") && j["errors"].is_array() && !j["errors"].empty()) {
            REPO_LOG_ERROR("BlockCypher", "Signed transaction rejected");
            return std::nullopt;
        }

        if (j.contains("tx") && j["tx"].is_object() && j["tx"].contains("hash") &&
            j["tx"]["hash"].is_string()) {
            const std::string hash = j["tx"]["hash"].get<std::string>();
            if (IsTransactionHash(hash)) {
                return hash;
            }
        }
        return std::nullopt;
    } catch (const std::exception& e) {
        REPO_LOG_ERROR("BlockCypher", "Error sending signed transaction: " + std::string(e.what()));
        return std::nullopt;
    }
}

std::optional<std::string> BlockCypherClient::SendRawTransaction(const std::string& hex) {
    std::string normalized = hex;
    if (normalized.size() >= 2 && normalized[0] == '0' &&
        (normalized[1] == 'x' || normalized[1] == 'X')) {
        normalized.erase(0, 2);
    }
    if (!IsHexString(normalized, 1, kMaxRawTransactionBytes)) {
        return std::nullopt;
    }

    try {
        json payload = {{"tx", normalized}};
        std::string response = MakeRequest("txs/push", "POST", payload.dump());
        if (response.empty()) {
            return std::nullopt;
        }

        json j = json::parse(response);
        if (j.contains("tx") && j["tx"].is_object() && j["tx"].contains("hash") &&
            j["tx"]["hash"].is_string()) {
            const std::string hash = j["tx"]["hash"].get<std::string>();
            if (IsTransactionHash(hash)) {
                return hash;
            }
        }
        return std::nullopt;
    } catch (const std::exception& e) {
        REPO_LOG_ERROR("BlockCypher", "Error sending raw transaction: " + std::string(e.what()));
        return std::nullopt;
    }
}

bool BlockCypherClient::IsValidAddress(const std::string& address) {
    if (network == "btc/main") {
        return Crypto::IsValidAddressFormat(address, Crypto::ChainType::BITCOIN);
    }
    if (network == "btc/test3") {
        return Crypto::IsValidAddressFormat(address, Crypto::ChainType::BITCOIN_TESTNET);
    }
    if (network == "ltc/main") {
        return Crypto::IsValidAddressFormat(address, Crypto::ChainType::LITECOIN);
    }
    return false;
}

std::optional<uint64_t> BlockCypherClient::EstimateFees() {
    try {
        std::string response = MakeRequest("");
        if (response.empty()) {
            return std::nullopt;
        }

        json j = json::parse(response);
        const uint64_t fee = ReadUnsigned<uint64_t>(j, "medium_fee_per_kb", 0);
        if (fee == 0 || fee > MaxAmountForNetwork(network)) {
            return std::nullopt;
        }
        return fee;
    } catch (const std::exception& e) {
        REPO_LOG_ERROR("BlockCypher", "Error estimating fees: " + std::string(e.what()));
        return std::nullopt;
    }
}

void BlockCypherClient::SetApiToken(const std::string& token) {
    Crypto::SecureClear(api_token.data(), api_token.size());
    api_token = IsValidApiToken(token) ? token : "";
}

void BlockCypherClient::SetNetwork(const std::string& networkIdentifier) {
    network = IsSupportedNetwork(networkIdentifier) ? networkIdentifier : "";
}

}  // namespace BlockCypher
