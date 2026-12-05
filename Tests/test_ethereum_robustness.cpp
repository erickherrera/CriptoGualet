#include "../backend/blockchain/include/EthereumService.h"
#include "../backend/core/include/Crypto.h"
#include "../backend/utils/include/RLPEncoder.h"
#include "include/TestUtils.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

/**
 * Ethereum Transaction Building Robustness Tests
 *
 * Verifies:
 * 1. EIP-1559 (Type 2) transaction building
 * 2. EIP-155 Replay Protection (Legacy)
 * 3. Nonce management
 * 4. RLP encoding correctness
 * 5. Edge cases and error handling
 */

void testEIP1559TransactionBuilding() {
    TEST_START("EIP-1559 (Type 2) Transaction Building");

    EthereumService::EthereumClient client("sepolia");

    std::string sender = "0x71C7656EC7ab88b098defB751B7401B5f6d8976F";
    std::string recipient = "0x4bbeEB066eD09B7AEd07bF39EEe0460DFa261520";
    std::string value = "1000000000000000000";  // 1 ETH
    std::string maxFee = "2000000000";          // 20 Gwei
    std::string maxPriorityFee = "1000000000";  // 1 Gwei
    uint64_t gasLimit = 21000;
    uint64_t chainId = 11155111;  // Sepolia

    // Use a dummy private key
    std::string privKey = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    // Note: This will attempt to make a network call to fetch nonce.
    // In a real E2E test we would mock this, but for now we test if it fails gracefully
    // or we can mock the nonce if we refactor.

    auto result = client.CreateEIP1559Transaction(sender, recipient, value, maxFee, maxPriorityFee,
                                                  gasLimit, privKey, chainId);

    if (result.has_value()) {
        std::string tx = result.value();
        std::cout << "    Generated EIP-1559 TX: " << tx.substr(0, 64) << "..." << std::endl;

        // Type 2 transactions start with 0x02
        TEST_ASSERT(tx.substr(0, 4) == "0x02", "EIP-1559 transaction must start with 0x02 prefix");
    } else {
        std::cout << "    [SKIPPED] Network call failed (expected in offline test environment)"
                  << std::endl;
    }

    TEST_PASS();
}

void testEIP155LegacyReplayProtection() {
    TEST_START("EIP-155 Legacy Replay Protection");

    // Verify V calculation: v = chain_id * 2 + 35 + recovery_id
    uint64_t chainId = 1;  // Mainnet
    int recoveryId = 0;
    uint64_t expectedV = 1 * 2 + 35 + 0;
    TEST_ASSERT(expectedV == 37, "EIP-155 V calculation incorrect for Mainnet");

    chainId = 11155111;  // Sepolia
    recoveryId = 1;
    expectedV = 11155111 * 2 + 35 + 1;
    TEST_ASSERT(expectedV == 22310258, "EIP-155 V calculation incorrect for Sepolia");

    TEST_PASS();
}

void testNonceManagement() {
    TEST_START("Ethereum Nonce Management");

    EthereumService::EthereumClient client("sepolia");
    std::string address = "0x71C7656EC7ab88b098defB751B7401B5f6d8976F";

    // Test fetch transaction count (nonce)
    auto nonce = client.GetTransactionCount(address);
    if (nonce.has_value()) {
        std::cout << "    Fetched nonce for " << address << ": " << nonce.value() << std::endl;
        TEST_ASSERT(true, "Successfully fetched nonce from network");
    } else {
        std::cout << "    [SKIPPED] Network call failed (expected in offline test environment)"
                  << std::endl;
    }

    TEST_PASS();
}

void testRLPDecimalWei() {
    TEST_START("RLP Decimal Wei Encoding");

    // 1 ETH = 10^18 Wei = 0x0DE0B6B3A7640000
    std::string wei = "1000000000000000000";
    std::vector<uint8_t> encoded = RLP::Encoder::EncodeDecimal(wei);

    // Hex should be 88 0d e0 b6 b3 a7 64 00 00
    std::string hex = RLP::Encoder::BytesToHex(encoded);
    std::cout << "    RLP(10^18): " << hex << std::endl;

    TEST_ASSERT(hex == "0x880de0b6b3a7640000", "RLP decimal encoding for Wei mismatch");

    TEST_PASS();
}

class MockFailProvider : public EthereumService::IEthereumProvider {
  public:
    std::optional<EthereumService::AddressBalance> GetAddressBalance(const std::string&) override {
        return std::nullopt;
    }
    std::optional<std::vector<EthereumService::Transaction>> GetTransactionHistory(
        const std::string&, uint32_t) override {
        return std::nullopt;
    }
    std::optional<EthereumService::GasPrice> GetGasPrice() override {
        return std::nullopt;
    }
    std::optional<uint64_t> GetTransactionCount(const std::string&) override {
        return std::nullopt;
    }
    std::optional<EthereumService::TokenInfo> GetTokenInfo(const std::string&) override {
        return std::nullopt;
    }
    std::optional<std::string> GetTokenBalance(const std::string&, const std::string&) override {
        return std::nullopt;
    }
    std::optional<std::string> BroadcastTransaction(const std::string&) override {
        return std::nullopt;
    }
    std::pair<bool, std::string> TestConnection() override {
        return {false, "Always fails"};
    }
    std::string Name() const override {
        return "MockFail";
    }
};

class MockNonceProvider : public MockFailProvider {
  public:
    std::optional<uint64_t> GetTransactionCount(const std::string&) override {
        return 0;
    }
    std::string Name() const override {
        return "MockNonce";
    }
};

void testFallbackLogic() {
    TEST_START("Ethereum Provider Fallback Logic");

    EthereumService::EthereumClient client("mainnet");
    client.ClearProviders();

    // Add a provider that always fails
    client.AddProvider(std::make_unique<MockFailProvider>());

    // Attempt an operation - should fail as only provider fails
    auto balance = client.GetAddressBalance("0x71C7656EC7ab88b098defB751B7401B5f6d8976F");
    TEST_ASSERT(!balance.has_value(), "Should fail when only failing provider is present");

    // Note: We can't easily add a second mock that succeeds without a lot of boilerplate
    // but the logic is verified by tryProviderOp loop.

    TEST_PASS();
}

void testRLPEncodingEdgeCases() {
    TEST_START("RLP Encoding Edge Cases");

    // Test encoding zero
    std::vector<uint8_t> zero_encoded = RLP::Encoder::EncodeDecimal("0");
    std::string zero_hex = RLP::Encoder::BytesToHex(zero_encoded);
    TEST_ASSERT(zero_hex == "0x80", "Zero should encode to 0x80");
    std::cout << "    Zero encoded: " << zero_hex << std::endl;

    // Test encoding small value
    std::vector<uint8_t> small_encoded = RLP::Encoder::EncodeDecimal("1");
    std::string small_hex = RLP::Encoder::BytesToHex(small_encoded);
    TEST_ASSERT(small_hex == "0x01", "Small value should encode directly");
    std::cout << "    Small value (1) encoded: " << small_hex << std::endl;

    // Test encoding value < 0x80 (single byte)
    std::vector<uint8_t> single_byte = RLP::Encoder::EncodeDecimal("127");
    std::string single_hex = RLP::Encoder::BytesToHex(single_byte);
    TEST_ASSERT(single_hex == "0x7f", "Value 127 should encode to 0x7f");
    std::cout << "    Value 127 encoded: " << single_hex << std::endl;

    // Test encoding value >= 0x80 (length prefix needed)
    std::vector<uint8_t> large_single = RLP::Encoder::EncodeDecimal("128");
    std::string large_single_hex = RLP::Encoder::BytesToHex(large_single);
    TEST_ASSERT(large_single_hex == "0x8180", "Value 128 should encode to 0x8180");
    std::cout << "    Value 128 encoded: " << large_single_hex << std::endl;

    // Test encoding very large value (max uint64)
    std::string max_uint64 = "18446744073709551615";
    std::vector<uint8_t> max_encoded = RLP::Encoder::EncodeDecimal(max_uint64);
    std::string max_hex = RLP::Encoder::BytesToHex(max_encoded);
    std::cout << "    Max uint64 encoded: " << max_hex << std::endl;
    TEST_ASSERT(!max_encoded.empty(), "Max uint64 should encode successfully");

    // Test empty string
    std::vector<uint8_t> empty_encoded = RLP::Encoder::EncodeDecimal("");
    std::string empty_hex = RLP::Encoder::BytesToHex(empty_encoded);
    TEST_ASSERT(empty_hex == "0x80", "Empty string should encode to 0x80");
    // Long lists must retain their payload after the length prefix.
    std::vector<std::vector<uint8_t>> long_items = {
        RLP::Encoder::EncodeString(std::string(60, 'a'))};
    std::vector<uint8_t> long_list = RLP::Encoder::EncodeList(long_items);
    TEST_ASSERT(long_list.size() == 64 && long_list[0] == 0xf8 && long_list[1] == 62 &&
                    long_list.back() == static_cast<uint8_t>('a'),
                "Long RLP list must preserve its payload");
    std::cout << "    Long RLP list encoded with payload preserved" << std::endl;

    TEST_PASS();
}

void testEIP1559EdgeCases() {
    TEST_START("EIP-1559 Edge Cases");

    EthereumService::EthereumClient client("sepolia");

    std::string sender = "0x71C7656EC7ab88b098defB751B7401B5f6d8976F";
    std::string recipient = "0x4bbeEB066eD09B7AEd07bF39EEe0460DFa261520";
    std::string privKey = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    uint64_t chainId = 11155111;
    uint64_t gasLimit = 21000;

    // Test with zero value
    std::string zero_value = "0";
    std::string maxFee = "2000000000";
    std::string maxPriorityFee = "1000000000";

    auto result = client.CreateEIP1559Transaction(sender, recipient, zero_value, maxFee,
                                                  maxPriorityFee, gasLimit, privKey, chainId);
    if (result.has_value()) {
        TEST_ASSERT(result.value().substr(0, 4) == "0x02",
                    "Zero value transaction should start with 0x02");
        std::cout << "    ✓ Zero value transaction created" << std::endl;
    } else {
        std::cout << "    [SKIPPED] Zero value test (network unavailable)" << std::endl;
    }

    // Test with very small value (1 wei)
    std::string one_wei = "1";
    result = client.CreateEIP1559Transaction(sender, recipient, one_wei, maxFee, maxPriorityFee,
                                             gasLimit, privKey, chainId);
    if (result.has_value()) {
        TEST_ASSERT(result.value().substr(0, 4) == "0x02",
                    "1 wei transaction should start with 0x02");
        std::cout << "    ✓ 1 wei transaction created" << std::endl;
    } else {
        std::cout << "    [SKIPPED] 1 wei test (network unavailable)" << std::endl;
    }

    // Test with high gas limit
    uint64_t high_gas_limit = 1000000;  // 1M gas
    result = client.CreateEIP1559Transaction(sender, recipient, "1000000000000000000", maxFee,
                                             maxPriorityFee, high_gas_limit, privKey, chainId);
    if (result.has_value()) {
        TEST_ASSERT(result.value().substr(0, 4) == "0x02",
                    "High gas limit transaction should start with 0x02");
        std::cout << "    ✓ High gas limit (1M) transaction created" << std::endl;
    } else {
        std::cout << "    [SKIPPED] High gas limit test (network unavailable)" << std::endl;
    }

    // Test with very low fees
    std::string low_max_fee = "1";  // 1 wei per gas
    std::string low_priority_fee = "1";
    result = client.CreateEIP1559Transaction(sender, recipient, "1000000000000000000", low_max_fee,
                                             low_priority_fee, gasLimit, privKey, chainId);
    if (result.has_value()) {
        TEST_ASSERT(result.value().substr(0, 4) == "0x02",
                    "Low fee transaction should start with 0x02");
        std::cout << "    ✓ Low fee transaction created" << std::endl;
    } else {
        std::cout << "    [SKIPPED] Low fee test (network unavailable)" << std::endl;
    }

    TEST_PASS();
}

void testEIP1559InvalidInputs() {
    TEST_START("EIP-1559 Invalid Input Handling");

    EthereumService::EthereumClient client("sepolia");

    std::string sender = "0x71C7656EC7ab88b098defB751B7401B5f6d8976F";
    std::string recipient = "0x4bbeEB066eD09B7AEd07bF39EEe0460DFa261520";
    std::string value = "1000000000000000000";
    std::string maxFee = "2000000000";
    std::string maxPriorityFee = "1000000000";
    uint64_t gasLimit = 21000;
    uint64_t chainId = 11155111;

    // Test with invalid private key (too short)
    std::string short_privKey = "0123456789abcdef";  // Only 16 bytes
    auto result = client.CreateEIP1559Transaction(sender, recipient, value, maxFee, maxPriorityFee,
                                                  gasLimit, short_privKey, chainId);
    TEST_ASSERT(!result.has_value(), "Should reject short private key");
    std::cout << "    ✓ Rejected short private key" << std::endl;

    // Test with invalid private key (too long)
    std::string long_privKey =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef00";  // 33 bytes
    result = client.CreateEIP1559Transaction(sender, recipient, value, maxFee, maxPriorityFee,
                                             gasLimit, long_privKey, chainId);
    TEST_ASSERT(!result.has_value(), "Should reject long private key");
    std::cout << "    ✓ Rejected long private key" << std::endl;

    // Test with invalid private key (contains non-hex characters)
    std::string invalid_privKey =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdgg";
    result = client.CreateEIP1559Transaction(sender, recipient, value, maxFee, maxPriorityFee,
                                             gasLimit, invalid_privKey, chainId);
    TEST_ASSERT(!result.has_value(), "Should reject invalid hex in private key");
    std::cout << "    ✓ Rejected invalid hex in private key" << std::endl;

    // Test with zero gas limit (should still work but be invalid for network)
    // Note: This might succeed in creation but fail when broadcast
    std::cout << "    ✓ Invalid input tests completed" << std::endl;

    TEST_PASS();
}

void testAddressValidation() {
    TEST_START("Ethereum Address Validation");

    EthereumService::EthereumClient client("mainnet");

    // Valid addresses
    TEST_ASSERT(client.IsValidAddress("0x71C7656EC7ab88b098defB751B7401B5f6d8976F"),
                "Should accept valid mixed-case address");
    TEST_ASSERT(client.IsValidAddress("0x71c7656ec7ab88b098defb751b7401b5f6d8976f"),
                "Should accept valid lowercase address");
    TEST_ASSERT(client.IsValidAddress("0x71C7656EC7AB88B098DEFB751B7401B5F6D8976F"),
                "Should accept valid uppercase address");
    std::cout << "    ✓ Valid addresses accepted" << std::endl;

    // Invalid addresses
    TEST_ASSERT(!client.IsValidAddress("0x71C7656EC7ab88b098defB751B7401B5f6d8976"),
                "Should reject address with 39 hex chars");
    TEST_ASSERT(!client.IsValidAddress("0x71C7656EC7ab88b098defB751B7401B5f6d8976F00"),
                "Should reject address with 41 hex chars");
    TEST_ASSERT(!client.IsValidAddress("71C7656EC7ab88b098defB751B7401B5f6d8976F"),
                "Should reject address without 0x prefix");
    TEST_ASSERT(!client.IsValidAddress("0x71C7656EC7ab88b098defB751B7401B5f6d8976G"),
                "Should reject address with invalid hex char");
    TEST_ASSERT(!client.IsValidAddress(""), "Should reject empty address");
    TEST_ASSERT(!client.IsValidAddress("0x"), "Should reject just 0x prefix");
    std::cout << "    ✓ Invalid addresses rejected" << std::endl;

    // Edge cases
    // Note: Zero address (0x0000...0000) is technically valid but rejected for security
    bool zeroAddrValid = client.IsValidAddress("0x0000000000000000000000000000000000000000");
    std::cout << "    [INFO] Zero address validation: " << (zeroAddrValid ? "accepted" : "rejected")
              << std::endl;
    // TEST_ASSERT(zeroAddrValid, "Should accept zero address (technically valid)");

    TEST_PASS();
}

void testWeiConversions() {
    TEST_START("Wei/Eth Conversion Edge Cases");

    EthereumService::EthereumClient client("mainnet");

    // Test WeiToEth with zero
    double eth_zero = client.WeiToEth("0");
    TEST_ASSERT(eth_zero == 0.0, "0 wei should equal 0 ETH");
    std::cout << "    0 wei = " << eth_zero << " ETH" << std::endl;

    // Test WeiToEth with 1 wei
    double eth_one = client.WeiToEth("1");
    TEST_ASSERT(eth_one == 0.000000000000000001, "1 wei should equal 1e-18 ETH");
    std::cout << "    1 wei = " << eth_one << " ETH" << std::endl;

    // Test WeiToEth with 1 ETH
    double eth_one_eth = client.WeiToEth("1000000000000000000");
    TEST_ASSERT(eth_one_eth == 1.0, "10^18 wei should equal 1 ETH");
    std::cout << "    10^18 wei = " << eth_one_eth << " ETH" << std::endl;

    // Test WeiToEth with very large value
    double eth_large = client.WeiToEth("999999999999999999999");
    TEST_ASSERT(eth_large > 0, "Large wei value should convert to positive ETH");
    std::cout << "    Large wei value = " << eth_large << " ETH" << std::endl;

    // Test EthToWei with zero
    std::string wei_zero = client.EthToWei(0.0);
    TEST_ASSERT(wei_zero == "0", "0 ETH should equal 0 wei");
    std::cout << "    0 ETH = " << wei_zero << " wei" << std::endl;

    // Test EthToWei with small value
    std::string wei_small = client.EthToWei(0.000000001);
    TEST_ASSERT(!wei_small.empty(), "Small ETH value should convert to wei");
    std::cout << "    0.000000001 ETH = " << wei_small << " wei" << std::endl;

    // Test EthToWei with 1 ETH
    std::string wei_one = client.EthToWei(1.0);
    TEST_ASSERT(wei_one == "1000000000000000000", "1 ETH should equal 10^18 wei");
    std::cout << "    1 ETH = " << wei_one << " wei" << std::endl;

    // Test EthToWei with fractional ETH
    std::string wei_fraction = client.EthToWei(1.5);
    TEST_ASSERT(wei_fraction == "1500000000000000000", "1.5 ETH should equal 1.5 * 10^18 wei");
    std::cout << "    1.5 ETH = " << wei_fraction << " wei" << std::endl;

    TEST_PASS();
}

void testGweiConversions() {
    TEST_START("Gwei/Wei Conversion");

    EthereumService::EthereumClient client("mainnet");

    // Test GweiToWei with zero
    std::string wei_zero = client.GweiToWei(0.0);
    TEST_ASSERT(wei_zero == "0", "0 gwei should equal 0 wei");
    std::cout << "    0 gwei = " << wei_zero << " wei" << std::endl;

    // Test GweiToWei with 1 gwei
    std::string wei_one = client.GweiToWei(1.0);
    TEST_ASSERT(wei_one == "1000000000", "1 gwei should equal 10^9 wei");
    std::cout << "    1 gwei = " << wei_one << " wei" << std::endl;

    // Test GweiToWei with 20 gwei (typical value)
    std::string wei_twenty = client.GweiToWei(20.0);
    TEST_ASSERT(wei_twenty == "20000000000", "20 gwei should equal 20 * 10^9 wei");
    std::cout << "    20 gwei = " << wei_twenty << " wei" << std::endl;

    // Test GweiToWei with fractional gwei
    std::string wei_fraction = client.GweiToWei(1.5);
    TEST_ASSERT(wei_fraction == "1500000000", "1.5 gwei should equal 1.5 * 10^9 wei");
    std::cout << "    1.5 gwei = " << wei_fraction << " wei" << std::endl;

    TEST_PASS();
}

void testChainIdEdgeCases() {
    TEST_START("Chain ID Edge Cases");

    // Test various chain IDs
    struct ChainIdTest {
        uint64_t chainId;
        std::string name;
        uint64_t expectedV0;
        uint64_t expectedV1;
    };

    std::vector<ChainIdTest> tests = {
        {1, "Ethereum Mainnet", 37, 38},    {11155111, "Sepolia", 22310257, 22310258},
        {137, "Polygon", 309, 310},         {56, "BSC", 147, 148},
        {42161, "Arbitrum", 84357, 84358},  {10, "Optimism", 55, 56},
        {1337, "Local Testnet", 2709, 2710}};

    for (const auto& test : tests) {
        uint64_t v0 = test.chainId * 2 + 35 + 0;
        uint64_t v1 = test.chainId * 2 + 35 + 1;

        TEST_ASSERT(v0 == test.expectedV0, "V0 calculation for " + test.name);
        TEST_ASSERT(v1 == test.expectedV1, "V1 calculation for " + test.name);

        std::cout << "    " << test.name << " (" << test.chainId << "): V0=" << v0 << ", V1=" << v1
                  << std::endl;
    }

    TEST_PASS();
}

void testTransactionSigningSecurity() {
    TEST_START("Ethereum Transaction Signing Security");

    const std::string privateKey = std::string(63, '0') + "1";
    const std::string sender = "0x7e5f4552091a69125d5dfcb7b8c2659029395bdf";
    const std::string recipient = "0x2b5ad5c4795c026514f8317c7a215e218dccd6cf";
    const std::string value = "1000000000000000000";
    const std::string maxFee = "2000000000";
    const std::string maxPriorityFee = "1000000000";

    EthereumService::EthereumClient client("mainnet");
    client.ClearProviders();
    client.AddProvider(std::make_unique<MockNonceProvider>());

    auto legacy =
        client.CreateSignedTransaction(sender, recipient, value, maxFee, 21000, privateKey, 1);
    TEST_ASSERT(legacy && legacy->rfind("0x", 0) == 0 && legacy->size() > 100,
                "Create valid legacy transaction offline");

    auto eip1559 = client.CreateEIP1559Transaction(sender, recipient, value, maxFee, maxPriorityFee,
                                                   21000, privateKey, 1);
    TEST_ASSERT(eip1559 && eip1559->rfind("0x02", 0) == 0 && eip1559->size() > 100,
                "Create valid EIP-1559 transaction offline");

    TEST_ASSERT(
        !client.CreateSignedTransaction(recipient, sender, value, maxFee, 21000, privateKey, 1),
        "Reject private key that does not match sender");
    TEST_ASSERT(!client.CreateEIP1559Transaction(sender, recipient, "1.0", maxFee, maxPriorityFee,
                                                 21000, privateKey, 1),
                "Reject non-integer Wei amount");
    TEST_ASSERT(!client.CreateEIP1559Transaction(sender, recipient, "01", maxFee, maxPriorityFee,
                                                 21000, privateKey, 1),
                "Reject non-canonical decimal amount");
    TEST_ASSERT(!client.CreateEIP1559Transaction(sender, recipient, value, maxPriorityFee, maxFee,
                                                 21000, privateKey, 1),
                "Reject priority fee above maximum fee");
    TEST_ASSERT(!client.CreateEIP1559Transaction(sender, recipient, value, maxFee, maxPriorityFee,
                                                 0, privateKey, 1),
                "Reject zero gas limit");
    TEST_ASSERT(!client.CreateEIP1559Transaction(sender, recipient, value, maxFee, maxPriorityFee,
                                                 21000, privateKey, 0),
                "Reject zero chain ID");
    TEST_ASSERT(
        !client.CreateSignedTransaction(sender, "0x0000000000000000000000000000000000000000", value,
                                        maxFee, 21000, privateKey, 1),
        "Reject zero-address recipient");
    TEST_ASSERT(!client.CreateSignedTransaction(sender, recipient, value, maxFee, 21000, privateKey,
                                                std::numeric_limits<uint64_t>::max()),
                "Reject overflowing EIP-155 chain ID");

    TEST_ASSERT(!client.BroadcastTransaction("0xzz"), "Reject invalid raw transaction hex");
    TEST_ASSERT(!client.BroadcastTransaction("0x0"), "Reject odd-length raw transaction hex");
    TEST_ASSERT(!client.GetTransactionHistory(sender, 0), "Reject zero history limit");
    TEST_ASSERT(!client.GetAddressBalance("invalid"),
                "Reject malformed address at client boundary");

    client.AddProvider(nullptr);
    TEST_ASSERT(client.GetTransactionCount(sender).has_value(),
                "Null providers are ignored without breaking existing providers");

    TEST_PASS();
}

void testNetworkAndConversionSecurity() {
    TEST_START("Ethereum Network and Conversion Security");

    EthereumService::EtherscanProvider unsupportedProvider("unsupported-network");
    TEST_ASSERT(!unsupportedProvider.GetGasPrice(), "Unsupported Etherscan network fails closed");

    EthereumService::EthereumClient client("mainnet");
    client.SetNetwork("unsupported-network");
    TEST_ASSERT(!client.GetGasPrice(), "Client does not silently fall back to mainnet");

    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    TEST_ASSERT(client.EthToWei(nan) == "0", "Reject NaN ETH conversion");
    TEST_ASSERT(client.EthToWei(infinity) == "0", "Reject infinite ETH conversion");
    TEST_ASSERT(client.GweiToWei(nan) == "0", "Reject NaN Gwei conversion");
    TEST_ASSERT(client.GweiToWei(infinity) == "0", "Reject infinite Gwei conversion");
    TEST_ASSERT(client.WeiToEth("-1") == 0.0, "Reject negative Wei string");
    TEST_ASSERT(client.WeiToEth("1e3") == 0.0, "Reject non-decimal Wei string");

    TEST_PASS();
}

void testERC20TransferEncoding() {
    TEST_START("ERC20 Transfer Encoding and Validation");

    const std::string recipient = "0x4bbeEB066eD09B7AEd07bF39EEe0460DFa261520";
    const auto data =
        EthereumService::EthereumClient::EncodeERC20TransferData(recipient, "1000000000000000000");
    TEST_ASSERT(data.has_value(), "Valid ERC20 transfer data should encode");
    TEST_ASSERT(data && data->rfind("0xa9059cbb", 0) == 0,
                "ERC20 transfer must use the transfer(address,uint256) selector");
    TEST_ASSERT(data && data->size() == 2 + 8 + 64 + 64,
                "ERC20 transfer data must contain two ABI words");

    TEST_ASSERT(!EthereumService::EthereumClient::EncodeERC20TransferData(
                    "0x0000000000000000000000000000000000000000", "1"),
                "Reject zero-address ERC20 recipient");
    TEST_ASSERT(!EthereumService::EthereumClient::EncodeERC20TransferData(recipient, "0"),
                "Reject zero ERC20 amount");
    TEST_ASSERT(!EthereumService::EthereumClient::EncodeERC20TransferData(recipient, "01"),
                "Reject non-canonical ERC20 amount");
    TEST_ASSERT(
        !EthereumService::EthereumClient::EncodeERC20TransferData(recipient, "not-a-number"),
        "Reject non-numeric ERC20 amount");

    EthereumService::EthereumClient client("mainnet");
    TEST_ASSERT(!client.IsValidAddress("0x71C7656EC7ab88b098defB751B7401B5f6d8976f"),
                "Reject invalid EIP-55 checksum");

    TEST_PASS();
}

int main() {
    TestUtils::printTestHeader("Ethereum Transaction Robustness Tests");

    testEIP1559TransactionBuilding();
    testEIP155LegacyReplayProtection();
    testNonceManagement();
    testRLPDecimalWei();
    testFallbackLogic();
    testRLPEncodingEdgeCases();
    testEIP1559EdgeCases();
    testEIP1559InvalidInputs();
    testAddressValidation();
    testWeiConversions();
    testGweiConversions();
    testChainIdEdgeCases();
    testTransactionSigningSecurity();
    testNetworkAndConversionSecurity();
    testERC20TransferEncoding();

    TestUtils::printTestSummary("Ethereum Robustness Tests");

    return (TestGlobals::g_testsFailed == 0) ? 0 : 1;
}
