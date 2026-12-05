#include "WalletAPI.h"
#include "Crypto.h"
#include "Signer.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <set>
#include <sstream>

namespace WalletAPI {
namespace {

constexpr uint64_t kSatoshisPerBtc = 100000000ULL;
constexpr uint64_t kMaxBitcoinSatoshis = 21000000ULL * kSatoshisPerBtc;
constexpr uint64_t kMaxLitecoinSatoshis = 84000000ULL * kSatoshisPerBtc;
constexpr uint64_t kMaxFeeSatoshis = 10000000ULL;  // 0.1 BTC/LTC hard ceiling.
constexpr uint64_t kMaxFeeRateSatoshisPerByte = 1000000ULL;
constexpr size_t kMaxTransactionInputs = 100;
constexpr size_t kMaxTransactionOutputs = 100;
constexpr uint64_t kMaxEthereumGasLimit = 30000000ULL;
constexpr char kMaxUint256Decimal[] =
    "115792089237316195423570985008687907853269984665640564039457584007913129639935";

uint64_t MaxAmountForNetwork(const std::string& network) {
    return network.rfind("ltc/", 0) == 0 ? kMaxLitecoinSatoshis : kMaxBitcoinSatoshis;
}

std::optional<uint64_t> ChainIdForNetwork(const std::string& network) {
    if (network == "mainnet") {
        return 1;
    }
    if (network == "sepolia") {
        return 11155111;
    }
    if (network == "goerli") {
        return 5;
    }
    return std::nullopt;
}

std::optional<std::string> NormalizeUint256Decimal(const std::string& value) {
    if (value.empty() || value.size() > 78 ||
        !std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return std::isdigit(c) != 0;
        })) {
        return std::nullopt;
    }

    const size_t first_nonzero = value.find_first_not_of('0');
    std::string normalized =
        first_nonzero == std::string::npos ? "0" : value.substr(first_nonzero);
    constexpr size_t kMaxLength = sizeof(kMaxUint256Decimal) - 1;
    if (normalized.size() > kMaxLength ||
        (normalized.size() == kMaxLength && normalized.compare(kMaxUint256Decimal) > 0)) {
        return std::nullopt;
    }
    return normalized;
}

int CompareUint256Decimal(const std::string& left, const std::string& right) {
    if (left.size() != right.size()) {
        return left.size() < right.size() ? -1 : 1;
    }
    if (left == right) {
        return 0;
    }
    return left < right ? -1 : 1;
}

std::vector<uint32_t> DecimalToLimbs(const std::string& value) {
    std::vector<uint32_t> limbs;
    size_t end = value.size();
    while (end > 0) {
        const size_t start = end >= 9 ? end - 9 : 0;
        uint32_t limb = 0;
        for (size_t i = start; i < end; ++i) {
            limb = limb * 10 + static_cast<uint32_t>(value[i] - '0');
        }
        limbs.push_back(limb);
        end = start;
    }
    return limbs;
}

std::string LimbsToDecimal(std::vector<uint32_t> limbs) {
    constexpr uint32_t kBase = 1000000000U;
    while (!limbs.empty() && limbs.back() == 0) {
        limbs.pop_back();
    }
    if (limbs.empty()) {
        return "0";
    }

    std::ostringstream output;
    output << limbs.back();
    for (size_t i = limbs.size() - 1; i-- > 0;) {
        output << std::setw(9) << std::setfill('0') << limbs[i];
    }
    return output.str();
}

std::optional<std::string> AddUint256Decimal(const std::string& left, const std::string& right) {
    constexpr uint32_t kBase = 1000000000U;
    const auto lhs = DecimalToLimbs(left);
    const auto rhs = DecimalToLimbs(right);
    std::vector<uint32_t> result;
    result.reserve(std::max(lhs.size(), rhs.size()) + 1);
    uint64_t carry = 0;
    for (size_t i = 0; i < std::max(lhs.size(), rhs.size()) || carry != 0; ++i) {
        const uint64_t a = i < lhs.size() ? lhs[i] : 0;
        const uint64_t b = i < rhs.size() ? rhs[i] : 0;
        const uint64_t sum = a + b + carry;
        result.push_back(static_cast<uint32_t>(sum % kBase));
        carry = sum / kBase;
    }

    const std::string value = LimbsToDecimal(std::move(result));
    return NormalizeUint256Decimal(value);
}

std::optional<std::string> MultiplyUint256ByUint64(const std::string& value,
                                                   uint64_t multiplier) {
    constexpr uint32_t kBase = 1000000000U;
    if (value == "0" || multiplier == 0) {
        return std::string("0");
    }

    const auto lhs = DecimalToLimbs(value);
    std::vector<uint64_t> rhs;
    uint64_t remaining = multiplier;
    while (remaining > 0) {
        rhs.push_back(remaining % kBase);
        remaining /= kBase;
    }

    std::vector<uint32_t> result(lhs.size() + rhs.size(), 0);
    for (size_t i = 0; i < lhs.size(); ++i) {
        uint64_t carry = 0;
        for (size_t j = 0; j < rhs.size(); ++j) {
            const uint64_t product = static_cast<uint64_t>(lhs[i]) * rhs[j] + result[i + j] + carry;
            result[i + j] = static_cast<uint32_t>(product % kBase);
            carry = product / kBase;
        }
        size_t index = i + rhs.size();
        while (carry != 0) {
            if (index >= result.size()) {
                result.push_back(0);
            }
            const uint64_t sum = result[index] + carry;
            result[index] = static_cast<uint32_t>(sum % kBase);
            carry = sum / kBase;
            ++index;
        }
    }

    const std::string product = LimbsToDecimal(std::move(result));
    return NormalizeUint256Decimal(product);
}

std::optional<std::string> DecimalScaledToUint256(const std::string& value, size_t scale) {
    if (value.empty() || value.size() > 160 || scale == 0 || scale > 78) {
        return std::nullopt;
    }

    const size_t dot = value.find('.');
    if (dot != std::string::npos && value.find('.', dot + 1) != std::string::npos) {
        return std::nullopt;
    }

    const std::string whole = dot == std::string::npos ? value : value.substr(0, dot);
    std::string fraction = dot == std::string::npos ? "" : value.substr(dot + 1);
    if (whole.empty() || (!fraction.empty() && fraction.size() > scale)) {
        if (fraction.size() > scale) {
            for (size_t i = scale; i < fraction.size(); ++i) {
                if (fraction[i] != '0') {
                    return std::nullopt;
                }
            }
            fraction.resize(scale);
        } else {
            return std::nullopt;
        }
    }
    if (fraction.empty() && dot != std::string::npos) {
        return std::nullopt;
    }

    for (unsigned char c : whole) {
        if (!std::isdigit(c)) {
            return std::nullopt;
        }
    }
    for (unsigned char c : fraction) {
        if (!std::isdigit(c)) {
            return std::nullopt;
        }
    }

    fraction.append(scale - fraction.size(), '0');
    return NormalizeUint256Decimal(whole + fraction);
}

void SecureClearProviderConfig(BitcoinProviders::ProviderConfig& config) {
    Crypto::SecureClear(config.apiToken.data(), config.apiToken.size());
    Crypto::SecureClear(config.rpcUsername.data(), config.rpcUsername.size());
    Crypto::SecureClear(config.rpcPassword.data(), config.rpcPassword.size());
}

bool CheckedAdd(uint64_t left, uint64_t right, uint64_t& result) {
    if (left > (std::numeric_limits<uint64_t>::max)() - right) {
        return false;
    }
    result = left + right;
    return true;
}

bool CheckedMulDiv(uint64_t value, uint64_t multiplier, uint64_t divisor, uint64_t& result) {
    if (divisor == 0 ||
        (multiplier != 0 && value > (std::numeric_limits<uint64_t>::max)() / multiplier)) {
        return false;
    }
    result = (value * multiplier) / divisor;
    return true;
}

bool IsHexString(const std::string& value, size_t expected_bytes) {
    if (value.size() != expected_bytes * 2) {
        return false;
    }
    return std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return std::isxdigit(c) != 0;
    });
}

bool ParseHash32(const std::string& hex, std::array<uint8_t, 32>& out) {
    if (!IsHexString(hex, out.size())) {
        return false;
    }
    auto hexValue = [](unsigned char c) -> uint8_t {
        if (c >= '0' && c <= '9') {
            return static_cast<uint8_t>(c - '0');
        }
        c = static_cast<unsigned char>(std::tolower(c));
        return static_cast<uint8_t>(c - 'a' + 10);
    };

    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<uint8_t>((hexValue(static_cast<unsigned char>(hex[i * 2])) << 4) |
                                      hexValue(static_cast<unsigned char>(hex[i * 2 + 1])));
    }
    return true;
}

bool IsValidSendAmount(uint64_t amount, uint64_t max_amount) {
    return amount > 0 && amount <= max_amount;
}

bool HexToBytes(const std::string& hex, std::vector<uint8_t>& out) {
    if (hex.empty() || hex.size() % 2 != 0) {
        return false;
    }
    out.clear();
    out.reserve(hex.size() / 2);
    auto hexValue = [](unsigned char c) -> int {
        if (c >= '0' && c <= '9') {
            return c - '0';
        }
        c = static_cast<unsigned char>(std::tolower(c));
        if (c >= 'a' && c <= 'f') {
            return c - 'a' + 10;
        }
        return -1;
    };

    for (size_t i = 0; i < hex.size(); i += 2) {
        const int high = hexValue(static_cast<unsigned char>(hex[i]));
        const int low = hexValue(static_cast<unsigned char>(hex[i + 1]));
        if (high < 0 || low < 0) {
            return false;
        }
        out.push_back(static_cast<uint8_t>((high << 4) | low));
    }
    return true;
}

std::string BytesToHex(const std::vector<uint8_t>& data) {
    static constexpr char kHexDigits[] = "0123456789abcdef";
    std::string hex;
    hex.reserve(data.size() * 2);
    for (uint8_t byte : data) {
        hex.push_back(kHexDigits[byte >> 4]);
        hex.push_back(kHexDigits[byte & 0x0F]);
    }
    return hex;
}

std::string LowercaseAscii(std::string value) {
    for (char& c : value) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return value;
}

bool IsP2pkhScript(const std::vector<uint8_t>& script) {
    return script.size() == 25 && script[0] == 0x76 && script[1] == 0xa9 && script[2] == 0x14 &&
           script[23] == 0x88 && script[24] == 0xac;
}

bool IsP2wpkhScript(const std::vector<uint8_t>& script) {
    return script.size() == 22 && script[0] == 0x00 && script[1] == 0x14;
}

bool IsP2shScript(const std::vector<uint8_t>& script) {
    return script.size() == 23 && script[0] == 0xa9 && script[1] == 0x14 && script[22] == 0x87;
}

bool IsP2pkScript(const std::vector<uint8_t>& script) {
    return (script.size() == 35 && script[0] == 33 && script[34] == 0xac) ||
           (script.size() == 67 && script[0] == 65 && script[66] == 0xac);
}

bool BuildOutputScript(const std::string& address, std::vector<uint8_t>& script) {
    script.clear();

    std::vector<uint8_t> payload;
    if (Crypto::DecodeBase58Check(address, payload) && payload.size() == 21) {
        const uint8_t version = payload.front();
        const bool p2pkh = version == 0x00 || version == 0x6F || version == 0x30;
        const bool p2sh = version == 0x05 || version == 0xC4 || version == 0x32 || version == 0x3A;
        if (p2pkh) {
            script.push_back(0x76);
            script.push_back(0xa9);
            script.push_back(0x14);
            script.insert(script.end(), payload.begin() + 1, payload.end());
            script.push_back(0x88);
            script.push_back(0xac);
            return true;
        }
        if (p2sh) {
            script.push_back(0xa9);
            script.push_back(0x14);
            script.insert(script.end(), payload.begin() + 1, payload.end());
            script.push_back(0x87);
            return true;
        }
    }

    std::string hrp;
    int witness_version = -1;
    std::vector<uint8_t> witness_program;
    if (Crypto::Bech32_Decode(address, hrp, witness_version, witness_program) &&
        witness_version >= 0 && witness_version <= 16 && witness_program.size() >= 2 &&
        witness_program.size() <= 40) {
        script.push_back(witness_version == 0 ? 0x00
                                              : static_cast<uint8_t>(0x50 + witness_version));
        script.push_back(static_cast<uint8_t>(witness_program.size()));
        script.insert(script.end(), witness_program.begin(), witness_program.end());
        return true;
    }

    return false;
}

struct ParsedRawInput {
    std::string prev_hash;
    uint32_t output_index = 0;
    uint32_t sequence = 0;
};

struct ParsedRawOutput {
    uint64_t value = 0;
    std::string script;
};

struct ParsedRawTransaction {
    uint32_t version = 0;
    uint32_t lock_time = 0;
    std::vector<ParsedRawInput> inputs;
    std::vector<ParsedRawOutput> outputs;
};

bool ReadUInt32LE(const std::vector<uint8_t>& data, size_t& offset, uint32_t& value) {
    if (offset > data.size() || data.size() - offset < 4) {
        return false;
    }
    value = static_cast<uint32_t>(data[offset]) |
            (static_cast<uint32_t>(data[offset + 1]) << 8) |
            (static_cast<uint32_t>(data[offset + 2]) << 16) |
            (static_cast<uint32_t>(data[offset + 3]) << 24);
    offset += 4;
    return true;
}

bool ReadUInt64LE(const std::vector<uint8_t>& data, size_t& offset, uint64_t& value) {
    if (offset > data.size() || data.size() - offset < 8) {
        return false;
    }
    value = 0;
    for (size_t i = 0; i < 8; ++i) {
        value |= static_cast<uint64_t>(data[offset + i]) << (8 * i);
    }
    offset += 8;
    return true;
}

bool ReadVarInt(const std::vector<uint8_t>& data, size_t& offset, uint64_t& value) {
    if (offset >= data.size()) {
        return false;
    }
    const uint8_t first = data[offset++];
    if (first < 0xfd) {
        value = first;
        return true;
    }

    const size_t byte_count = first == 0xfd ? 2 : (first == 0xfe ? 4 : 8);
    if (offset > data.size() || data.size() - offset < byte_count) {
        return false;
    }
    value = 0;
    for (size_t i = 0; i < byte_count; ++i) {
        value |= static_cast<uint64_t>(data[offset + i]) << (8 * i);
    }
    offset += byte_count;
    return true;
}

bool DoubleSHA256(const std::vector<uint8_t>& data, std::array<uint8_t, 32>& digest) {
    if (data.empty()) {
        return false;
    }
    std::array<uint8_t, 32> first{};
    return Crypto::SHA256(data.data(), data.size(), first) &&
           Crypto::SHA256(first.data(), first.size(), digest);
}

bool ParseRawTransaction(const std::vector<uint8_t>& raw, ParsedRawTransaction& parsed) {
    parsed = {};
    size_t offset = 0;
    uint32_t version = 0;
    if (!ReadUInt32LE(raw, offset, version)) {
        return false;
    }
    parsed.version = version;

    bool has_witness = false;
    if (offset < raw.size() && raw[offset] == 0x00) {
        if (offset + 1 >= raw.size() || raw[offset + 1] != 0x01) {
            return false;
        }
        has_witness = true;
        offset += 2;
    }

    uint64_t input_count = 0;
    if (!ReadVarInt(raw, offset, input_count) || input_count == 0 ||
        input_count > kMaxTransactionInputs) {
        return false;
    }
    for (uint64_t i = 0; i < input_count; ++i) {
        if (offset > raw.size() || raw.size() - offset < 32) {
            return false;
        }
        std::vector<uint8_t> txid(raw.begin() + offset, raw.begin() + offset + 32);
        offset += 32;
        std::reverse(txid.begin(), txid.end());

        uint32_t output_index = 0;
        if (!ReadUInt32LE(raw, offset, output_index)) {
            return false;
        }

        uint64_t script_length = 0;
        if (!ReadVarInt(raw, offset, script_length) || offset > raw.size() ||
            script_length > raw.size() - offset) {
            return false;
        }
        offset += static_cast<size_t>(script_length);

        uint32_t sequence = 0;
        if (!ReadUInt32LE(raw, offset, sequence)) {
            return false;
        }
        parsed.inputs.push_back({BytesToHex(txid), output_index, sequence});
    }

    uint64_t output_count = 0;
    if (!ReadVarInt(raw, offset, output_count) || output_count == 0 ||
        output_count > kMaxTransactionOutputs) {
        return false;
    }
    for (uint64_t i = 0; i < output_count; ++i) {
        uint64_t value = 0;
        if (!ReadUInt64LE(raw, offset, value)) {
            return false;
        }

        uint64_t script_length = 0;
        if (!ReadVarInt(raw, offset, script_length) || offset > raw.size() ||
            script_length > raw.size() - offset) {
            return false;
        }
        std::vector<uint8_t> script(raw.begin() + offset, raw.begin() + offset + script_length);
        offset += static_cast<size_t>(script_length);
        parsed.outputs.push_back({value, BytesToHex(script)});
    }

    if (has_witness) {
        for (uint64_t i = 0; i < input_count; ++i) {
            uint64_t stack_items = 0;
            if (!ReadVarInt(raw, offset, stack_items) || stack_items > 1000) {
                return false;
            }
            for (uint64_t j = 0; j < stack_items; ++j) {
                uint64_t item_length = 0;
                if (!ReadVarInt(raw, offset, item_length) || offset > raw.size() ||
                    item_length > raw.size() - offset) {
                    return false;
                }
                offset += static_cast<size_t>(item_length);
            }
        }
    }

    uint32_t lock_time = 0;
    if (!ReadUInt32LE(raw, offset, lock_time) || offset != raw.size()) {
        return false;
    }
    parsed.lock_time = lock_time;
    return true;
}

bool BuildNestedP2wpkhScriptCode(const std::string& p2sh_script_hex,
                                 const std::vector<uint8_t>& private_key,
                                 std::string& script_code_hex) {
    std::vector<uint8_t> p2sh_script;
    if (!HexToBytes(p2sh_script_hex, p2sh_script) || !IsP2shScript(p2sh_script)) {
        return false;
    }

    std::vector<uint8_t> public_key;
    if (!Crypto::GetSigner().DerivePublicKey(private_key, public_key)) {
        return false;
    }

    std::array<uint8_t, 32> sha256_hash{};
    std::array<uint8_t, 20> key_hash{};
    if (!Crypto::SHA256(public_key.data(), public_key.size(), sha256_hash) ||
        !Crypto::RIPEMD160(sha256_hash.data(), sha256_hash.size(), key_hash)) {
        return false;
    }

    // P2SH-P2WPKH: the redeem script is the P2PKH script for the key.
    std::vector<uint8_t> script_code{0x76, 0xa9, 0x14};
    script_code.insert(script_code.end(), key_hash.begin(), key_hash.end());
    script_code.push_back(0x88);
    script_code.push_back(0xac);

    std::array<uint8_t, 32> redeem_sha256{};
    std::array<uint8_t, 20> redeem_hash{};
    if (!Crypto::SHA256(script_code.data(), script_code.size(), redeem_sha256) ||
        !Crypto::RIPEMD160(redeem_sha256.data(), redeem_sha256.size(), redeem_hash)) {
        return false;
    }
    if (!std::equal(redeem_hash.begin(), redeem_hash.end(), p2sh_script.begin() + 2)) {
        return false;
    }

    script_code_hex = BytesToHex(script_code);
    return true;
}

bool VerifySigningHashes(
    const BlockCypher::CreateTransactionResponse& created,
    const std::map<std::string, std::vector<uint8_t>>& private_keys, std::string& error) {
    if (!created.tosign_tx.empty()) {
        if (created.tosign_tx.size() != created.tosign.size()) {
            error = "Provider returned an inconsistent number of signing transactions";
            return false;
        }

        for (size_t i = 0; i < created.tosign_tx.size(); ++i) {
            std::vector<uint8_t> raw_tx;
            if (!HexToBytes(created.tosign_tx[i], raw_tx)) {
                error = "Provider returned a malformed signing transaction";
                return false;
            }

            std::array<uint8_t, 32> digest{};
            std::array<uint8_t, 32> expected_hash{};
            if (!DoubleSHA256(raw_tx, digest) || !ParseHash32(created.tosign[i], expected_hash) ||
                digest != expected_hash) {
                error = "Provider signing hash does not match its transaction";
                return false;
            }

            ParsedRawTransaction parsed_tx;
            if (!ParseRawTransaction(raw_tx, parsed_tx) ||
                parsed_tx.version != created.tx.ver ||
                parsed_tx.lock_time != created.tx.lock_time ||
                parsed_tx.inputs.size() != created.tx.inputs.size() ||
                parsed_tx.outputs.size() != created.tx.outputs.size()) {
                error = "Provider returned an unparseable signing transaction";
                return false;
            }

            for (size_t j = 0; j < parsed_tx.inputs.size(); ++j) {
                const auto& parsed_input = parsed_tx.inputs[j];
                const auto& expected_input = created.tx.inputs[j];
                if (LowercaseAscii(parsed_input.prev_hash) !=
                        LowercaseAscii(expected_input.prev_hash) ||
                    parsed_input.output_index != expected_input.output_index ||
                    parsed_input.sequence != expected_input.sequence) {
                    error = "Provider signing transaction spends unexpected inputs";
                    return false;
                }
            }

            for (size_t j = 0; j < parsed_tx.outputs.size(); ++j) {
                const auto& parsed_output = parsed_tx.outputs[j];
                const auto& expected_output = created.tx.outputs[j];
                if (parsed_output.value != expected_output.value ||
                    LowercaseAscii(parsed_output.script) !=
                        LowercaseAscii(expected_output.script)) {
                    error = "Provider signing transaction pays unexpected outputs";
                    return false;
                }
            }
        }
        return true;
    }

    Crypto::BitcoinTransaction local_tx{};
    local_tx.version = created.tx.ver;
    local_tx.locktime = created.tx.lock_time;
    for (const auto& input : created.tx.inputs) {
        Crypto::TransactionInput local_input{};
        local_input.txid = input.prev_hash;
        local_input.vout = input.output_index;
        local_input.sequence = input.sequence;
        local_tx.inputs.push_back(std::move(local_input));
    }
    for (const auto& output : created.tx.outputs) {
        Crypto::TransactionOutput local_output{};
        local_output.amount = output.value;
        local_output.script_pubkey = output.script;
        if (!output.addresses.empty()) {
            local_output.address = output.addresses.front();
        }
        local_tx.outputs.push_back(std::move(local_output));
    }

    for (size_t i = 0; i < created.tx.inputs.size(); ++i) {
        const auto& input = created.tx.inputs[i];
        std::array<uint8_t, 32> expected_hash{};
        if (!ParseHash32(created.tosign[i], expected_hash)) {
            error = "Provider returned a malformed signing hash";
            return false;
        }

        std::vector<uint8_t> script_bytes;
        if (!HexToBytes(input.script, script_bytes)) {
            error = "Provider returned an input with an invalid script";
            return false;
        }

        const std::string script_type = LowercaseAscii(input.script_type);
        std::array<uint8_t, 32> computed_hash{};
        bool computed = false;

        if (IsP2shScript(script_bytes)) {
            // Nested SegWit (P2SH-P2WPKH) can be verified locally. Any other
            // P2SH spend (for example legacy multisig) requires script material
            // this wallet does not have, so fail closed instead of signing an
            // opaque hash.
            std::string script_code_hex;
            bool nested_supported = false;
            for (const auto& address : input.addresses) {
                const auto key_it = private_keys.find(address);
                if (key_it != private_keys.end() && key_it->second.size() == 32 &&
                    BuildNestedP2wpkhScriptCode(input.script, key_it->second, script_code_hex)) {
                    nested_supported = true;
                    break;
                }
            }
            if (!nested_supported) {
                error = "Unsupported P2SH input; refusing to sign an unverifiable hash";
                return false;
            }
            computed = Crypto::CreateSegWitSigHash(local_tx, i, script_code_hex,
                                                   input.output_value, computed_hash);
        } else if (script_type == "pay-to-witness-pubkey-hash" || IsP2wpkhScript(script_bytes)) {
            computed = Crypto::CreateSegWitSigHash(local_tx, i, input.script, input.output_value,
                                                   computed_hash);
        } else if (script_type == "pay-to-pubkey-hash" || script_type == "pay-to-pubkey" ||
                   IsP2pkhScript(script_bytes) || IsP2pkScript(script_bytes)) {
            computed = Crypto::CreateTransactionSigHash(local_tx, i, input.script, computed_hash);
        } else {
            error = "Unsupported input script type; refusing to sign an unverifiable hash";
            return false;
        }

        if (!computed) {
            error = "Failed to verify the provider's signing hash";
            return false;
        }
        if (computed_hash != expected_hash) {
            error = "Provider signing hash does not match the transaction";
            return false;
        }
    }
    return true;
}

bool ValidateCreatedTransaction(
    const BlockCypher::CreateTransactionResponse& created,
    const BlockCypher::CreateTransactionRequest& request,
    const std::set<std::string>& source_addresses, uint64_t authorized_fee,
    uint64_t max_amount, uint64_t& actual_fee, std::string& error) {
    if (created.errors.empty() == false || created.raw_tx_json.empty()) {
        error = "Provider returned an incomplete transaction template";
        return false;
    }
    if (created.tx.inputs.empty() || created.tx.outputs.empty() ||
        created.tx.inputs.size() > kMaxTransactionInputs ||
        created.tx.outputs.size() > kMaxTransactionOutputs) {
        error = "Provider returned an invalid transaction shape";
        return false;
    }
    if (created.tosign.size() != created.tx.inputs.size()) {
        error = "Provider returned an inconsistent number of signing hashes";
        return false;
    }
    if (created.tx.double_spend) {
        error = "Provider marked the transaction as a double spend";
        return false;
    }

    uint64_t input_total = 0;
    std::set<std::string> outpoints;
    for (size_t i = 0; i < created.tx.inputs.size(); ++i) {
        const auto& input = created.tx.inputs[i];
        if (input.addresses.empty()) {
            error = "Provider returned an input without an address";
            return false;
        }
        for (const auto& address : input.addresses) {
            if (source_addresses.find(address) == source_addresses.end()) {
                error = "Provider added an input that is not owned by this wallet";
                return false;
            }
        }

        if (!input.prev_hash.empty()) {
            const std::string outpoint =
                input.prev_hash + ":" + std::to_string(input.output_index);
            if (!outpoints.insert(outpoint).second) {
                error = "Provider returned a duplicate transaction input";
                return false;
            }
        }

        if (input.output_value == 0 ||
            !CheckedAdd(input_total, input.output_value, input_total) ||
            input_total > max_amount) {
            error = "Provider returned invalid input amounts";
            return false;
        }

        std::array<uint8_t, 32> hash{};
        if (!ParseHash32(created.tosign[i], hash)) {
            error = "Provider returned a malformed signing hash";
            return false;
        }
    }

    std::vector<bool> matched_outputs(request.outputs.size(), false);
    uint64_t output_total = 0;
    for (const auto& output : created.tx.outputs) {
        if (output.value == 0 || output.value > max_amount ||
            !CheckedAdd(output_total, output.value, output_total) || output_total > max_amount) {
            error = "Provider returned invalid output amounts";
            return false;
        }
        if (output.addresses.size() != 1) {
            error = "Provider returned an output with an unexpected address set";
            return false;
        }

        // The network pays the scriptPubKey, not the display address. Bind
        // them together so a malicious template cannot show a benign address
        // while paying an attacker script.
        std::vector<uint8_t> expected_script;
        std::vector<uint8_t> actual_script;
        if (!BuildOutputScript(output.addresses.front(), expected_script) ||
            !HexToBytes(output.script, actual_script) || expected_script != actual_script) {
            error = "Provider returned an output whose script does not match its address";
            return false;
        }

        bool matched_requested_output = false;
        for (size_t i = 0; i < request.outputs.size(); ++i) {
            if (!matched_outputs[i] && output.value == request.outputs[i].second &&
                output.addresses.size() == 1 &&
                output.addresses.front() == request.outputs[i].first) {
                matched_outputs[i] = true;
                matched_requested_output = true;
                break;
            }
        }
        if (matched_requested_output) {
            continue;
        }

        // Any output that was not explicitly requested must be change back to
        // an address this wallet controls. This prevents a compromised API
        // from inserting a payment to an attacker.
        if (output.addresses.empty()) {
            error = "Provider added an output without an address";
            return false;
        }
        for (const auto& address : output.addresses) {
            if (source_addresses.find(address) == source_addresses.end()) {
                error = "Provider added an unexpected transaction output";
                return false;
            }
        }
    }

    if (std::find(matched_outputs.begin(), matched_outputs.end(), false) != matched_outputs.end()) {
        error = "Provider omitted an expected transaction output";
        return false;
    }
    if (output_total > input_total) {
        error = "Provider created a transaction that spends more than its inputs";
        return false;
    }

    actual_fee = input_total - output_total;
    if (actual_fee == 0 || actual_fee > authorized_fee) {
        error = "Provider attempted to charge an unauthorized transaction fee";
        return false;
    }
    if (created.tx.fees != 0 && created.tx.fees != actual_fee) {
        error = "Provider reported an inconsistent transaction fee";
        return false;
    }
    return true;
}

}  // namespace

SimpleWallet::SimpleWallet(const std::string& network) : current_network(network) {
    client = std::make_unique<BlockCypher::BlockCypherClient>(network);
    provider_config.type = BitcoinProviderType::BlockCypher;
    provider_config.enableFallback = true;
    ApplyProviderConfig(provider_config);
}

SimpleWallet::~SimpleWallet() {
    Crypto::SecureClear(api_token.data(), api_token.size());
    Crypto::SecureClear(provider_config.rpcPassword.data(), provider_config.rpcPassword.size());
    Crypto::SecureClear(provider_config.rpcUsername.data(), provider_config.rpcUsername.size());
}

void SimpleWallet::SetApiToken(const std::string& token) {
    if (&token != &api_token) {
        Crypto::SecureClear(api_token.data(), api_token.size());
        api_token = token;
    }
    if (client) {
        client->SetApiToken(token);
    }
    ApplyProviderConfig(provider_config);
}

void SimpleWallet::SetNetwork(const std::string& network) {
    current_network = network;
    if (client) {
        client->SetNetwork(network);
    }
    ApplyProviderConfig(provider_config);
}

void SimpleWallet::ApplyProviderConfig(const BitcoinProviderConfig& config) {
    if (&config != &provider_config) {
        Crypto::SecureClear(provider_config.rpcPassword.data(), provider_config.rpcPassword.size());
        Crypto::SecureClear(provider_config.rpcUsername.data(), provider_config.rpcUsername.size());
        provider_config = config;
    }

    BitcoinProviders::ProviderConfig providerConfig;
    providerConfig.network = current_network;
    providerConfig.apiToken = api_token;
    providerConfig.rpcUrl = provider_config.rpcUrl;
    providerConfig.rpcUsername = provider_config.rpcUsername;
    providerConfig.rpcPassword = provider_config.rpcPassword;
    providerConfig.allowInsecureHttp = provider_config.allowInsecureHttp;
    providerConfig.enableFallback = provider_config.enableFallback;
    providerConfig.type = (provider_config.type == BitcoinProviderType::BitcoinRpc)
                              ? BitcoinProviders::ProviderType::BitcoinRpc
                              : BitcoinProviders::ProviderType::BlockCypher;

    provider = BitcoinProviders::CreateProvider(providerConfig);

    // Never silently downgrade to a third-party provider unless the user
    // explicitly enabled fallback. Otherwise a misconfigured RPC node would
    // leak wallet addresses to BlockCypher without consent.
    if (!provider && provider_config.enableFallback) {
        BitcoinProviders::ProviderConfig fallbackConfig;
        fallbackConfig.type = BitcoinProviders::ProviderType::BlockCypher;
        fallbackConfig.network = current_network;
        fallbackConfig.apiToken = api_token;
        provider = BitcoinProviders::CreateProvider(fallbackConfig);
        SecureClearProviderConfig(fallbackConfig);
    }

    if (provider_config.enableFallback &&
        providerConfig.type != BitcoinProviders::ProviderType::BlockCypher) {
        BitcoinProviders::ProviderConfig fallbackConfig;
        fallbackConfig.type = BitcoinProviders::ProviderType::BlockCypher;
        fallbackConfig.network = current_network;
        fallbackConfig.apiToken = api_token;
        fallbackProvider = BitcoinProviders::CreateProvider(fallbackConfig);
        SecureClearProviderConfig(fallbackConfig);
    } else {
        fallbackProvider.reset();
    }

    SecureClearProviderConfig(providerConfig);
}

ReceiveInfo SimpleWallet::GetAddressInfo(const std::string& address) {
    ReceiveInfo info;
    info.address = address;
    info.confirmed_balance = 0;
    info.unconfirmed_balance = 0;
    info.transaction_count = 0;

    if (!ValidateAddress(address)) {
        return info;
    }

    std::optional<BitcoinProviders::AddressInfo> providerInfo;
    if (provider) {
        providerInfo = provider->getAddressInfo(address, 10);
    }
    if (!providerInfo && fallbackProvider) {
        providerInfo = fallbackProvider->getAddressInfo(address, 10);
    }

    if (providerInfo) {
        info.confirmed_balance = providerInfo->confirmedBalance;
        info.unconfirmed_balance = providerInfo->unconfirmedBalance;
        info.transaction_count = providerInfo->transactionCount;
        info.recent_transactions = providerInfo->recentTransactions;
    }

    return info;
}

uint64_t SimpleWallet::GetBalance(const std::string& address) {
    if (!ValidateAddress(address)) {
        return 0;
    }

    std::optional<uint64_t> balance;
    if (provider) {
        balance = provider->getBalance(address);
    }
    if (!balance && fallbackProvider) {
        balance = fallbackProvider->getBalance(address);
    }

    return balance.value_or(0);
}

std::vector<std::string> SimpleWallet::GetTransactionHistory(const std::string& address,
                                                             uint32_t limit) {
    if (!ValidateAddress(address) || limit == 0 || limit > 1000) {
        return {};
    }

    std::optional<BitcoinProviders::AddressInfo> providerInfo;
    if (provider) {
        providerInfo = provider->getAddressInfo(address, limit);
    }
    if (!providerInfo && fallbackProvider) {
        providerInfo = fallbackProvider->getAddressInfo(address, limit);
    }

    if (providerInfo) {
        return providerInfo->recentTransactions;
    }

    return {};
}

SendTransactionResult SimpleWallet::SendFunds(
    const std::vector<std::string>& from_addresses, const std::string& to_address,
    uint64_t amount_satoshis, const std::map<std::string, std::vector<uint8_t>>& private_keys,
    uint64_t fee_satoshis, bool enable_rbf) {
    SendTransactionResult result;
    result.success = false;
    result.total_fees = 0;

    if (!client) {
        result.error_message = "BlockCypher client not initialized";
        return result;
    }

    const uint64_t max_amount = MaxAmountForNetwork(current_network);
    if (from_addresses.empty() || from_addresses.size() > kMaxTransactionInputs) {
        result.error_message = "Invalid number of source addresses";
        return result;
    }
    if (!IsValidSendAmount(amount_satoshis, max_amount)) {
        result.error_message = "Invalid or out-of-range transaction amount";
        return result;
    }
    if (fee_satoshis > kMaxFeeSatoshis || fee_satoshis > max_amount) {
        result.error_message = "Transaction fee exceeds the safety limit";
        return result;
    }
    if (fee_satoshis != 0 && amount_satoshis > max_amount - fee_satoshis) {
        result.error_message = "Transaction amount plus fee exceeds the network supply";
        return result;
    }

    // Validate addresses and reject duplicate source addresses. Reusing the
    // same address as two inputs complicates signing-hash mapping and can be
    // used to confuse change detection.
    std::set<std::string> source_addresses;
    for (const auto& addr : from_addresses) {
        if (!client->IsValidAddress(addr) || !source_addresses.insert(addr).second) {
            result.error_message = "Invalid or duplicate source address: " + addr;
            return result;
        }
    }
    if (!client->IsValidAddress(to_address)) {
        result.error_message = "Invalid destination address: " + to_address;
        return result;
    }

    // Verify we have a well-formed private key for every source address.
    for (const auto& addr : from_addresses) {
        const auto key_it = private_keys.find(addr);
        if (key_it == private_keys.end() || key_it->second.size() != 32) {
            result.error_message = "Missing or malformed private key for address: " + addr;
            return result;
        }
    }

    // Check balances. A failed balance lookup must abort the send rather than
    // treating the unknown balance as zero or proceeding on partial data.
    uint64_t total_available = 0;
    for (const auto& addr : from_addresses) {
        auto balance_result = client->GetAddressBalance(addr);
        if (!balance_result || balance_result->balance > max_amount ||
            !CheckedAdd(total_available, balance_result->balance, total_available) ||
            total_available > max_amount) {
            result.error_message = "Unable to verify the spendable balance";
            return result;
        }
    }

    // Estimate fees if not provided.
    if (fee_satoshis == 0) {
        auto fee_estimate = client->EstimateFees();
        uint64_t estimated_fee = 0;
        if (!fee_estimate || *fee_estimate == 0 || *fee_estimate > max_amount ||
            !CheckedMulDiv(*fee_estimate, 250, 1000, estimated_fee) || estimated_fee == 0) {
            estimated_fee = 10000;  // Conservative fallback.
        }
        fee_satoshis = estimated_fee;
    }

    if (fee_satoshis == 0 || fee_satoshis > kMaxFeeSatoshis ||
        amount_satoshis > max_amount - fee_satoshis) {
        result.error_message = "Estimated transaction fee exceeds the safety limit";
        return result;
    }

    uint64_t total_required = 0;
    if (!CheckedAdd(amount_satoshis, fee_satoshis, total_required) ||
        total_available < total_required) {
        result.error_message =
            "Insufficient funds. Available: " + std::to_string(total_available) +
            " satoshis, Required: " + std::to_string(total_required) + " satoshis";
        return result;
    }

    // Create transaction request
    BlockCypher::CreateTransactionRequest tx_request;
    tx_request.input_addresses = from_addresses;
    tx_request.outputs.emplace_back(to_address, amount_satoshis);
    tx_request.fees = fee_satoshis;
    tx_request.enable_rbf = enable_rbf;

    // Create the transaction skeleton
    auto create_result = client->CreateTransaction(tx_request);
    if (!create_result) {
        result.error_message = "Failed to create transaction";
        return result;
    }

    if (!create_result->errors.empty()) {
        result.error_message = "Transaction creation error: " + create_result->errors;
        return result;
    }

    // BIP-125 RBF opt-in was included in the txs/new request so the sequence is
    // covered by the signing hashes returned by BlockCypher.

    // The hosted provider builds the unsigned transaction. Verify that the
    // template it returned is exactly the payment we asked for before exposing
    // any signature material. A compromised or buggy provider must not be able
    // to redirect funds, add inputs, or inflate the fee.
    uint64_t actual_fee = 0;
    if (!ValidateCreatedTransaction(*create_result, tx_request, source_addresses, fee_satoshis,
                                    max_amount, actual_fee, result.error_message)) {
        return result;
    }

    // Bind every provider-supplied signing hash to the transaction we just
    // validated. Without this check a malicious API could show us a benign
    // transaction while asking us to sign a different one that drains funds.
    if (!VerifySigningHashes(*create_result, private_keys, result.error_message)) {
        return result;
    }

    // BlockCypher provides hashes to sign in the 'tosign' array. Each hash is
    // positionally associated with the corresponding input in tx.inputs; map
    // the signing key from that input's address instead of assuming that the
    // caller's address order matches the provider's input order.
    create_result->signatures.clear();
    create_result->pubkeys.clear();

    for (size_t i = 0; i < create_result->tosign.size(); i++) {
        std::array<uint8_t, 32> hash_bytes{};
        if (!ParseHash32(create_result->tosign[i], hash_bytes)) {
            result.error_message = "Provider returned a malformed signing hash";
            return result;
        }

        std::string input_address;
        for (const auto& address : create_result->tx.inputs[i].addresses) {
            if (private_keys.find(address) != private_keys.end()) {
                input_address = address;
                break;
            }
        }
        if (input_address.empty()) {
            result.error_message = "No private key is available for a transaction input";
            return result;
        }

        const auto key_it = private_keys.find(input_address);
        if (key_it == private_keys.end() || key_it->second.size() != 32) {
            result.error_message = "Missing or malformed private key for transaction input";
            return result;
        }
        const auto& priv_key = key_it->second;

        Crypto::ECDSASignature signature;
        if (!Crypto::GetSigner().Sign(priv_key, hash_bytes, signature)) {
            result.error_message = "Failed to sign transaction hash " + std::to_string(i);
            return result;
        }

        // Convert signature to hex string
        std::stringstream sig_hex;
        sig_hex << std::hex << std::setfill('0');
        for (uint8_t byte : signature.der_encoded) {
            sig_hex << std::setw(2) << static_cast<int>(byte);
        }
        create_result->signatures.push_back(sig_hex.str());

        // Extract public key from private key
        std::vector<uint8_t> public_key;
        if (!Crypto::GetSigner().DerivePublicKey(priv_key, public_key)) {
            result.error_message = "Failed to derive public key from private key";
            return result;
        }

        // Convert public key to hex string
        std::stringstream pubkey_hex;
        pubkey_hex << std::hex << std::setfill('0');
        for (uint8_t byte : public_key) {
            pubkey_hex << std::setw(2) << static_cast<int>(byte);
        }
        create_result->pubkeys.push_back(pubkey_hex.str());
    }

    // Send the signed transaction
    auto send_result = client->SendSignedTransaction(*create_result);
    if (!send_result) {
        result.error_message = "Failed to broadcast transaction";
        return result;
    }

    // Success!
    result.success = true;
    result.transaction_hash = send_result.value();
    result.total_fees = actual_fee;
    result.error_message = "Transaction signed and broadcast successfully";

    return result;
}

SendTransactionResult SimpleWallet::BumpTransactionFee(
    const std::string& txid, uint64_t new_fee_rate,
    const std::map<std::string, std::vector<uint8_t>>& private_keys) {
    SendTransactionResult result;
    result.success = false;

    if (!client) {
        result.error_message = "BlockCypher client not initialized";
        return result;
    }
    if (!IsHexString(txid, 32)) {
        result.error_message = "Invalid transaction hash";
        return result;
    }
    if (new_fee_rate == 0 || new_fee_rate > kMaxFeeRateSatoshisPerByte) {
        result.error_message = "Invalid replacement fee rate";
        return result;
    }

    // 1. Get original transaction details
    auto tx_info = client->GetTransaction(txid);
    if (!tx_info) {
        result.error_message = "Could not find original transaction: " + txid;
        return result;
    }

    if (tx_info->confirmations > 0) {
        result.error_message = "Transaction already confirmed, cannot bump fee.";
        return result;
    }
    if (tx_info->double_spend) {
        result.error_message = "Original transaction is marked as a double spend.";
        return result;
    }

    // 2. Identify inputs and outputs for replacement
    // BIP125 requirement: Replacement must spend at least one of the same inputs.
    // Only use inputs we actually control; never sign a replacement for an
    // input whose key we do not have.
    std::set<std::string> unique_input_addresses;
    for (const auto& input : tx_info->inputs) {
        bool found_controlled_address = false;
        for (const auto& addr : input.addresses) {
            const auto key_it = private_keys.find(addr);
            if (key_it != private_keys.end() && key_it->second.size() == 32) {
                unique_input_addresses.insert(addr);
                found_controlled_address = true;
            }
        }
        if (!found_controlled_address) {
            result.error_message =
                "Original transaction contains an input that this wallet does not control.";
            return result;
        }
    }

    std::vector<std::string> input_addresses(unique_input_addresses.begin(),
                                             unique_input_addresses.end());
    if (input_addresses.empty() || input_addresses.size() > kMaxTransactionInputs) {
        result.error_message =
            "Could not identify any usable input addresses in the original transaction.";
        return result;
    }

    // 3. Create replacement transaction
    uint64_t estimated_size = tx_info->vsize > 0 ? tx_info->vsize : tx_info->size;
    if (estimated_size == 0) {
        estimated_size = 250;
    }
    if (estimated_size > 1000000ULL ||
        estimated_size > (std::numeric_limits<uint64_t>::max)() / new_fee_rate) {
        result.error_message = "Original transaction size is invalid.";
        return result;
    }

    uint64_t new_fee = estimated_size * new_fee_rate;
    if (new_fee <= tx_info->fees) {
        if (tx_info->fees > kMaxFeeSatoshis - 1000) {
            result.error_message = "Replacement fee exceeds the safety limit.";
            return result;
        }
        new_fee = tx_info->fees + 1000;  // Force an increase
    }
    if (new_fee == 0 || new_fee > kMaxFeeSatoshis || new_fee >= tx_info->total) {
        result.error_message = "Replacement fee exceeds the safety limit.";
        return result;
    }

    // Identify the original recipient and preserve its exact amount. The
    // replacement must not redirect the original change output to the
    // recipient, which would silently overpay them.
    std::string recipient;
    uint64_t recipient_amount = 0;
    for (const auto& output : tx_info->outputs) {
        for (const auto& addr : output.addresses) {
            if (unique_input_addresses.find(addr) == unique_input_addresses.end()) {
                recipient = addr;
                recipient_amount = output.value;
                break;
            }
        }
        if (!recipient.empty()) {
            break;
        }
    }

    uint64_t amount_to_send = recipient_amount;
    if (recipient.empty()) {
        // If we can't find a recipient (e.g., self-transfer), send the whole
        // output value back to the source, minus the replacement fee.
        recipient = input_addresses.front();
        amount_to_send = tx_info->total - new_fee;
    } else if (recipient_amount == 0 || recipient_amount > tx_info->total ||
               new_fee > tx_info->total - recipient_amount) {
        result.error_message = "Original transaction has insufficient output value for this fee.";
        return result;
    }

    if (!IsValidSendAmount(amount_to_send, MaxAmountForNetwork(current_network))) {
        result.error_message = "Replacement amount is invalid.";
        return result;
    }

    // Call SendFunds with RBF enabled.
    return SendFunds(input_addresses, recipient, amount_to_send, private_keys, new_fee, true);
}

SendTransactionResult SimpleWallet::CreateCPFPTransaction(
    const std::string& parent_txid, uint64_t fee_rate,
    const std::map<std::string, std::vector<uint8_t>>& private_keys) {
    SendTransactionResult result;
    result.success = false;

    if (!client) {
        result.error_message = "BlockCypher client not initialized";
        return result;
    }
    if (!IsHexString(parent_txid, 32)) {
        result.error_message = "Invalid parent transaction hash";
        return result;
    }
    if (fee_rate == 0 || fee_rate > kMaxFeeRateSatoshisPerByte) {
        result.error_message = "Invalid CPFP fee rate";
        return result;
    }

    // CPFP (Child-Pays-For-Parent) logic:
    // 1. Spend an unconfirmed output from the parent TX that we control
    auto tx_info = client->GetTransaction(parent_txid);
    if (!tx_info) {
        result.error_message = "Could not find parent transaction: " + parent_txid;
        return result;
    }
    if (tx_info->double_spend) {
        result.error_message = "Parent transaction is marked as a double spend.";
        return result;
    }

    // Find an address in the TX outputs that we have a private key for.
    std::string our_address;
    uint64_t parent_output_value = 0;
    for (const auto& output : tx_info->outputs) {
        for (const auto& addr : output.addresses) {
            const auto key_it = private_keys.find(addr);
            if (key_it != private_keys.end() && key_it->second.size() == 32) {
                our_address = addr;
                parent_output_value = output.value;
                break;
            }
        }
        if (!our_address.empty()) {
            break;
        }
    }

    if (our_address.empty()) {
        result.error_message = "We don't control any outputs in the parent transaction.";
        return result;
    }

    // 2. Create a "sweep" transaction from our_address back to our_address
    // with a fee that covers both the parent and the child.
    if (parent_output_value == 0 ||
        parent_output_value > MaxAmountForNetwork(current_network) ||
        250ULL > (std::numeric_limits<uint64_t>::max)() / fee_rate) {
        result.error_message = "Parent output value is invalid.";
        return result;
    }
    const uint64_t cpfp_fee = 250ULL * fee_rate;
    if (cpfp_fee == 0 || cpfp_fee > kMaxFeeSatoshis || cpfp_fee >= parent_output_value) {
        result.error_message = "CPFP fee exceeds the parent output value.";
        return result;
    }

    const uint64_t amount_to_send = parent_output_value - cpfp_fee;
    if (!IsValidSendAmount(amount_to_send, MaxAmountForNetwork(current_network))) {
        result.error_message = "CPFP output amount is invalid.";
        return result;
    }

    return SendFunds({our_address}, our_address, amount_to_send, private_keys, cpfp_fee, true);
}

bool SimpleWallet::ValidateAddress(const std::string& address) {
    if (!client) {
        return false;
    }
    return client->IsValidAddress(address);
}

uint64_t SimpleWallet::EstimateTransactionFee() {
    std::optional<uint64_t> feeRate;
    if (provider) {
        feeRate = provider->estimateFeeRate();
    }
    if (!feeRate && fallbackProvider) {
        feeRate = fallbackProvider->estimateFeeRate();
    }

    uint64_t estimated_fee = 0;
    if (feeRate && *feeRate <= MaxAmountForNetwork(current_network) &&
        CheckedMulDiv(*feeRate, 250, 1000, estimated_fee) && estimated_fee > 0 &&
        estimated_fee <= kMaxFeeSatoshis) {
        return estimated_fee;
    }

    if (client) {
        auto fee_estimate = client->EstimateFees();
        if (fee_estimate && *fee_estimate <= MaxAmountForNetwork(current_network) &&
            CheckedMulDiv(*fee_estimate, 250, 1000, estimated_fee) && estimated_fee > 0 &&
            estimated_fee <= kMaxFeeSatoshis) {
            return estimated_fee;
        }
    }

    return 10000;  // Default fallback
}

uint64_t SimpleWallet::ConvertBTCToSatoshis(double btc_amount) {
    if (!std::isfinite(btc_amount) || btc_amount < 0.0) {
        return 0;
    }
    const long double satoshis =
        std::round(static_cast<long double>(btc_amount) * static_cast<long double>(kSatoshisPerBtc));
    if (satoshis < 0.0L || satoshis > static_cast<long double>(kMaxBitcoinSatoshis)) {
        return 0;
    }
    return static_cast<uint64_t>(satoshis);
}

double SimpleWallet::ConvertSatoshisToBTC(int64_t satoshis) {
    return static_cast<double>(satoshis) / 100000000.0;
}

std::string SimpleWallet::GetNetworkInfo() {
    std::string providerName = "BlockCypher";
    if (provider) {
        providerName = provider->name();
    }
    return "Connected to " + providerName + " - Network: " + current_network;
}

// ===== Ethereum Wallet Implementation =====

EthereumWallet::EthereumWallet(const std::string& network) : current_network(network) {
    client = std::make_unique<EthereumService::EthereumClient>(network);
}

void EthereumWallet::SetApiToken(const std::string& token) {
    if (client) {
        client->SetApiToken(token);
    }
}

void EthereumWallet::SetNetwork(const std::string& network) {
    current_network = network;
    if (client) {
        client->SetNetwork(network);
    }
}

std::optional<EthereumService::AddressBalance> EthereumWallet::GetAddressInfo(
    const std::string& address) {
    if (!client || !client->IsValidAddress(address)) {
        return std::nullopt;
    }
    return client->GetAddressBalance(address);
}

double EthereumWallet::GetBalance(const std::string& address) {
    if (!client || !client->IsValidAddress(address)) {
        return 0.0;
    }

    auto balance_result = client->GetAddressBalance(address);
    if (balance_result) {
        return balance_result->balance_eth;
    }

    return 0.0;
}

std::vector<EthereumService::Transaction> EthereumWallet::GetTransactionHistory(
    const std::string& address, uint32_t limit) {
    if (!client || !client->IsValidAddress(address) || limit == 0 || limit > 1000) {
        return {};
    }

    auto tx_result = client->GetTransactionHistory(address, limit);
    if (tx_result) {
        return tx_result.value();
    }

    return {};
}

std::optional<EthereumService::GasPrice> EthereumWallet::GetGasPrice() {
    if (!client) {
        return std::nullopt;
    }
    return client->GetGasPrice();
}

bool EthereumWallet::ValidateAddress(const std::string& address) {
    if (!client) {
        return false;
    }
    return client->IsValidAddress(address);
}

double EthereumWallet::ConvertWeiToEth(const std::string& wei_str) {
    return EthereumService::EthereumClient::WeiToEth(wei_str);
}

std::string EthereumWallet::ConvertEthToWei(double eth) {
    return EthereumService::EthereumClient::EthToWei(eth);
}

ImportTokenResult EthereumWallet::importERC20Token(int walletId, const std::string& contractAddress,
                                                   Repository::TokenRepository& tokenRepo) {
    if (!client) {
        return {false, "Ethereum client not initialized."};
    }
    if (walletId < 0) {
        return {false, "Invalid wallet identifier."};
    }

    std::string canonicalContract;
    if (!client->IsValidAddress(contractAddress) ||
        LowercaseAscii(contractAddress) == "0x0000000000000000000000000000000000000000" ||
        !Crypto::EIP55_ToChecksumAddress(contractAddress, canonicalContract)) {
        return {false, "Invalid contract address."};
    }

    // Check if token already exists in the repository. Store and query the
    // canonical EIP-55 form so case differences cannot create duplicates.
    auto existingToken = tokenRepo.getToken(walletId, canonicalContract);
    if (existingToken.success) {
        auto tokenInfoOpt = client->GetTokenInfo(canonicalContract);
        if (tokenInfoOpt) {
            return {false, "Token already imported.", tokenInfoOpt.value()};
        }
        return {false, "Token already exists in DB, but could not fetch info."};
    }

    auto tokenInfoOpt = client->GetTokenInfo(canonicalContract);
    if (!tokenInfoOpt.has_value()) {
        return {false, "Failed to retrieve token information from the blockchain."};
    }

    auto& tokenInfo = tokenInfoOpt.value();
    tokenInfo.contract_address = canonicalContract;

    auto createResult = tokenRepo.createToken(walletId, tokenInfo.contract_address,
                                              tokenInfo.symbol, tokenInfo.name, tokenInfo.decimals);
    if (!createResult.success) {
        return {false, "Failed to save token to the database."};
    }

    return {true, "Token imported successfully.", tokenInfo};
}

std::optional<std::string> EthereumWallet::GetTokenBalance(const std::string& walletAddress,
                                                           const std::string& contractAddress) {
    if (!client || !client->IsValidAddress(walletAddress) ||
        !client->IsValidAddress(contractAddress) ||
        LowercaseAscii(walletAddress) == "0x0000000000000000000000000000000000000000" ||
        LowercaseAscii(contractAddress) == "0x0000000000000000000000000000000000000000") {
        return std::nullopt;
    }
    return client->GetTokenBalance(contractAddress, walletAddress);
}

std::optional<EthereumService::TokenInfo> EthereumWallet::GetTokenInfo(
    const std::string& contractAddress) {
    if (!client || !client->IsValidAddress(contractAddress) ||
        LowercaseAscii(contractAddress) == "0x0000000000000000000000000000000000000000") {
        return std::nullopt;
    }
    return client->GetTokenInfo(contractAddress);
}

EthereumSendResult EthereumWallet::SendFunds(const std::string& from_address,
                                             const std::string& to_address, double amount_eth,
                                             const std::string& private_key_hex,
                                             const std::string& gas_price_gwei,
                                             uint64_t gas_limit) {
    EthereumSendResult result;
    result.success = false;
    result.total_cost_eth = 0.0;

    if (!client) {
        result.error_message = "Ethereum client not initialized";
        return result;
    }

    if (!client->IsValidAddress(from_address) ||
        LowercaseAscii(from_address) == "0x0000000000000000000000000000000000000000") {
        result.error_message = "Invalid source address";
        return result;
    }
    if (!client->IsValidAddress(to_address) ||
        LowercaseAscii(to_address) == "0x0000000000000000000000000000000000000000") {
        result.error_message = "Invalid destination address";
        return result;
    }
    if (private_key_hex.empty()) {
        result.error_message = "Private key is required";
        return result;
    }
    if (!std::isfinite(amount_eth) || amount_eth <= 0.0) {
        result.error_message = "Invalid transaction amount";
        return result;
    }
    if (gas_limit == 0 || gas_limit > kMaxEthereumGasLimit) {
        result.error_message = "Invalid gas limit";
        return result;
    }

    const auto chain_id = ChainIdForNetwork(current_network);
    if (!chain_id) {
        result.error_message = "Unsupported Ethereum network";
        return result;
    }

    const auto value_wei =
        NormalizeUint256Decimal(EthereumService::EthereumClient::EthToWei(amount_eth));
    if (!value_wei || *value_wei == "0") {
        result.error_message = "Transaction amount is below one wei";
        return result;
    }

    std::optional<std::string> gas_price_wei;
    if (gas_price_gwei.empty()) {
        auto gas_price_result = client->GetGasPrice();
        if (!gas_price_result.has_value()) {
            result.error_message = "Failed to estimate gas price";
            return result;
        }
        gas_price_wei =
            DecimalScaledToUint256(gas_price_result->propose_gas_price, 9);
    } else {
        gas_price_wei = DecimalScaledToUint256(gas_price_gwei, 9);
    }
    if (!gas_price_wei || *gas_price_wei == "0") {
        result.error_message = "Invalid gas price";
        return result;
    }

    const auto gas_cost = MultiplyUint256ByUint64(*gas_price_wei, gas_limit);
    const auto total_cost =
        gas_cost ? AddUint256Decimal(*value_wei, *gas_cost) : std::nullopt;
    if (!total_cost) {
        result.error_message = "Transaction cost exceeds the uint256 range";
        return result;
    }

    auto balance_info = client->GetAddressBalance(from_address);
    if (!balance_info.has_value()) {
        result.error_message = "Failed to retrieve balance for source address";
        return result;
    }
    const auto balance_wei = NormalizeUint256Decimal(balance_info->balance_wei);
    if (!balance_wei) {
        result.error_message = "Provider returned an invalid balance";
        return result;
    }
    if (CompareUint256Decimal(*total_cost, *balance_wei) > 0) {
        result.error_message = "Insufficient funds to cover the amount and gas fee";
        return result;
    }

    auto signed_tx = client->CreateSignedTransaction(from_address, to_address, *value_wei,
                                                     *gas_price_wei, gas_limit, private_key_hex,
                                                     *chain_id);
    if (!signed_tx.has_value()) {
        result.error_message = "Failed to create signed transaction";
        return result;
    }

    auto tx_hash_result = client->BroadcastTransaction(signed_tx.value());
    if (!tx_hash_result.has_value()) {
        result.error_message = "Failed to broadcast transaction to network";
        return result;
    }

    result.success = true;
    result.transaction_hash = tx_hash_result.value();
    result.total_cost_wei = *total_cost;
    result.total_cost_eth = EthereumService::EthereumClient::WeiToEth(*total_cost);

    return result;
}

EthereumSendResult EthereumWallet::SendToken(const std::string& from_address,
                                             const std::string& contract_address,
                                             const std::string& to_address,
                                             const std::string& amount_raw,
                                             const std::string& private_key_hex,
                                             const std::string& gas_price_gwei,
                                             uint64_t gas_limit) {
    EthereumSendResult result;
    result.success = false;
    result.total_cost_eth = 0.0;

    if (!client) {
        result.error_message = "Ethereum client not initialized";
        return result;
    }

    const std::string zero_address = "0x0000000000000000000000000000000000000000";
    if (!client->IsValidAddress(from_address) ||
        LowercaseAscii(from_address) == zero_address) {
        result.error_message = "Invalid source address";
        return result;
    }
    if (!client->IsValidAddress(contract_address) ||
        LowercaseAscii(contract_address) == zero_address) {
        result.error_message = "Invalid token contract address";
        return result;
    }
    if (!client->IsValidAddress(to_address) || LowercaseAscii(to_address) == zero_address) {
        result.error_message = "Invalid destination address";
        return result;
    }
    if (private_key_hex.empty()) {
        result.error_message = "Private key is required";
        return result;
    }
    const auto normalized_amount = NormalizeUint256Decimal(amount_raw);
    if (!normalized_amount || *normalized_amount == "0") {
        result.error_message = "Invalid token amount";
        return result;
    }
    if (gas_limit == 0 || gas_limit > kMaxEthereumGasLimit) {
        result.error_message = "Invalid gas limit";
        return result;
    }

    const auto chain_id = ChainIdForNetwork(current_network);
    if (!chain_id) {
        result.error_message = "Unsupported Ethereum network";
        return result;
    }

    std::optional<std::string> gas_price_wei;
    if (gas_price_gwei.empty()) {
        auto gas_price_result = client->GetGasPrice();
        if (!gas_price_result.has_value()) {
            result.error_message = "Failed to estimate gas price";
            return result;
        }
        gas_price_wei =
            DecimalScaledToUint256(gas_price_result->propose_gas_price, 9);
    } else {
        gas_price_wei = DecimalScaledToUint256(gas_price_gwei, 9);
    }
    if (!gas_price_wei || *gas_price_wei == "0") {
        result.error_message = "Invalid gas price";
        return result;
    }

    const auto gas_cost = MultiplyUint256ByUint64(*gas_price_wei, gas_limit);
    if (!gas_cost) {
        result.error_message = "Gas cost exceeds the uint256 range";
        return result;
    }

    auto eth_balance = client->GetAddressBalance(from_address);
    if (!eth_balance.has_value()) {
        result.error_message = "Failed to retrieve ETH balance for gas";
        return result;
    }
    const auto normalized_eth_balance = NormalizeUint256Decimal(eth_balance->balance_wei);
    if (!normalized_eth_balance) {
        result.error_message = "Provider returned an invalid ETH balance";
        return result;
    }
    if (CompareUint256Decimal(*gas_cost, *normalized_eth_balance) > 0) {
        result.error_message = "Insufficient ETH to cover the token transfer gas fee";
        return result;
    }

    auto token_balance = client->GetTokenBalance(contract_address, from_address);
    if (!token_balance.has_value()) {
        result.error_message = "Failed to retrieve token balance";
        return result;
    }
    const auto normalized_token_balance = NormalizeUint256Decimal(*token_balance);
    if (!normalized_token_balance ||
        CompareUint256Decimal(*normalized_amount, *normalized_token_balance) > 0) {
        result.error_message = "Insufficient token balance";
        return result;
    }

    auto signed_tx = client->CreateERC20TransferTransaction(
        from_address, contract_address, to_address, *normalized_amount, *gas_price_wei, gas_limit,
        private_key_hex, *chain_id);
    if (!signed_tx.has_value()) {
        result.error_message = "Failed to create signed token transaction";
        return result;
    }

    auto tx_hash_result = client->BroadcastTransaction(signed_tx.value());
    if (!tx_hash_result.has_value()) {
        result.error_message = "Failed to broadcast token transaction to network";
        return result;
    }

    result.success = true;
    result.transaction_hash = tx_hash_result.value();
    result.total_cost_wei = *gas_cost;
    result.total_cost_eth = EthereumService::EthereumClient::WeiToEth(*gas_cost);
    return result;
}

std::string EthereumWallet::GetNetworkInfo() {
    return "Connected to Etherscan API - Network: " + current_network;
}

// ===== Litecoin Wallet Implementation =====

LitecoinWallet::LitecoinWallet(const std::string& network) : current_network(network) {
    // BlockCypher supports Litecoin with "ltc/main" network
    client = std::make_unique<BlockCypher::BlockCypherClient>(network);
}

void LitecoinWallet::SetApiToken(const std::string& token) {
    if (client) {
        client->SetApiToken(token);
    }
}

void LitecoinWallet::SetNetwork(const std::string& network) {
    current_network = network;
    if (client) {
        client->SetNetwork(network);
    }
}

LitecoinReceiveInfo LitecoinWallet::GetAddressInfo(const std::string& address) {
    LitecoinReceiveInfo info;
    info.address = address;
    info.confirmed_balance = 0;
    info.unconfirmed_balance = 0;
    info.transaction_count = 0;

    if (!client) {
        return info;
    }

    // Get balance information
    auto balance_result = client->GetAddressBalance(address);
    if (balance_result) {
        info.confirmed_balance = balance_result->balance;
        info.unconfirmed_balance = balance_result->unconfirmed_balance;
        info.transaction_count = balance_result->n_tx;
    }

    // Get recent transactions
    auto tx_result = client->GetAddressTransactions(address, 10);
    if (tx_result) {
        info.recent_transactions = tx_result.value();
    }

    return info;
}

uint64_t LitecoinWallet::GetBalance(const std::string& address) {
    if (!client) {
        return 0;
    }

    auto balance_result = client->GetAddressBalance(address);
    if (balance_result) {
        return balance_result->balance;
    }

    return 0;
}

std::vector<std::string> LitecoinWallet::GetTransactionHistory(const std::string& address,
                                                               uint32_t limit) {
    if (!client) {
        return {};
    }

    auto tx_result = client->GetAddressTransactions(address, limit);
    if (tx_result) {
        return tx_result.value();
    }

    return {};
}

LitecoinSendResult LitecoinWallet::SendFunds(
    const std::vector<std::string>& from_addresses, const std::string& to_address,
    uint64_t amount_litoshis, const std::map<std::string, std::vector<uint8_t>>& private_keys,
    uint64_t fee_litoshis) {
    LitecoinSendResult result;
    result.success = false;
    result.total_fees = 0;

    if (!client) {
        result.error_message = "BlockCypher client not initialized";
        return result;
    }

    // Validate addresses
    for (const auto& addr : from_addresses) {
        if (!client->IsValidAddress(addr)) {
            result.error_message = "Invalid source address: " + addr;
            return result;
        }
    }

    if (!client->IsValidAddress(to_address)) {
        result.error_message = "Invalid destination address: " + to_address;
        return result;
    }

    // Verify we have private keys for all input addresses
    for (const auto& addr : from_addresses) {
        if (private_keys.find(addr) == private_keys.end()) {
            result.error_message = "Missing private key for address: " + addr;
            return result;
        }
    }

    // Check balances
    uint64_t total_available = 0;
    for (const auto& addr : from_addresses) {
        auto balance_result = client->GetAddressBalance(addr);
        if (balance_result) {
            total_available += balance_result->balance;
        }
    }

    // Estimate fees if not provided
    if (fee_litoshis == 0) {
        auto fee_estimate = client->EstimateFees();
        if (fee_estimate) {
            // Rough estimate: base fee per KB for average transaction size (~250 bytes)
            fee_litoshis = (fee_estimate.value() * 250) / 1000;
        } else {
            fee_litoshis = 10000;  // Default 10k litoshis
        }
    }

    if (total_available < amount_litoshis + fee_litoshis) {
        result.error_message =
            "Insufficient funds. Available: " + std::to_string(total_available) +
            " litoshis, Required: " + std::to_string(amount_litoshis + fee_litoshis) + " litoshis";
        return result;
    }

    // Create transaction request
    BlockCypher::CreateTransactionRequest tx_request;
    tx_request.input_addresses = from_addresses;
    tx_request.outputs.emplace_back(to_address, amount_litoshis);
    tx_request.fees = fee_litoshis;

    // Create the transaction skeleton
    auto create_result = client->CreateTransaction(tx_request);
    if (!create_result) {
        result.error_message = "Failed to create transaction";
        return result;
    }

    if (!create_result->errors.empty()) {
        result.error_message = "Transaction creation error: " + create_result->errors;
        return result;
    }

    // Sign the transaction
    if (create_result->tosign.empty()) {
        result.error_message = "No hashes to sign in transaction";
        return result;
    }

    // Sign each hash
    create_result->signatures.clear();
    create_result->pubkeys.clear();

    for (size_t i = 0; i < create_result->tosign.size(); i++) {
        std::string tosign_hex = create_result->tosign[i];

        // Convert hex string to bytes
        std::array<uint8_t, 32> hash_bytes;
        for (size_t j = 0; j < 32; j++) {
            std::string byte_str = tosign_hex.substr(j * 2, 2);
            hash_bytes[j] = static_cast<uint8_t>(std::stoul(byte_str, nullptr, 16));
        }

        // Map the input to the correct source address. BlockCypher returns tosign hashes in input
        // order.
        std::string input_address = from_addresses[i % from_addresses.size()];

        auto key_it = private_keys.find(input_address);
        if (key_it == private_keys.end()) {
            result.error_message = "Missing private key for address: " + input_address;
            return result;
        }
        const auto& priv_key = key_it->second;

        // Sign the hash
        Crypto::ECDSASignature signature;
        if (!Crypto::GetSigner().Sign(priv_key, hash_bytes, signature)) {
            result.error_message = "Failed to sign transaction hash " + std::to_string(i);
            return result;
        }

        // Convert signature to hex string
        std::stringstream sig_hex;
        sig_hex << std::hex << std::setfill('0');
        for (uint8_t byte : signature.der_encoded) {
            sig_hex << std::setw(2) << static_cast<int>(byte);
        }
        create_result->signatures.push_back(sig_hex.str());

        // Extract public key from private key
        std::vector<uint8_t> public_key;
        if (!Crypto::GetSigner().DerivePublicKey(priv_key, public_key)) {
            result.error_message = "Failed to derive public key from private key";
            return result;
        }

        // Convert public key to hex string
        std::stringstream pubkey_hex;
        pubkey_hex << std::hex << std::setfill('0');
        for (uint8_t byte : public_key) {
            pubkey_hex << std::setw(2) << static_cast<int>(byte);
        }
        create_result->pubkeys.push_back(pubkey_hex.str());
    }

    // Send the signed transaction
    auto send_result = client->SendSignedTransaction(*create_result);
    if (!send_result) {
        result.error_message = "Failed to broadcast transaction";
        return result;
    }

    // Success!
    result.success = true;
    result.transaction_hash = send_result.value();
    result.total_fees = fee_litoshis;
    result.error_message = "Transaction signed and broadcast successfully";

    return result;
}

bool LitecoinWallet::ValidateAddress(const std::string& address) {
    if (!client) {
        return false;
    }
    return client->IsValidAddress(address);
}

uint64_t LitecoinWallet::EstimateTransactionFee() {
    if (!client) {
        return 10000;  // Default fallback
    }

    auto fee_estimate = client->EstimateFees();
    if (fee_estimate) {
        // Estimate for average transaction size (~250 bytes)
        return (fee_estimate.value() * 250) / 1000;
    }

    return 10000;  // Default fallback
}

uint64_t LitecoinWallet::ConvertLTCToLitoshis(double ltc_amount) {
    return static_cast<uint64_t>(std::round(ltc_amount * 100000000.0));
}

double LitecoinWallet::ConvertLitoshisToLTC(int64_t litoshis) {
    return static_cast<double>(litoshis) / 100000000.0;
}

std::string LitecoinWallet::GetNetworkInfo() {
    return "Connected to BlockCypher API - Network: " + current_network;
}

}  // namespace WalletAPI
