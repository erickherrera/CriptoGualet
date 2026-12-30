#pragma once

#include "QtThemeManager.h"
#include <QCheckBox>
#include <QComboBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSpacerItem>
#include <QString>
#include <QVBoxLayout>
#include <QWidget>

namespace Repository {
class SettingsRepository;
class UserRepository;
class WalletRepository;
}  // namespace Repository

class QtSettingsUI : public QWidget {
    Q_OBJECT

  public:
    explicit QtSettingsUI(QWidget* parent = nullptr);
    ~QtSettingsUI() override = default;

    void applyTheme();
    void refresh2FAStatus();
    void setRepositories(Repository::UserRepository* userRepository,
                         Repository::WalletRepository* walletRepository,
                         Repository::SettingsRepository* settingsRepository);
    void setCurrentUserId(int userId);

  protected:
    void resizeEvent(QResizeEvent* event) override;

  signals:
    void themeChangeRequested(ThemeType theme);
    void bitcoinProviderSettingsChanged(const QString& providerType, const QString& rpcUrl,
                                        const QString& rpcUsername, const QString& rpcPassword,
                                        bool allowInsecureHttp, bool enableFallback);

  private slots:
    void onEnable2FAClicked();
    void onDisable2FAClicked();

  private:
    void setupUI();
    void update2FAStatus();
    void updateStyles();
    void updateScrollAreaWidth();
    void loadAdvancedSettings();

    QtThemeManager* m_themeManager;
    QVBoxLayout* m_mainLayout;
    QHBoxLayout* m_centeringLayout;
    QSpacerItem* m_leftSpacer;
    QSpacerItem* m_rightSpacer;
    QScrollArea* m_scrollArea;
    QWidget* m_centerContainer;
    QLabel* m_titleLabel;
    QLabel* m_appearanceTitleLabel;
    QLabel* m_appearanceDescriptionLabel;
    QLabel* m_walletPlaceholder;
    QComboBox* m_themeSelector;

    QLabel* m_2FATitleLabel;
    QLabel* m_2FAStatusLabel;
    QPushButton* m_enable2FAButton;
    QPushButton* m_disable2FAButton;
    QLabel* m_2FADescriptionLabel;

    Repository::UserRepository* m_userRepository;
    Repository::WalletRepository* m_walletRepository;
    Repository::SettingsRepository* m_settingsRepository;
    int m_currentUserId;

    QLabel* m_btcProviderStatusLabel;
    QLabel* m_hardwareStatusLabel;
};
