#pragma once

#include <QTextEdit>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWidget>

#include "QtTokenListWidget.h"

// Forward declarations
class QtThemeManager;

class QtExpandableWalletCard : public QFrame {
    Q_OBJECT

  public:
    explicit QtExpandableWalletCard(QtThemeManager* themeManager, QWidget* parent = nullptr);

    // Configuration
    void setCryptocurrency(const QString& name, const QString& symbol, const QString& logoText);
    void setIcon(const QPixmap& pixmap);
    void setIconCandidates(const QStringList& urls);
    void setBalance(const QString& balance);
    void setTransactionHistory(const QString& historyHtml);
    void setTokenListWidget(QtTokenListWidget* tokenListWidget);
    void applyTheme();

    // Access to buttons for signal connections
    QPushButton* sendButton() const {
        return m_sendButton;
    }
    QPushButton* receiveButton() const {
        return m_receiveButton;
    }

  signals:
    void sendRequested();
    void receiveRequested();

  private slots:
    void toggleExpanded();
    void onExpandAnimationFinished();
    void toggleHistoryExpanded();
    void onHistoryExpandAnimationFinished();
    void onIconDownloaded(QNetworkReply* reply);
    void onThemeChanged();

  protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

  private:
    void setupUI();
    void updateStyles();
    QString getCryptoIconUrl(const QString& symbol);
    void startIconDownload(const QString& url);
    void applyIconPixmap(const QPixmap& pixmap);
    void setFallbackIcon();
    int currentContentHeight() const;
    int currentHistoryHeight() const;
    void collapseHistoryImmediately();

    // Theme
    QtThemeManager* m_themeManager;
    QNetworkAccessManager* m_networkManager;

    // UI Components
    QWidget* m_collapsedHeader;
    QLabel* m_cryptoLogo;
    QLabel* m_cryptoName;
    QLabel* m_balanceLabel;
    QLabel* m_expandIndicator;

    QWidget* m_expandedContent;
    QPushButton* m_sendButton;
    QPushButton* m_receiveButton;
    QtTokenListWidget* m_tokenListWidget;
    QWidget* m_historyHeader;
    QLabel* m_historyTitleLabel;
    QLabel* m_historyExpandIndicator;
    QWidget* m_historyContent;
    QTextEdit* m_historyText;

    // Animation
    QPropertyAnimation* m_expandAnimation;
    QPropertyAnimation* m_historyExpandAnimation;
    static constexpr int EXPAND_DURATION = 250;

    // State
    bool m_isExpanded;
    bool m_isHistoryExpanded;
    QString m_cryptoSymbol;
    QStringList m_iconCandidates;
    int m_iconCandidateIndex;
    quint64 m_iconRequestId;
};
