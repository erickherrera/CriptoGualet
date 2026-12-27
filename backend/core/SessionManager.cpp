#include "SessionManager.h"
#include "Crypto.h"
#include <algorithm>
#include <iomanip>
#include <sstream>

SessionManager::SessionManager(Database::DatabaseManager& dbManager)
    : sessionRepository_(dbManager) {
    //
}

std::string SessionManager::createSession(int userId, const std::string& username,
                                          bool totpAuthenticated) {
    UserSession session{};
    session.userId = userId;
    session.username = username;

    session.sessionId = Crypto::GenerateSecureRandomString(32);

    session.createdAt = std::chrono::steady_clock::now();
    session.lastActivity = session.createdAt;
    session.expiresAt = session.createdAt + std::chrono::minutes(15);
    session.totpAuthenticated = totpAuthenticated;
    session.isActive = true;

    SessionRecord record;
    record.sessionId = session.sessionId;
    record.userId = session.userId;
    record.username = session.username;
    record.createdAt = std::chrono::system_clock::now();
    record.expiresAt = record.createdAt + std::chrono::minutes(15);
    record.lastActivity = record.createdAt;
    record.ipAddress = "";  // Should be filled with real IP
    record.userAgent = "";  // Should be filled with real user agent
    record.totpAuthenticated = totpAuthenticated;
    record.isActive = true;

    std::lock_guard<std::mutex> lock(mutex_);
    activeSessions_[session.sessionId] = session;
    currentSessionId_ = session.sessionId;
    sessionRepository_.storeSession(record);

    return session.sessionId;
}

bool SessionManager::validateSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = activeSessions_.find(sessionId);
    if (it == activeSessions_.end()) {
        return false;
    }

    if (it->second.isExpired() || !it->second.isActive) {
        return false;
    }

    it->second.lastActivity = std::chrono::steady_clock::now();
    it->second.expiresAt = it->second.lastActivity + std::chrono::minutes(15);
    sessionRepository_.updateSessionActivity(sessionId);
    return true;
}

void SessionManager::refreshSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = activeSessions_.find(sessionId);
    if (it != activeSessions_.end() && it->second.isActive) {
        it->second.lastActivity = std::chrono::steady_clock::now();
        it->second.expiresAt = it->second.lastActivity + std::chrono::minutes(15);
        sessionRepository_.updateSessionActivity(sessionId);
    }
}

void SessionManager::invalidateSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = activeSessions_.find(sessionId);
    if (it != activeSessions_.end()) {
        it->second.clearSensitiveData();
        it->second.isActive = false;
        if (currentSessionId_ == sessionId) {
            currentSessionId_.clear();
        }
        sessionRepository_.invalidateSession(sessionId);
    }
}

std::optional<UserSession> SessionManager::getCurrentSession() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (currentSessionId_.empty()) {
        return std::nullopt;
    }
    auto it = activeSessions_.find(currentSessionId_);
    if (it != activeSessions_.end() && it->second.isActive && !it->second.isExpired()) {
        return it->second;
    }
    return std::nullopt;
}

std::optional<UserSession> SessionManager::getSession(const std::string& sessionId) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = activeSessions_.find(sessionId);
    if (it != activeSessions_.end() && it->second.isActive && !it->second.isExpired()) {
        return it->second;
    }
    return std::nullopt;
}

void SessionManager::cleanup() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [sessionId, session] : activeSessions_) {
        if (session.isActive) {
            session.clearSensitiveData();
            session.isActive = false;
            sessionRepository_.invalidateSession(sessionId);
        }
    }
    activeSessions_.clear();
    currentSessionId_.clear();
    sessionRepository_.cleanupExpiredSessions();
}

bool UserSession::isExpired() const {
    return std::chrono::steady_clock::now() > expiresAt;
}

bool UserSession::isFullyAuthenticated() const {
    return totpAuthenticated && isActive;
}

bool UserSession::canPerformSensitiveOperation() const {
    return isFullyAuthenticated();
}

void UserSession::clearSensitiveData() {
    walletData.btcAddress.clear();
    walletData.ltcAddress.clear();
    walletData.ethAddress.clear();
    walletData.btcBalance = 0.0;
    walletData.ltcBalance = 0.0;
    walletData.ethBalance = 0.0;
}
