#pragma once

#include "Repository/SessionRepository.h"
#include <chrono>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct UserSession {
    int userId = -1;
    std::string username;
    std::string sessionId;
    std::chrono::steady_clock::time_point createdAt;
    std::chrono::steady_clock::time_point lastActivity;
    std::chrono::steady_clock::time_point expiresAt;
    bool totpAuthenticated = false;

    struct WalletData {
        std::string btcAddress;
        std::string ltcAddress;
        std::string ethAddress;
        double btcBalance = 0.0;
        double ltcBalance = 0.0;
        double ethBalance = 0.0;
    } walletData;

    bool isActive = false;

    bool isExpired() const;
    bool isFullyAuthenticated() const;
    bool canPerformSensitiveOperation() const;
    void clearSensitiveData();
};

class SessionManager {
  public:
    explicit SessionManager(Database::DatabaseManager& dbManager);
    std::string createSession(int userId, const std::string& username,
                              bool totpAuthenticated = false);
    bool validateSession(const std::string& sessionId);
    void refreshSession(const std::string& sessionId);
    void invalidateSession(const std::string& sessionId);
    std::optional<UserSession> getCurrentSession();
    std::optional<UserSession> getSession(const std::string& sessionId);
    void cleanup();

  private:
    std::map<std::string, UserSession> activeSessions_;
    std::string currentSessionId_;
    SessionRepository sessionRepository_;
    mutable std::mutex mutex_;
};
