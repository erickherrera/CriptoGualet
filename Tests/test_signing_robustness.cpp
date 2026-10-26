#include "../backend/blockchain/include/BitcoinProvider.h"
#include "../backend/blockchain/include/BlockCypher.h"
#include "../backend/core/include/Crypto.h"
#include "../backend/utils/include/RLPEncoder.h"
#include "TestUtils.h"
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <map>
#include <string>
#include <vector>

void testRLPDecimalEncoding() {
    TEST_START("RLP Decimal Encoding (Wei amounts)");

    // 1 ETH = 10^18 Wei = 1000000000000000000
    // In hex: 0x0de0b6b3a7640000 (8 bytes)
    // RLP short string: 0x80 + 8 = 0x88
    // Full RLP: 88 0d e0 b6 b3 a7 64 00 00
    std::string wei = "1000000000000000000";
    std::vector<uint8_t> encoded = RLP::Encoder::EncodeDecimal(wei);

    std::cout << "    Decimal: " << wei << std::endl;
    std::cout << "    Encoded: ";
    for (uint8_t b : encoded)
        std::cout << std::hex << std::setw(2) << std::setfill('0') << (int)b;
    std::cout << std::dec << std::endl;

    uint8_t expected[] = {0x88, 0x0d, 0xe0, 0xb6, 0xb3, 0xa7, 0x64, 0x00, 0x00};
    // 10^18 = 0x0DE0B6B3A7640000 (8 bytes)
    // RLP prefix = 0x80 + 8 = 0x88

    TEST_ASSERT(encoded.size() == 9, "RLP encoded size should be 9 bytes");
    for (size_t i = 0; i < 9; ++i) {
        TEST_ASSERT(encoded[i] == expected[i], "RLP byte mismatch at index " + std::to_string(i));
    }

    // Test zero
    std::vector<uint8_t> encodedZero = RLP::Encoder::EncodeDecimal("0");
    TEST_ASSERT(encodedZero.size() == 1 && encodedZero[0] == 0x80, "RLP zero should be 0x80");

    TEST_PASS();
}

void testBitcoinScriptGeneration() {
    TEST_START("Bitcoin P2PKH Script Generation");

    // Mainnet address: 1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa (Satoshi's address)
    // PKH: 62e907b15cbf27d5425399ebf6f0fb50ebb88f18
    std::string address = "1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa";
    std::vector<uint8_t> script;

    TEST_ASSERT(Crypto::CreateP2PKHScript(address, script), "Script generation should succeed");

    std::cout << "    Address: " << address << std::endl;
    std::cout << "    Script:  ";
    for (uint8_t b : script)
        std::cout << std::hex << std::setw(2) << std::setfill('0') << (int)b;
    std::cout << std::dec << std::endl;

    // Expected P2PKH: OP_DUP(76) OP_HASH160(a9) PUSH20(14) <20-byte-hash> OP_EQUALVERIFY(88)
    // OP_CHECKSIG(ac)
    TEST_ASSERT(script.size() == 25, "P2PKH script should be 25 bytes");
    TEST_ASSERT(script[0] == 0x76, "Script should start with OP_DUP");
    TEST_ASSERT(script[1] == 0xa9, "Script should have OP_HASH160");
    TEST_ASSERT(script[2] == 0x14, "Script should push 20 bytes");
    TEST_ASSERT(script[23] == 0x88, "Script should have OP_EQUALVERIFY");
    TEST_ASSERT(script[24] == 0xac, "Script should end with OP_CHECKSIG");

    TEST_PASS();
}

void testBitcoinMultiKeySigning() {
    TEST_START("Bitcoin Multi-Key Signing Mapping");

    // We can't easily mock the BlockCypher API here without a lot of boilerplate,
    // but we can test the logic that maps hashes to keys.

    std::vector<std::string> from_addresses = {"addr1", "addr2"};
    std::map<std::string, std::vector<uint8_t>> private_keys;
    private_keys["addr1"] = std::vector<uint8_t>(32, 1);
    private_keys["addr2"] = std::vector<uint8_t>(32, 2);

    BlockCypher::CreateTransactionResponse create_result;
    create_result.tosign = {"hash1", "hash2"};  // Simulation of 2 inputs

    // This mimics the loop in WalletAPI.cpp
    std::vector<std::vector<uint8_t>> used_keys;
    for (size_t i = 0; i < create_result.tosign.size(); i++) {
        std::string input_address = from_addresses[i % from_addresses.size()];
        auto it = private_keys.find(input_address);
        TEST_ASSERT(it != private_keys.end(), "Key must be found for input address");
        used_keys.push_back(it->second);
    }

    TEST_ASSERT(used_keys.size() == 2, "Should have 2 keys used");
    TEST_ASSERT(used_keys[0][0] == 1, "First input should use addr1 key");
    TEST_ASSERT(used_keys[1][0] == 2, "Second input should use addr2 key");

    TEST_PASS();
}

void testBlockchainApiSecurityValidation() {
    TEST_START("Blockchain API Security Validation");

    BlockCypher::BlockCypherClient client("btc/test3");
    const std::string address = "mjSk1Ny9spzU2fouzYgLqGUD8U41iR35QN";

    TEST_ASSERT(client.IsValidAddress(address), "Valid testnet address should be accepted");
    TEST_ASSERT(!client.IsValidAddress("1A1zP1eP5QGefi2DMPTfTL5SLmv7DivfNa"),
                "Mainnet address must be rejected on testnet");
    TEST_ASSERT(!client.GetAddressBalance("invalid_address"), "Reject malformed address input");
    TEST_ASSERT(!client.GetAddressTransactions(address, 0), "Reject zero history limit");
    TEST_ASSERT(!client.GetAddressTransactions(address, 1001), "Reject excessive history limit");
    TEST_ASSERT(!client.GetTransaction(std::string(64, 'z')), "Reject non-hex transaction hash");

    BlockCypher::CreateTransactionRequest request;
    request.input_addresses = {address};
    request.outputs.emplace_back(address, 0);
    TEST_ASSERT(!client.CreateTransaction(request), "Reject zero-value transaction output");

    BlockCypher::CreateTransactionResponse signedTx;
    signedTx.tosign = {std::string(64, 'a')};
    signedTx.signatures = {std::string(128, 'b')};
    signedTx.pubkeys = {std::string(66, 'c')};
    TEST_ASSERT(!client.SendSignedTransaction(signedTx),
                "Reject signed transaction without original tx envelope");
    signedTx.raw_tx_json = "{}";
    signedTx.signatures.clear();
    TEST_ASSERT(!client.SendSignedTransaction(signedTx),
                "Reject mismatched signature and signing-hash counts");

    TEST_ASSERT(!client.SendRawTransaction("xyz"), "Reject non-hex raw transaction");
    TEST_ASSERT(!client.SendRawTransaction("0"), "Reject odd-length raw transaction");

    client.SetNetwork("btc/main;unexpected");
    TEST_ASSERT(!client.EstimateFees(), "Reject unsupported BlockCypher network");
    TEST_ASSERT(!client.IsValidAddress(address), "Address validation fails closed on bad network");

    BitcoinProviders::ProviderConfig config;
    TEST_ASSERT(!config.allowInsecureHttp, "Insecure RPC HTTP must be disabled by default");
    config.type = BitcoinProviders::ProviderType::BitcoinRpc;
    config.rpcUrl = "file:///etc/passwd";
    config.allowInsecureHttp = true;
    TEST_ASSERT(!BitcoinProviders::CreateProvider(config), "Reject non-HTTP RPC schemes");
    config.rpcUrl = "http://localhost:8332";
    config.allowInsecureHttp = false;
    TEST_ASSERT(!BitcoinProviders::CreateProvider(config), "Reject insecure RPC HTTP by default");
    config.rpcUrl = "https://user:password@localhost:8332";
    TEST_ASSERT(!BitcoinProviders::CreateProvider(config),
                "Reject credentials embedded in RPC URL");
    config.rpcUrl = "http://localhost:8332";
    config.allowInsecureHttp = true;
    TEST_ASSERT(BitcoinProviders::CreateProvider(config) != nullptr,
                "Allow local RPC HTTP only with explicit opt-in");

    TEST_PASS();
}

int main() {
    TestUtils::printTestHeader("Transaction Signing Robustness Tests");

    testRLPDecimalEncoding();
    testBitcoinScriptGeneration();
    testBitcoinMultiKeySigning();
    testBlockchainApiSecurityValidation();

    TestUtils::printTestSummary("Signing Robustness");
    TestUtils::waitForUser();

    return (TestGlobals::g_testsFailed == 0) ? 0 : 1;
}
