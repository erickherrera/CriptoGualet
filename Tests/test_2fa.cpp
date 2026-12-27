#include "../backend/core/include/Auth.h"
#include "../backend/core/include/Crypto.h"
#include "../backend/database/include/Database/DatabaseManager.h"
#include "../backend/repository/include/Repository/UserRepository.h"
#include "../backend/utils/include/QRGenerator.h"
#include "TestUtils.h"
#include <cassert>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <optional>
#include <thread>

extern "C" {
#ifdef SQLCIPHER_AVAILABLE
#include <sqlcipher/sqlite3.h>
#else
#include <sqlite3.h>
#endif
}

/**
 * 2FA (Two-Factor Authentication) Test Suite - TOTP Version
 *
 * Tests the complete TOTP-based 2FA flow including:
 * - TOTP secret generation
 * - TOTP code verification (valid, invalid)
 * - Enable/Disable 2FA with authenticator app
 * - Login with 2FA enabled (TOTP_REQUIRED response)
 * - Backup codes for recovery
 * - Edge cases and error handling
 *
 * NOTE: Tests run against the real wallet.db used by Auth.cpp
 */

namespace {
std::string getTestDbPath() {
    return TestUtils::getWritableTestPath("test_2fa_wallet.db");
}

void cleanupTestDatabase() {
    try {
        std::string dbPath = getTestDbPath();
        if (std::filesystem::exists(dbPath)) {
            std::filesystem::remove(dbPath);
        }
        std::string walPath = dbPath + "-wal";
        std::string shmPath = dbPath + "-shm";
        if (std::filesystem::exists(walPath)) {
            std::filesystem::remove(walPath);
        }
        if (std::filesystem::exists(shmPath)) {
            std::filesystem::remove(shmPath);
        }
    } catch (const std::exception& e) {
        std::cerr << "Warning: Could not clean up database files: " << e.what() << std::endl;
    }
}

void cleanupProductionDatabase() {
    try {
        std::string prodDbPath;
#ifdef _WIN32
        const char* localAppData = std::getenv("LOCALAPPDATA");
        if (localAppData) {
            prodDbPath = std::string(localAppData) + "\\CriptoGualet\\criptogualet.db";
        }
#endif
        if (!prodDbPath.empty() && std::filesystem::exists(prodDbPath)) {
            std::filesystem::remove(prodDbPath);
            std::string walPath = prodDbPath + "-wal";
            std::string shmPath = prodDbPath + "-shm";
            if (std::filesystem::exists(walPath))
                std::filesystem::remove(walPath);
            if (std::filesystem::exists(shmPath))
                std::filesystem::remove(shmPath);
        }
    } catch (const std::exception& e) {
        std::cerr << "Warning: Could not clean up prod database: " << e.what() << std::endl;
    }
}

void logTestResult(const std::string& testName, bool passed) {
    std::cout << "[" << (passed ? "PASS" : "FAIL") << "] " << testName << std::endl;
    if (!passed) {
        std::cerr << "FAILED: " << testName << std::endl;
    }
}
}  // namespace

class TwoFactorAuthTests {
  private:
    Database::DatabaseManager* dbManager;
    std::unique_ptr<Repository::UserRepository> userRepo;

  public:
    bool initialize() {
        std::cout << "\n=== Initializing TOTP 2FA Tests ===" << std::endl;

        try {
            std::string dbPath = getTestDbPath();

            // Override Auth database path and key for testing
            // Use a consistent test key so tests work across platforms
            const char* testKey = "TestKey12345678901234567890123456789012";  // 34 chars
#ifdef _WIN32
            _putenv_s("WALLET_DB_PATH", dbPath.c_str());
            _putenv_s("WALLET_DB_KEY", testKey);
#else
            setenv("WALLET_DB_PATH", dbPath.c_str(), 1);
            setenv("WALLET_DB_KEY", testKey, 1);
#endif

            cleanupTestDatabase();
            // cleanupProductionDatabase(); // Disabled for safety when running from installed app

            // Reset Auth state to allow fresh initialization with new database path
            Auth::ShutdownAuthDatabase();

            bool authInit = Auth::InitializeAuthDatabase();
            if (!authInit) {
                std::cerr << "Failed to initialize Auth database" << std::endl;
                return false;
            }

            Auth::ClearRateLimit("totp:2fa_totp_user1");
            Auth::ClearRateLimit("totp:2fa_totp_user2");
            Auth::ClearRateLimit("totp:2fa_totp_user3");
            Auth::ClearRateLimit("totp:2fa_totp_user4");
            Auth::ClearRateLimit("totp:2fa_totp_user5");
            Auth::ClearRateLimit("totp:2fa_totp_user6");
            Auth::ClearRateLimit("reg:2fa_totp_user1");
            Auth::ClearRateLimit("reg:2fa_totp_user2");
            Auth::ClearRateLimit("reg:2fa_totp_user3");
            Auth::ClearRateLimit("reg:2fa_totp_user4");
            Auth::ClearRateLimit("reg:2fa_totp_user5");
            Auth::ClearRateLimit("reg:2fa_totp_user6");
            Auth::ClearRateLimit("reg:2fa_totp_user7");
            Auth::ClearRateLimit("backup:2fa_totp_user6");
            Auth::ClearRateLimit("2fa_totp_user1");
            Auth::ClearRateLimit("2fa_totp_user2");
            Auth::ClearRateLimit("2fa_totp_user3");
            Auth::ClearRateLimit("2fa_totp_user4");
            Auth::ClearRateLimit("2fa_totp_user5");
            Auth::ClearRateLimit("2fa_totp_user6");
            Auth::ClearRateLimit("2fa_totp_user7");
            Auth::ClearRateLimit("2fa_totp_user8");
            Auth::ClearRateLimit("reg:2fa_totp_user8");
            Auth::ClearRateLimit("totp:2fa_totp_user8");
            Auth::ClearRateLimit("reauth:2fa_totp_user1");
            Auth::ClearRateLimit("reauth:2fa_totp_user2");
            Auth::ClearRateLimit("reauth:2fa_totp_user3");
            Auth::ClearRateLimit("reauth:2fa_totp_user4");
            Auth::ClearRateLimit("reauth:2fa_totp_user5");
            Auth::ClearRateLimit("reauth:2fa_totp_user6");
            Auth::ClearRateLimit("reauth:2fa_totp_user7");
            Auth::ClearRateLimit("reauth:2fa_totp_user8");

            dbManager = &Database::DatabaseManager::getInstance();
            userRepo = std::make_unique<Repository::UserRepository>(*dbManager);

            std::cout << "Initialization successful" << std::endl;
            return true;
        } catch (const std::exception& e) {
            std::cerr << "Initialization failed: " << e.what() << std::endl;
            return false;
        }
    }

    void cleanup() {
        std::cout << "\n=== Cleaning up test environment ===" << std::endl;
        userRepo.reset();
        if (dbManager) {
            dbManager->close();
            dbManager = nullptr;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        cleanupTestDatabase();
    }

    bool testTOTPGeneration() {
        std::cout << "\n=== Test 1: TOTP Secret Generation ===" << std::endl;

        bool allPassed = true;

        // Test generating TOTP secret
        {
            std::vector<uint8_t> secret;
            bool generated = Crypto::GenerateTOTPSecret(secret);
            bool passed = generated && secret.size() == 20;  // 160 bits
            logTestResult("Generate 160-bit TOTP secret", passed);
            allPassed &= passed;
        }

        // Test Base32 encoding
        {
            std::vector<uint8_t> testData = {0x48, 0x65, 0x6C, 0x6C, 0x6F};  // "Hello"
            std::string encoded = Crypto::Base32Encode(testData);
            bool passed = !encoded.empty() && encoded == "JBSWY3DP";
            logTestResult("Base32 encoding", passed);
            allPassed &= passed;
        }

        // Test Base32 decoding
        {
            std::vector<uint8_t> decoded = Crypto::Base32Decode("JBSWY3DP");
            bool passed = decoded.size() == 5 && decoded[0] == 0x48 && decoded[1] == 0x65;
            logTestResult("Base32 decoding", passed);
            allPassed &= passed;
        }

        // Test TOTP URI generation
        {
            std::string uri = Crypto::GenerateTOTPUri("JBSWY3DP", "testuser", "CriptoGualet");
            bool passed = uri.find("otpauth://totp/") != std::string::npos &&
                          uri.find("secret=JBSWY3DP") != std::string::npos &&
                          uri.find("issuer=CriptoGualet") != std::string::npos;
            logTestResult("TOTP URI generation", passed);
            allPassed &= passed;
        }

        // Test TOTP URI percent-encoding for special characters
        {
            std::string uri =
                Crypto::GenerateTOTPUri("JBSWY3DP", "alice+test@example.com", "Cripto Gualet");
            bool passed =
                uri.find("otpauth://totp/Cripto%20Gualet:alice%2Btest%40example.com?") == 0 &&
                uri.find("issuer=Cripto%20Gualet") != std::string::npos;
            logTestResult("TOTP URI URL-encodes account and issuer", passed);
            allPassed &= passed;
        }

        // Test QR code generation polarity (0 = black module, 255 = white module)
        {
            std::string uri = Crypto::GenerateTOTPUri("JBSWY3DP", "testuser", "CriptoGualet");
            QR::QRData qrData;
            bool generated = QR::GenerateQRCode(uri, qrData);
            // Standard QR top-left 7x7 finder pattern has:
            // (0,0) = dark, (1,1) = light, (2,2) = dark
            bool passed = generated && qrData.width >= 21 && qrData.height == qrData.width &&
                          qrData.data.size() == static_cast<size_t>(qrData.width) *
                                                    static_cast<size_t>(qrData.height) &&
                          qrData.data[0] < 128 &&
                          qrData.data[static_cast<size_t>(qrData.width) + 1] >= 128 &&
                          qrData.data[static_cast<size_t>(2) * qrData.width + 2] < 128;
            logTestResult("QR code finder pattern uses dark=0, light=255 polarity", passed);
            allPassed &= passed;
        }

        return allPassed;
    }

    bool testTOTPVerification() {
        std::cout << "\n=== Test 2: TOTP Code Verification ===" << std::endl;

        bool allPassed = true;

        std::vector<uint8_t> secret;
        Crypto::GenerateTOTPSecret(secret);
        std::string secretBase32 = Crypto::Base32Encode(secret);

        {
            std::string code = Crypto::GenerateTOTP(secret);
            bool passed = code.length() == 6;
            logTestResult("Generate 6-digit TOTP code", passed);
            allPassed &= passed;
        }

        {
            std::string code = Crypto::GenerateTOTP(secret);
            bool verified = Crypto::VerifyTOTP(secret, code);
            logTestResult("Verify valid TOTP code", verified);
            allPassed &= verified;
        }

        {
            uint64_t now = static_cast<uint64_t>(std::time(nullptr));
            uint64_t futureTime = now + 30;
            std::string futureCode = Crypto::GenerateTOTP(secret, futureTime);
            bool verified = Crypto::VerifyTOTP(secret, futureCode, 2);
            logTestResult("Verify TOTP code with time window", verified);
            allPassed &= verified;
        }

        {
            bool rejected = !Crypto::VerifyTOTP(secret, "000000");
            logTestResult("Reject invalid TOTP code", rejected);
            allPassed &= rejected;
        }

        return allPassed;
    }

    bool testInitiateTwoFactorSetup() {
        std::cout << "\n=== Test 3: Initiate 2FA Setup ===" << std::endl;

        bool allPassed = true;

        // Register a user first
        std::string testUsername = "2fa_totp_user1";
        std::string testPassword = "TestP@ssw0rd1!";
        std::vector<std::string> mnemonic;

        Auth::AuthResponse registerResponse =
            Auth::RegisterUserWithMnemonic(testUsername, testPassword, mnemonic);

        {
            bool passed = (registerResponse.result == Auth::AuthResult::SUCCESS);
            logTestResult("Register user for 2FA test", passed);
            allPassed &= passed;
            if (!passed)
                return false;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // Test initiating 2FA setup
        {
            Auth::TwoFactorSetupData setupData =
                Auth::InitiateTwoFactorSetup(testUsername, testPassword);
            bool passed = setupData.success && !setupData.secretBase32.empty() &&
                          !setupData.otpauthUri.empty();
            if (!passed) {
                std::cerr << "Setup failed: " << setupData.errorMessage << std::endl;
            }
            logTestResult("Initiate 2FA setup", passed);
            allPassed &= passed;
        }

        // Test with wrong password
        {
            Auth::TwoFactorSetupData setupData =
                Auth::InitiateTwoFactorSetup(testUsername, "WrongPassword!");
            bool passed = !setupData.success;
            logTestResult("Reject setup with wrong password", passed);
            allPassed &= passed;
        }

        // Test with non-existent user
        {
            Auth::TwoFactorSetupData setupData =
                Auth::InitiateTwoFactorSetup("nonexistent_user", testPassword);
            bool passed = !setupData.success;
            logTestResult("Reject setup for non-existent user", passed);
            allPassed &= passed;
        }

        return allPassed;
    }

    bool testConfirmTwoFactorSetup() {
        std::cout << "\n=== Test 4: Confirm 2FA Setup ===" << std::endl;

        bool allPassed = true;

        // Register a user
        std::string testUsername = "2fa_totp_user2";
        std::string testPassword = "TestP@ssw0rd2!";
        std::vector<std::string> mnemonic;

        Auth::RegisterUserWithMnemonic(testUsername, testPassword, mnemonic);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // Initiate setup to get secret
        Auth::TwoFactorSetupData setupData =
            Auth::InitiateTwoFactorSetup(testUsername, testPassword);

        if (!setupData.success) {
            std::cerr << "Could not initiate setup for confirm test" << std::endl;
            return false;
        }

        // Decode the secret
        std::vector<uint8_t> secret = Crypto::Base32Decode(setupData.secretBase32);

        // Generate valid TOTP code
        std::string validCode = Crypto::GenerateTOTP(secret);

        // Test confirming with valid code
        {
            Auth::AuthResponse confirmResponse =
                Auth::ConfirmTwoFactorSetup(testUsername, validCode);
            bool passed = confirmResponse.success();
            if (!passed) {
                std::cerr << "Confirm failed: " << confirmResponse.message << std::endl;
            }
            logTestResult("Confirm 2FA setup with valid code", passed);
            allPassed &= passed;
        }

        // Verify 2FA is now enabled
        {
            bool enabled = Auth::IsTwoFactorEnabled(testUsername);
            logTestResult("2FA is enabled after confirmation", enabled);
            allPassed &= enabled;
        }

        // Test confirming with invalid code (for another user)
        {
            std::string testUsername3 = "2fa_totp_user3";
            std::vector<std::string> mnemonic3;
            Auth::RegisterUserWithMnemonic(testUsername3, testPassword, mnemonic3);
            Auth::InitiateTwoFactorSetup(testUsername3, testPassword);

            Auth::AuthResponse confirmResponse =
                Auth::ConfirmTwoFactorSetup(testUsername3, "000000");
            bool passed = !confirmResponse.success();
            logTestResult("Reject invalid confirmation code", passed);
            allPassed &= passed;
        }

        return allPassed;
    }

    bool testLoginWithTwoFactor() {
        std::cout << "\n=== Test 5: Login with 2FA Enabled ===" << std::endl;

        bool allPassed = true;

        // Register and enable 2FA for a user
        std::string testUsername = "2fa_totp_user4";
        std::string testPassword = "TestP@ssw0rd4!";
        std::vector<std::string> mnemonic;

        Auth::RegisterUserWithMnemonic(testUsername, testPassword, mnemonic);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // Enable 2FA
        Auth::TwoFactorSetupData setupData =
            Auth::InitiateTwoFactorSetup(testUsername, testPassword);
        std::vector<uint8_t> secret = Crypto::Base32Decode(setupData.secretBase32);
        std::string validCode = Crypto::GenerateTOTP(secret);
        Auth::ConfirmTwoFactorSetup(testUsername, validCode);

        // Test login - should require TOTP and return a pre-auth token
        Auth::AuthResponse loginResponse;
        {
            loginResponse = Auth::LoginUser(testUsername, testPassword);
            bool passed = loginResponse.result == Auth::AuthResult::TWO_FACTOR_REQUIRED &&
                          !loginResponse.preAuthToken.empty() &&
                          loginResponse.message.find("TOTP_REQUIRED") != std::string::npos;
            logTestResult("Login requires TOTP and issues pre-auth token", passed);
            allPassed &= passed;
        }

        // A code without the pre-auth token must be rejected
        {
            std::string currentCode = Crypto::GenerateTOTP(secret);
            Auth::AuthResponse verifyResponse =
                Auth::VerifyTwoFactorCode(testUsername, currentCode, "");
            bool passed = !verifyResponse.success() &&
                          verifyResponse.result == Auth::AuthResult::TWO_FACTOR_REQUIRED;
            logTestResult("Reject TOTP without pre-auth token", passed);
            allPassed &= passed;
        }

        // Test TOTP verification with the token
        {
            std::string currentCode = Crypto::GenerateTOTP(secret);
            Auth::AuthResponse verifyResponse =
                Auth::VerifyTwoFactorCode(testUsername, currentCode, loginResponse.preAuthToken);
            bool passed = verifyResponse.success();
            logTestResult("Verify TOTP code for login", passed);
            allPassed &= passed;
        }

        // The token is single-use
        {
            std::string currentCode = Crypto::GenerateTOTP(secret);
            Auth::AuthResponse verifyResponse =
                Auth::VerifyTwoFactorCode(testUsername, currentCode, loginResponse.preAuthToken);
            bool passed = !verifyResponse.success();
            logTestResult("Reject reused pre-auth token", passed);
            allPassed &= passed;
        }

        // Test with invalid TOTP using a fresh token so the existing token is not
        // consumed by a failed attempt.
        {
            Auth::AuthResponse freshLogin = Auth::LoginUser(testUsername, testPassword);
            Auth::AuthResponse verifyResponse =
                Auth::VerifyTwoFactorCode(testUsername, "000000", freshLogin.preAuthToken);
            bool passed = !verifyResponse.success();
            logTestResult("Reject invalid TOTP for login", passed);
            allPassed &= passed;
        }

        return allPassed;
    }

    bool testDisableTwoFactor() {
        std::cout << "\n=== Test 6: Disable 2FA ===" << std::endl;

        bool allPassed = true;

        // Register and enable 2FA
        std::string testUsername = "2fa_totp_user5";
        std::string testPassword = "TestP@ssw0rd5!";
        std::vector<std::string> mnemonic;

        Auth::RegisterUserWithMnemonic(testUsername, testPassword, mnemonic);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        Auth::TwoFactorSetupData setupData =
            Auth::InitiateTwoFactorSetup(testUsername, testPassword);
        std::vector<uint8_t> secret = Crypto::Base32Decode(setupData.secretBase32);
        std::string validCode = Crypto::GenerateTOTP(secret);
        Auth::ConfirmTwoFactorSetup(testUsername, validCode);

        // Verify 2FA is enabled
        {
            bool enabled = Auth::IsTwoFactorEnabled(testUsername);
            bool passed = enabled;
            logTestResult("2FA is enabled before disable test", passed);
            allPassed &= passed;
        }

        // Test disabling with wrong password
        {
            std::string currentCode = Crypto::GenerateTOTP(secret);
            Auth::AuthResponse response =
                Auth::DisableTwoFactor(testUsername, "WrongPassword!", currentCode);
            bool passed = !response.success();
            logTestResult("Reject disable with wrong password", passed);
            allPassed &= passed;
        }

        // Test disabling with wrong TOTP
        {
            Auth::AuthResponse response =
                Auth::DisableTwoFactor(testUsername, testPassword, "000000");
            bool passed = !response.success();
            logTestResult("Reject disable with wrong TOTP", passed);
            allPassed &= passed;
        }

        // Test disabling with correct credentials
        {
            std::string currentCode = Crypto::GenerateTOTP(secret);
            Auth::AuthResponse response =
                Auth::DisableTwoFactor(testUsername, testPassword, currentCode);
            bool passed = response.success();
            if (!passed) {
                std::cerr << "Disable failed: " << response.message << std::endl;
            }
            logTestResult("Disable 2FA with correct credentials", passed);
            allPassed &= passed;
        }

        // Verify 2FA is disabled
        {
            bool disabled = !Auth::IsTwoFactorEnabled(testUsername);
            logTestResult("2FA is disabled after disable call", disabled);
            allPassed &= disabled;
        }

        return allPassed;
    }

    bool testBackupCodes() {
        std::cout << "\n=== Test 7: Backup Codes ===" << std::endl;

        bool allPassed = true;

        // Register and enable 2FA
        std::string testUsername = "2fa_totp_user6";
        std::string testPassword = "TestP@ssw0rd6!";
        std::vector<std::string> mnemonic;

        Auth::RegisterUserWithMnemonic(testUsername, testPassword, mnemonic);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        Auth::TwoFactorSetupData setupData =
            Auth::InitiateTwoFactorSetup(testUsername, testPassword);
        std::vector<uint8_t> secret = Crypto::Base32Decode(setupData.secretBase32);
        std::string validCode = Crypto::GenerateTOTP(secret);

        std::vector<std::string> backupCodes;
        Auth::AuthResponse confirmResponse =
            Auth::ConfirmTwoFactorSetup(testUsername, validCode, &backupCodes);

        {
            bool passed = confirmResponse.success() && backupCodes.size() == 8;
            for (const auto& backupCode : backupCodes) {
                passed = passed && backupCode.size() == 32;
            }
            logTestResult("Confirm returns 8 backup codes with 128-bit entropy", passed);
            allPassed &= passed;
            if (!passed) {
                std::cerr << "Backup code generation error: " << confirmResponse.message
                          << std::endl;
                return allPassed;
            }
        }

        // Verify only hashes are stored, not the plaintext codes
        {
            std::string storedCodes;
            bool found = false;
            auto& dbManager = Database::DatabaseManager::getInstance();
            auto dbResult = dbManager.executeQuery(
                "SELECT backup_codes FROM users WHERE username = ?", {testUsername},
                [&](sqlite3* db) {
                    sqlite3_stmt* stmt = nullptr;
                    const char* tail = nullptr;
                    if (sqlite3_prepare_v2(db, "SELECT backup_codes FROM users WHERE username = ?",
                                           -1, &stmt, &tail) == SQLITE_OK) {
                        sqlite3_bind_text(stmt, 1, testUsername.c_str(), -1, SQLITE_STATIC);
                        if (sqlite3_step(stmt) == SQLITE_ROW) {
                            found = true;
                            const unsigned char* ptr = sqlite3_column_text(stmt, 0);
                            storedCodes = ptr ? reinterpret_cast<const char*>(ptr) : "";
                        }
                        sqlite3_finalize(stmt);
                    }
                });

            bool passed = dbResult.success && found && storedCodes.size() == 8 * 64 + 7 &&
                          storedCodes.find(backupCodes[0]) == std::string::npos;
            logTestResult("Backup codes are stored as hashes only", passed);
            allPassed &= passed;
        }

        // A backup code must not work without the password
        {
            Auth::AuthResponse response =
                Auth::UseBackupCode(testUsername, "WrongPassword!", backupCodes[0]);
            bool passed = !response.success() && Auth::IsTwoFactorEnabled(testUsername);
            logTestResult("Reject backup code with wrong password", passed);
            allPassed &= passed;
        }

        // Test using a backup code with the correct password
        std::string backupCode = backupCodes[0];
        {
            Auth::AuthResponse response =
                Auth::UseBackupCode(testUsername, testPassword, backupCode);
            bool passed = response.success();
            if (!passed) {
                std::cerr << "Backup code failed: " << response.message << std::endl;
            }
            logTestResult("Use valid backup code to disable 2FA", passed);
            allPassed &= passed;
        }

        // Verify 2FA is disabled
        {
            bool disabled = !Auth::IsTwoFactorEnabled(testUsername);
            logTestResult("2FA is disabled after using backup code", disabled);
            allPassed &= disabled;
        }

        // Test using same backup code again (should fail)
        {
            Auth::AuthResponse response =
                Auth::UseBackupCode(testUsername, testPassword, backupCode);
            bool passed = !response.success();
            logTestResult("Reject reused backup code", passed);
            allPassed &= passed;
        }

        return allPassed;
    }

    bool testRevealSeedRequiresTwoFactor() {
        std::cout << "\n=== Test 8: Seed Reveal Requires 2FA ===" << std::endl;

        bool allPassed = true;

        std::string testUsername = "2fa_reveal_user";
        std::string testPassword = "TestP@ssw0rd8!";
        std::vector<std::string> mnemonic;

        auto registerResponse =
            Auth::RegisterUserWithMnemonic(testUsername, testPassword, mnemonic);
        if (!registerResponse.success()) {
            std::cerr << "Registration failed: " << registerResponse.message << std::endl;
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        Auth::TwoFactorSetupData setupData =
            Auth::InitiateTwoFactorSetup(testUsername, testPassword);
        std::vector<uint8_t> secret = Crypto::Base32Decode(setupData.secretBase32);
        std::string validCode = Crypto::GenerateTOTP(secret);
        Auth::ConfirmTwoFactorSetup(testUsername, validCode);

        std::string seedHex;
        std::optional<std::string> revealedMnemonic;

        // Password alone must not reveal the seed
        {
            auto response = Auth::RevealSeed(testUsername, testPassword, seedHex, revealedMnemonic);
            bool passed =
                response.result == Auth::AuthResult::TWO_FACTOR_REQUIRED && seedHex.empty();
            logTestResult("Reject seed reveal with password only when 2FA enabled", passed);
            allPassed &= passed;
        }

        // Password + current TOTP must reveal the seed
        {
            std::string currentCode = Crypto::GenerateTOTP(secret);
            auto response = Auth::RevealSeed(testUsername, testPassword, seedHex, revealedMnemonic,
                                             currentCode);
            bool passed = response.success() && seedHex.size() == 128;
            if (!passed) {
                std::cerr << "Seed reveal failed: " << response.message << std::endl;
            }
            logTestResult("Reveal seed with password and TOTP", passed);
            allPassed &= passed;
        }

        std::string mnemonicText;
        for (size_t i = 0; i < mnemonic.size(); ++i) {
            if (i > 0) {
                mnemonicText += " ";
            }
            mnemonicText += mnemonic[i];
        }

        // Password alone must not overwrite the vault
        {
            auto response = Auth::RestoreFromSeed(testUsername, mnemonicText, "", testPassword);
            bool passed = response.result == Auth::AuthResult::TWO_FACTOR_REQUIRED;
            logTestResult("Reject seed restore with password only when 2FA enabled", passed);
            allPassed &= passed;
        }

        // Password + current TOTP must restore the seed
        {
            std::string currentCode = Crypto::GenerateTOTP(secret);
            auto response =
                Auth::RestoreFromSeed(testUsername, mnemonicText, "", testPassword, currentCode);
            bool passed = response.success();
            if (!passed) {
                std::cerr << "Seed restore failed: " << response.message << std::endl;
            }
            logTestResult("Restore seed with password and TOTP", passed);
            allPassed &= passed;
        }

        return allPassed;
    }

    bool testLoginWithoutTwoFactor() {
        std::cout << "\n=== Test 9: Login Without 2FA ===" << std::endl;

        bool allPassed = true;

        // Register a user without enabling 2FA
        std::string testUsername = "2fa_totp_user7";
        std::string testPassword = "TestP@ssw0rd7!";
        std::vector<std::string> mnemonic;

        Auth::RegisterUserWithMnemonic(testUsername, testPassword, mnemonic);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // Test normal login without 2FA
        {
            Auth::AuthResponse loginResponse = Auth::LoginUser(testUsername, testPassword);
            bool passed = loginResponse.success();
            logTestResult("Login succeeds without 2FA", passed);
            allPassed &= passed;
        }

        // Verify 2FA is not enabled
        {
            bool notEnabled = !Auth::IsTwoFactorEnabled(testUsername);
            logTestResult("2FA is not enabled for new user", notEnabled);
            allPassed &= notEnabled;
        }

        return allPassed;
    }

    bool testCancelTwoFactorSetup() {
        std::cout << "\n=== Test 10: Cancel Pending 2FA Setup ===" << std::endl;

        bool allPassed = true;

        std::string testUsername = "2fa_totp_user8";
        std::string testPassword = "TestP@ssw0rd8!";
        std::vector<std::string> mnemonic;

        auto registerResponse =
            Auth::RegisterUserWithMnemonic(testUsername, testPassword, mnemonic);
        if (!registerResponse.success()) {
            logTestResult("Register user for cancel setup test", false);
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        // Initiate setup and then cancel before confirming
        Auth::TwoFactorSetupData setupData =
            Auth::InitiateTwoFactorSetup(testUsername, testPassword);
        if (!setupData.success) {
            logTestResult("Initiate setup before cancel", false);
            return false;
        }

        std::vector<uint8_t> cancelledSecret = Crypto::Base32Decode(setupData.secretBase32);
        std::string codeForCancelledSecret = Crypto::GenerateTOTP(cancelledSecret);

        {
            bool cancelled = Auth::CancelTwoFactorSetup(testUsername);
            logTestResult("Cancel pending 2FA setup succeeds", cancelled);
            allPassed &= cancelled;
        }

        // Confirming with the cancelled secret's valid code must fail because pending secret was
        // cleared
        {
            Auth::AuthResponse confirmResponse =
                Auth::ConfirmTwoFactorSetup(testUsername, codeForCancelledSecret);
            bool passed = !confirmResponse.success() && !Auth::IsTwoFactorEnabled(testUsername);
            logTestResult("Reject confirmation after cancelled 2FA setup", passed);
            allPassed &= passed;
        }

        // Re-initiate, confirm, and ensure CancelTwoFactorSetup does not disable active 2FA
        {
            Auth::TwoFactorSetupData newSetup =
                Auth::InitiateTwoFactorSetup(testUsername, testPassword);
            std::vector<uint8_t> newSecret = Crypto::Base32Decode(newSetup.secretBase32);
            std::string validCode = Crypto::GenerateTOTP(newSecret);
            Auth::AuthResponse confirmResp = Auth::ConfirmTwoFactorSetup(testUsername, validCode);
            Auth::CancelTwoFactorSetup(testUsername);
            bool passed =
                newSetup.success && confirmResp.success() && Auth::IsTwoFactorEnabled(testUsername);
            logTestResult("CancelTwoFactorSetup does not affect already-enabled 2FA", passed);
            allPassed &= passed;
        }

        return allPassed;
    }

    bool runAllTests() {
        bool allPassed = true;

        allPassed &= testTOTPGeneration();
        allPassed &= testTOTPVerification();
        allPassed &= testInitiateTwoFactorSetup();
        allPassed &= testConfirmTwoFactorSetup();
        allPassed &= testLoginWithTwoFactor();
        allPassed &= testDisableTwoFactor();
        allPassed &= testBackupCodes();
        allPassed &= testRevealSeedRequiresTwoFactor();
        allPassed &= testLoginWithoutTwoFactor();
        allPassed &= testCancelTwoFactorSetup();

        return allPassed;
    }
};

int main() {
    std::cout << "========================================" << std::endl;
    std::cout << "  TOTP 2FA (Authenticator App) Tests" << std::endl;
    std::cout << "========================================" << std::endl;

    TwoFactorAuthTests tests;

    if (!tests.initialize()) {
        std::cerr << "Failed to initialize tests" << std::endl;
        return 1;
    }

    bool allPassed = tests.runAllTests();

    tests.cleanup();

    std::cout << "\n========================================" << std::endl;
    if (allPassed) {
        std::cout << "  ALL TESTS PASSED" << std::endl;
    } else {
        std::cout << "  SOME TESTS FAILED" << std::endl;
    }
    std::cout << "========================================" << std::endl;

    return allPassed ? 0 : 1;
}
