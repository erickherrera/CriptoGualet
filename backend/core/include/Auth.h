#pragma once
#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <vector>

// Forward declarations from your project:
struct User;

namespace Auth {

enum class AuthResult {
    SUCCESS,
    USER_NOT_FOUND,
    INVALID_CREDENTIALS,
    USER_ALREADY_EXISTS,
    WEAK_PASSWORD,
    INVALID_USERNAME,
    RATE_LIMITED,
    SYSTEM_ERROR,
    TWO_FACTOR_REQUIRED
};

enum class TwoFactorStatus {
    DISABLED,
    ENABLED,
    ERROR_STATUS  // Avoid colliding with the Windows ERROR macro.
};

struct AuthResponse {
    AuthResult result;
    std::string message;
    std::string sessionId{};
    std::string preAuthToken{};
    bool success() const {
        return result == AuthResult::SUCCESS;
    }
};

// Create a salted PBKDF2-HMAC-SHA256 password hash.
// Format: pbkdf2-sha256$<iterations>$<salt_b64>$<dk_b64>
std::string CreatePasswordHash(const std::string& password, unsigned iterations = 100000);

// Verify a plaintext password against a stored hash in the format above.
bool VerifyPassword(const std::string& password, const std::string& stored);

// High-level user flows with detailed error messages:
AuthResponse RegisterUser(const std::string& username, const std::string& password);

// Extended registration that also returns the mnemonic for secure display
AuthResponse RegisterUserWithMnemonic(const std::string& username, const std::string& password,
                                      std::vector<std::string>& outMnemonic);

// Returns detailed result of login attempt with rate limiting.
// When 2FA is enabled, returns TWO_FACTOR_REQUIRED and a short-lived preAuthToken
// that must be passed to VerifyTwoFactorCode.
AuthResponse LoginUser(const std::string& username, const std::string& password);

// In namespace Auth:
// Reveals the wallet seed after re-authentication. When 2FA is enabled, a valid TOTP
// code must also be supplied; otherwise TWO_FACTOR_REQUIRED is returned.
AuthResponse RevealSeed(const std::string& username, const std::string& password,
                        std::string& outSeedHex, std::optional<std::string>& outMnemonic,
                        const std::string& totpCode = "");

AuthResponse RestoreFromSeed(const std::string& username, const std::string& mnemonicText,
                             const std::string& passphrase, const std::string& passwordForReauth,
                             const std::string& totpCode = "");

// Rate limiting management
void ClearRateLimit(const std::string& identifier);
bool IsRateLimited(const std::string& identifier);

// Input validation helpers
bool IsValidUsername(const std::string& username);
bool IsValidPassword(const std::string& password);

// REMOVED: SaveUserDatabase() and LoadUserDatabase()
// These insecure functions have been removed. Use Repository layer instead:
// - UserRepository for user authentication data
// - WalletRepository for wallet addresses and encrypted seeds
// All data is now stored in SQLCipher encrypted database

// Initialize database and repository layer
// Should be called once at application startup
bool InitializeAuthDatabase();

// Returns true when this build targets the isolated developer database rather
// than the installed production application database.
bool IsDevDatabaseMode();

// Returns the platform-specific application data directory for the given mode
// (developer vs. installed production application).
std::string GetAppDataDirectory(bool devMode);

// Returns the canonical default database path for the given mode or the active
// build mode (ignoring WALLET_DB_PATH overrides).
std::string GetDefaultDatabasePath(bool devMode);
std::string GetDefaultDatabasePath();

// Shutdown and reset database connection
// Useful for testing to allow reinitialization with different database paths
bool ShutdownAuthDatabase();

// Derive a secure machine-specific encryption key for database encryption
// Uses machine identifiers (computer name, username, volume serial) with PBKDF2
// Returns true on success with 64-character hex key in outKey
bool DeriveSecureEncryptionKey(std::string& outKey);

// ===== TOTP Two-Factor Authentication =====
// Uses authenticator apps like Google Authenticator, Authy, Microsoft Authenticator

// Check if 2FA is enabled for a user. Security-sensitive callers should use
// GetTwoFactorStatus so database errors can be distinguished from "disabled".
TwoFactorStatus GetTwoFactorStatus(const std::string& username);

// Compatibility helper. Fails closed: returns true when the status cannot be read.
bool IsTwoFactorEnabled(const std::string& username);

// Generate a new TOTP secret for enabling 2FA
// Returns the secret in base32 format (for display) and the otpauth:// URI (for QR code)
// Does NOT enable 2FA - user must verify a code first using ConfirmTwoFactorSetup
struct TwoFactorSetupData {
    std::string secretBase32;  // Secret in base32 format (for manual entry)
    std::string otpauthUri;    // otpauth:// URI for QR code generation
    bool success;
    std::string errorMessage;
};
TwoFactorSetupData InitiateTwoFactorSetup(const std::string& username, const std::string& password);

// Clear any pending (unconfirmed) TOTP secret for a user who cancels 2FA setup.
// Does nothing if 2FA is already enabled.
bool CancelTwoFactorSetup(const std::string& username);

// Confirm 2FA setup by verifying a TOTP code.
// This enables 2FA and generates new one-time backup codes. The plaintext codes are
// returned through outBackupCodes and are never retrievable again.
AuthResponse ConfirmTwoFactorSetup(const std::string& username, const std::string& totpCode,
                                   std::vector<std::string>* outBackupCodes = nullptr);

// Verify a TOTP code for login (when 2FA is enabled).
// Requires the short-lived preAuthToken returned by LoginUser.
AuthResponse VerifyTwoFactorCode(const std::string& username, const std::string& totpCode,
                                 const std::string& preAuthToken);

// Disable 2FA for a user (requires password and current TOTP code)
// 1. Verifies user's password
// 2. Verifies current TOTP code (proves user has authenticator)
// 3. Removes TOTP secret and disables 2FA
AuthResponse DisableTwoFactor(const std::string& username, const std::string& password,
                              const std::string& totpCode);

// Deprecated: backup codes are hashed at rest and shown only once by
// ConfirmTwoFactorSetup. This function no longer returns codes.
struct BackupCodesResult {
    std::vector<std::string> codes;
    bool success;
    std::string errorMessage;
};
BackupCodesResult GetBackupCodes(const std::string& username, const std::string& password);

// Use a backup code to disable 2FA (for account recovery). Requires the account
// password, and the code is hashed before comparison.
AuthResponse UseBackupCode(const std::string& username, const std::string& password,
                           const std::string& backupCode);

}  // namespace Auth
