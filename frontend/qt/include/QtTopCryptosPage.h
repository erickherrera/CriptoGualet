#pragma once

#include "../../../backend/blockchain/include/PriceService.h"
#include <QTimer>
#include <QDateTime>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QNetworkAccessManager>
#include <QPixmap>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStringList>
#include <QVBoxLayout>
#include <QWidget>
#include <memory>

class QtThemeManager;
class QButtonGroup;
class QNetworkReply;

// Card widget for displaying individual cryptocurrency data
class QtCryptoCard : public QFrame {
    Q_OBJECT

  public:
    explicit QtCryptoCard(QWidget* parent = nullptr);
    void setCryptoData(const PriceService::CryptoPriceData& cryptoData, int rank);
    void applyTheme();
    void loadIcon(const QString& symbol);
    bool isIconLoaded() const {
        return m_iconLoaded;
    }
    static QString getCryptoIconUrl(const QString& symbol);
    static QStringList iconUrlCandidates(const QString& symbol,
                                         const QString& imageUrl = QString());
    static QPixmap loadCachedIcon(const QString& symbol);

  private:
    void setupUI();
    QString formatPrice(double price);
    QString formatMarketCap(double marketCap);
    QStringList buildIconUrlCandidates() const;
    void startIconDownload(const QString& url);
    void applyIconPixmap(const QPixmap& pixmap);
    void setFallbackIcon();

    QLabel* m_iconLabel;
    QLabel* m_symbolLabel;
    QLabel* m_nameLabel;
    QLabel* m_priceLabel;
    QLabel* m_changeLabel;
    QLabel* m_marketCapLabel;

    QtThemeManager* m_themeManager;
    QNetworkAccessManager* m_networkManager;
    QString m_currentSymbol;
    QString m_currentImageUrl;
    QStringList m_iconCandidates;
    QString m_pendingIconUrl;
    quint64 m_nextIconRequestId;
    quint64 m_pendingIconRequestId;
    QPointer<QNetworkReply> m_activeIconReply;
    int m_iconCandidateIndex;
    bool m_iconLoaded;
    bool m_iconDownloadInFlight;

  private slots:
    void onIconDownloaded(QNetworkReply* reply);
};

// Main page for displaying top cryptocurrencies
class QtTopCryptosPage : public QWidget {
    Q_OBJECT

  public:
    explicit QtTopCryptosPage(QWidget* parent = nullptr);
    void applyTheme();
    void refreshData();

  signals:
    void backRequested();

  protected:
    void resizeEvent(QResizeEvent* event) override;

  private slots:
    void onRefreshClicked();
    void onAutoRefreshTimer();
    void onSearchTextChanged(const QString& text);
    void onSortChanged(int index);
    void onSearchDebounceTimer();
    void onTopCryptosFetched();
    void onRetryStatusTimer();
    void onClearClicked();

  private:
    void setupUI();
    void createHeader();
    void createSearchBar();
    void createSortButtons();
    void setSortButtonsEnabled(bool enabled);
    void createCryptoCards();
    void fetchTopCryptos();
    void updateCards();
    void updateScrollAreaWidth();
    void filterAndSortData();
    void applySearchFilter();
    void applySorting();
    void updateResultCounter();
    void loadVisibleIcons();

    QtThemeManager* m_themeManager;

    // Layout
    QVBoxLayout* m_mainLayout;
    QHBoxLayout* m_centeringLayout;
    QSpacerItem* m_leftSpacer;
    QSpacerItem* m_rightSpacer;
    QScrollArea* m_scrollArea;
    QWidget* m_scrollContent;
    QVBoxLayout* m_contentLayout;

    // Header
    QWidget* m_headerWidget;
    QLabel* m_titleLabel;
    QLabel* m_subtitleLabel;
    QProgressBar* m_loadingBar;
    QPushButton* m_refreshButton;
    QPushButton* m_backButton;

    // Search and filter controls
    QLineEdit* m_searchBox;
    QPushButton* m_clearSearchButton;
    QWidget* m_sortButtonsContainer;
    QButtonGroup* m_sortButtonGroup;
    QVector<QPushButton*> m_sortButtons;
    QLabel* m_resultCounterLabel;

    // Crypto cards
    QVector<QtCryptoCard*> m_cryptoCards;
    QWidget* m_cardsContainer;
    QVBoxLayout* m_cardsLayout;

    // Price service
    std::unique_ptr<PriceService::PriceFetcher> m_priceFetcher;
    QFutureWatcher<std::vector<PriceService::CryptoPriceData>>* m_topCryptosWatcher;
    std::vector<PriceService::CryptoPriceData> m_cryptoData;
    std::vector<PriceService::CryptoPriceData> m_filteredData;

    // Search and sort state
    QString m_searchText;
    int m_currentSortIndex;
    QTimer* m_searchDebounceTimer;

    // Auto-refresh timer
    QTimer* m_refreshTimer;

    // Retry status timer
    QTimer* m_retryStatusTimer;
    int m_retryStatusAttempt;
    int m_retryStatusMaxAttempts;

    QDateTime m_lastUpdated;
};
