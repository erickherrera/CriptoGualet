// QtWalletUI.cpp
#include "QtWalletUI.h"
#include "../../backend/blockchain/include/PriceService.h"
#include "../../backend/core/include/AuthManager.h"
#include "../../backend/core/include/Crypto.h"
#include "QtExpandableWalletCard.h"
#include "QtReceiveDialog.h"
#include "QtSendDialog.h"
#include "QtThemeManager.h"
#include "QtTokenCard.h"
#include "QtTokenImportDialog.h"
#include "QtTokenListWidget.h"
#include "QtTopCryptosPage.h"
#include <QtConcurrent/QtConcurrent>
#include <QPointer>
#include <QScopeGuard>

#include <QTextEdit>
#include <QTimer>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QShowEvent>
#include <QSpacerItem>
#include <QSvgRenderer>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

namespace {

constexpr const char* kLinkContractAddress = "0x514910771AF9Ca656af840dff83E8264EcF986CA";
constexpr const char* kLinkSymbol = "LINK";
constexpr int kLinkDecimals = 18;
constexpr int kMaxTokenDecimals = 77;

bool isLinkContract(const QString& contractAddress) {
    return contractAddress.compare(QString::fromLatin1(kLinkContractAddress),
                                   Qt::CaseInsensitive) == 0;
}

double sanitizeBalance(double value) {
    return (std::isfinite(value) && value >= 0.0) ? value : 0.0;
}

}  // namespace

QtWalletUI::QtWalletUI(QWidget* parent)
    : QWidget(parent),
      m_themeManager(nullptr),
      m_centeringLayout(nullptr),
      m_leftSpacer(nullptr),
      m_rightSpacer(nullptr),
      m_headerSection(nullptr),
      m_headerTitle(nullptr),
      m_balanceTitle(nullptr),
      m_balanceLabel(nullptr),
      m_toggleBalanceButton(nullptr),
      m_refreshButton(nullptr),
      m_bitcoinWalletCard(nullptr),
      m_litecoinWalletCard(nullptr),
      m_ethereumWalletCard(nullptr),
      m_currentMockUser(nullptr),
      m_wallet(nullptr),
      m_litecoinWallet(nullptr),
      m_ethereumWallet(nullptr),
      m_balanceUpdateTimer(nullptr),
      m_lastManualRefresh(),
      m_realBalanceBTC(0.0),
      m_realBalanceLTC(0.0),
      m_realBalanceETH(0.0),
      m_cachedTokenUsdValue(0.0),
      m_userRepository(nullptr),
      m_walletRepository(nullptr),
      m_tokenRepository(nullptr),
      m_currentUserId(-1),
      m_tokenImportDialog(nullptr),
      m_tokenListWidget(nullptr),
      m_stablecoinSectionHeader(nullptr),
      m_importTokenButton(nullptr),
      m_usdtWalletCard(nullptr),
      m_usdcWalletCard(nullptr),
      m_daiWalletCard(nullptr),
      m_priceFetcher(nullptr),
      m_priceUpdateTimer(nullptr),
      m_priceFetchWatcher(nullptr),
      m_balanceFetchWatcher(nullptr),
      m_currentBTCPrice(0.0),
      m_currentLTCPrice(0.0),
      m_currentETHPrice(0.0),
      m_isLoadingBTC(false),
      m_isLoadingLTC(false),
      m_isLoadingETH(false),
      m_statusLabel(nullptr),
      m_balanceVisible(false),
      m_mockMode(false) {
    // Get theme manager SAFELY
    m_themeManager = &QtThemeManager::instance();

    // Initialize mock users first (doesn't touch UI)
    // initializeMockUsers(); // Mock users disabled for production

    // Create all UI widgets
    setupUI();

    m_priceFetchWatcher = new QFutureWatcher<PriceFetchResult>(this);
    connect(m_priceFetchWatcher, &QFutureWatcher<PriceFetchResult>::finished, this,
            &QtWalletUI::onPriceFetchFinished);

    m_balanceFetchWatcher = new QFutureWatcher<BalanceFetchResult>(this);
    connect(m_balanceFetchWatcher, &QFutureWatcher<BalanceFetchResult>::finished, this,
            &QtWalletUI::onBalanceFetchFinished);

    // Defer all complex initialization to after event loop starts
    QPointer<QtWalletUI> self(this);
    QTimer::singleShot(100, this, [self]() {
        // Safely check if object still exists before accessing members
        if (!self)
            return;

        // Initialize price fetcher - ensure proper constructor call
        self->m_priceFetcher.reset(new PriceService::PriceFetcher());

        // Setup price update timer
        self->m_priceUpdateTimer = new QTimer(self.data());
        QObject::connect(self->m_priceUpdateTimer, &QTimer::timeout, self.data(),
                         &QtWalletUI::onPriceUpdateTimer);
        self->m_priceUpdateTimer->start(60000);  // 60 seconds

        // Setup balance update timer (refresh every 15 minutes)
        self->m_balanceUpdateTimer = new QTimer(self.data());
        QObject::connect(self->m_balanceUpdateTimer, &QTimer::timeout, self.data(),
                         &QtWalletUI::onBalanceUpdateTimer);
        self->m_balanceUpdateTimer->start(900000);  // 15 minutes (900,000 ms)

        // Apply theme
        if (self->m_themeManager) {
            self->applyTheme();
        }

        // PHASE 2: Fetch initial prices for both BTC and ETH
        self->fetchAllPrices();
    });

    // Register for visibility-aware theme updates (deferred while wallet page is hidden)
    if (m_themeManager) {
        m_themeManager->registerThemedWidget(
            this,
            [this]() {
                onThemeChanged();
            },
            /*alreadyApplied=*/false);
    }
}

void QtWalletUI::setupUI() {
    m_mainLayout = new QVBoxLayout(this);
    // Use theme manager spacing for consistent margins across all pages
    // Initial margins will be overridden by updateResponsiveLayout() but these
    // provide good defaults using theme manager spacing(6) = 24px
    int defaultMargin = m_themeManager->spacing(6);  // 24px from theme manager
    m_mainLayout->setContentsMargins(defaultMargin, defaultMargin, defaultMargin, defaultMargin);
    m_mainLayout->setSpacing(m_themeManager->spacing(4));  // 16px from theme manager

    // Create a horizontal layout to center content with max width
    m_centeringLayout = new QHBoxLayout();
    m_centeringLayout->setContentsMargins(0, 0, 0, 0);
    m_centeringLayout->setSpacing(0);

    // Add left spacer (will be dynamically controlled for full-width on laptops)
    m_leftSpacer = new QSpacerItem(0, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
    m_centeringLayout->addItem(m_leftSpacer);

    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setMinimumWidth(0);
    m_scrollArea->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    m_scrollContent = new QWidget();
    m_contentLayout = new QVBoxLayout(m_scrollContent);
    // Use theme manager spacing for consistent content margins
    int contentMargin = m_themeManager->spacing(6);  // 24px from theme manager
    m_contentLayout->setContentsMargins(contentMargin, contentMargin, contentMargin, contentMargin);
    m_contentLayout->setSpacing(m_themeManager->spacing(4));  // 16px from theme manager

    createHeaderSection();
    createActionButtons();

    // Optimized bottom spacer - reduced from 20,40 to 12,24 for better space
    // utilization
    m_contentLayout->addItem(new QSpacerItem(12, 24, QSizePolicy::Minimum, QSizePolicy::Expanding));

    m_scrollArea->setWidget(m_scrollContent);

    // Add scroll area to centering layout
    m_centeringLayout->addWidget(m_scrollArea);

    // Add right spacer (will be dynamically controlled for full-width on laptops)
    m_rightSpacer = new QSpacerItem(0, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
    m_centeringLayout->addItem(m_rightSpacer);

    m_centeringLayout->setStretch(0, 0);
    m_centeringLayout->setStretch(1, 1);
    m_centeringLayout->setStretch(2, 0);

    m_mainLayout->addLayout(m_centeringLayout);

    // Initialize responsive layout after UI setup - add safety delay and null
    // checks
    QPointer<QtWalletUI> self(this);
    QTimer::singleShot(100, this, [self]() {
        // Add safety check before updating layouts
        if (self && self->m_mainLayout && self->m_contentLayout) {
            self->updateResponsiveLayout();
            self->updateScrollAreaWidth();
            self->adjustButtonLayout();
            self->updateCardSizes();
        } else {
            qDebug() << "QtWalletUI: Skipping layout updates due to null pointers or "
                        "object destruction";
        }
    });
}

void QtWalletUI::createHeaderSection() {
    m_headerSection = new QWidget(m_scrollContent);

    QVBoxLayout* headerLayout = new QVBoxLayout(m_headerSection);
    // Increased header padding for better visual hierarchy
    headerLayout->setContentsMargins(0, 15, 0, 25);
    headerLayout->setSpacing(15);

    // Digital Wallets title
    m_headerTitle = new QLabel("Digital Wallets", m_headerSection);
    m_headerTitle->setAlignment(Qt::AlignCenter);
    headerLayout->addWidget(m_headerTitle);

    // Balance section
    QVBoxLayout* balanceVerticalLayout = new QVBoxLayout();
    balanceVerticalLayout->setSpacing(5);

    m_balanceTitle = new QLabel("Total Balance", m_headerSection);
    m_balanceTitle->setAlignment(Qt::AlignCenter);
    balanceVerticalLayout->addWidget(m_balanceTitle);

    // Horizontal layout for amount and toggle button - optimized spacing
    QHBoxLayout* balanceRowLayout = new QHBoxLayout();
    balanceRowLayout->setSpacing(8);  // Kept 8 for good visual separation
    balanceRowLayout->setAlignment(Qt::AlignCenter);

    // Balance amount
    m_balanceLabel = new QLabel("$0.00 USD", m_headerSection);
    m_balanceLabel->setAlignment(Qt::AlignCenter);
    balanceRowLayout->addWidget(m_balanceLabel);

    // Toggle button - size optimized for better proportions with safety bounds
    m_toggleBalanceButton = new QPushButton(m_headerSection);
    m_toggleBalanceButton->setIconSize(QSize(18, 18));  // Reduced from 20,20
    m_toggleBalanceButton->setFixedSize(28, 28);        // Reduced from 32,32 for better scale
    m_toggleBalanceButton->setToolTip(
        "Hide/Show Balance (Ctrl+H)");  // PHASE 3: Accessibility tooltip
    m_toggleBalanceButton->setCursor(Qt::PointingHandCursor);
    m_toggleBalanceButton->setAccessibleName(
        "Toggle Balance Visibility");  // PHASE 3: Screen reader support
    m_toggleBalanceButton->setAccessibleDescription("Press to toggle balance visibility");
    balanceRowLayout->addWidget(m_toggleBalanceButton);

    // PHASE 3: Manual refresh button - size optimized
    m_refreshButton = new QPushButton(m_headerSection);
    m_refreshButton->setFixedSize(28, 28);  // Reduced from 32,32 for consistency
    m_refreshButton->setToolTip(
        "Refresh balances and prices (F5 or Ctrl+R)");  // PHASE 3: Accessibility
                                                        // tooltip
    m_refreshButton->setCursor(Qt::PointingHandCursor);
    m_refreshButton->setAccessibleName("Refresh Balances");  // PHASE 3: Screen reader support
    m_refreshButton->setAccessibleDescription(
        "Press to refresh wallet balances and cryptocurrency prices");
    balanceRowLayout->addWidget(m_refreshButton);

    balanceVerticalLayout->addLayout(balanceRowLayout);
    headerLayout->addLayout(balanceVerticalLayout);

    // PHASE 2: Status label for loading/error messages - more compact
    m_statusLabel = new QLabel("", m_headerSection);
    m_statusLabel->setAlignment(Qt::AlignCenter);
    m_statusLabel->setWordWrap(true);
    m_statusLabel->setVisible(false);  // Hidden by default
    headerLayout->addWidget(m_statusLabel);

    connect(m_toggleBalanceButton, &QPushButton::clicked, this,
            &QtWalletUI::onToggleBalanceClicked);
    connect(m_refreshButton, &QPushButton::clicked, this,
            &QtWalletUI::onRefreshClicked);  // PHASE 3: Connect refresh button

    m_contentLayout->addWidget(m_headerSection);
}

void QtWalletUI::createActionButtons() {
    // Bitcoin wallet card
    if (!m_bitcoinWalletCard) {
        m_bitcoinWalletCard = new QtExpandableWalletCard(m_themeManager, m_scrollContent);
        m_bitcoinWalletCard->setCryptocurrency("Bitcoin", "BTC", "₿");
        m_bitcoinWalletCard->setBalance("0.00000000 BTC");
        m_bitcoinWalletCard->setTransactionHistory(
            "No transactions yet.<br><br>Transaction history will be displayed "
            "here.");

        connect(m_bitcoinWalletCard, &QtExpandableWalletCard::sendRequested, this,
                &QtWalletUI::onSendBitcoinClicked);
        connect(m_bitcoinWalletCard, &QtExpandableWalletCard::receiveRequested, this,
                &QtWalletUI::onReceiveBitcoinClicked);

        m_contentLayout->addWidget(m_bitcoinWalletCard);
    }

    // Litecoin wallet card
    if (!m_litecoinWalletCard) {
        m_litecoinWalletCard = new QtExpandableWalletCard(m_themeManager, m_scrollContent);
        m_litecoinWalletCard->setCryptocurrency("Litecoin", "LTC", "Ł");
        m_litecoinWalletCard->setBalance("0.00000000 LTC");
        m_litecoinWalletCard->setTransactionHistory(
            "No transactions yet.<br><br>This wallet supports Litecoin network. "
            "Transaction history will be displayed here.");

        connect(m_litecoinWalletCard, &QtExpandableWalletCard::sendRequested, this,
                &QtWalletUI::onSendLitecoinClicked);
        connect(m_litecoinWalletCard, &QtExpandableWalletCard::receiveRequested, this,
                &QtWalletUI::onReceiveLitecoinClicked);

        m_contentLayout->addWidget(m_litecoinWalletCard);
    }

    // Ethereum wallet card and related features
    if (!m_ethereumWalletCard) {
        m_ethereumWalletCard = new QtExpandableWalletCard(m_themeManager, m_scrollContent);
        m_ethereumWalletCard->setCryptocurrency("Ethereum", "ETH", "Ξ");
        m_ethereumWalletCard->setBalance("0.00000000 ETH");
        m_ethereumWalletCard->setTransactionHistory(
            "No transactions yet.<br><br>This wallet supports Ethereum network. "
            "Transaction history will be displayed here.");

        connect(m_ethereumWalletCard, &QtExpandableWalletCard::sendRequested, this,
                &QtWalletUI::onSendEthereumClicked);
        connect(m_ethereumWalletCard, &QtExpandableWalletCard::receiveRequested, this,
                &QtWalletUI::onReceiveEthereumClicked);

        m_contentLayout->addWidget(m_ethereumWalletCard);
    }

    if (m_ethereumWalletCard && !m_linkWalletCard) {
        m_linkWalletCard = new QtExpandableWalletCard(m_themeManager, m_scrollContent);
        m_linkWalletCard->setCryptocurrency("Chainlink", "LINK", "⬡");
        m_linkWalletCard->setBalance("0.00000000 LINK");
        m_linkWalletCard->setTransactionHistory(
            "No transactions yet.<br><br>LINK is an ERC20 token on Ethereum. "
            "You need ETH in your wallet to pay for gas fees.");

        connect(m_linkWalletCard, &QtExpandableWalletCard::sendRequested, this,
                &QtWalletUI::onSendLINKClicked);
        connect(m_linkWalletCard, &QtExpandableWalletCard::receiveRequested, this,
                &QtWalletUI::onReceiveLINKClicked);

        m_contentLayout->addWidget(m_linkWalletCard);
    }

    if (m_ethereumWalletCard && !m_importTokenButton) {
        // Import ERC20 Token button for Ethereum ecosystem
        QHBoxLayout* tokenActionsLayout = new QHBoxLayout();
        tokenActionsLayout->setSpacing(10);
        tokenActionsLayout->setAlignment(Qt::AlignCenter);

        m_importTokenButton = new QPushButton("Import ERC20 Token", m_scrollContent);
        m_importTokenButton->setToolTip(
            "Import any ERC20 token by contract address to your Ethereum wallet.");
        m_importTokenButton->setCursor(Qt::PointingHandCursor);
        m_importTokenButton->setObjectName("importTokenButton");

        connect(m_importTokenButton, &QPushButton::clicked, this,
                &QtWalletUI::onImportTokenClicked);

        tokenActionsLayout->addStretch();
        tokenActionsLayout->addWidget(m_importTokenButton);
        tokenActionsLayout->addStretch();

        m_contentLayout->addLayout(tokenActionsLayout);
    }

    if (m_ethereumWalletCard && !m_stablecoinSectionHeader) {
        // Section header for Stablecoins
        m_stablecoinSectionHeader = new QLabel("Stablecoins", m_scrollContent);
        m_stablecoinSectionHeader->setObjectName("sectionHeader");
        m_stablecoinSectionHeader->setAlignment(Qt::AlignLeft);
        m_contentLayout->addWidget(m_stablecoinSectionHeader);
    }

    if (m_ethereumWalletCard && !m_usdtWalletCard) {
        // Create USDT wallet card
        m_usdtWalletCard = new QtExpandableWalletCard(m_themeManager, m_scrollContent);
        m_usdtWalletCard->setCryptocurrency("Tether USD", "USDT", "$");
        m_usdtWalletCard->setBalance("0.00 USDT");
        m_usdtWalletCard->setTransactionHistory(
            "No transactions yet.<br><br>USDT (Tether) is a stablecoin pegged to "
            "the US Dollar. "
            "It operates on the Ethereum network as an ERC20 token.");

        connect(m_usdtWalletCard, &QtExpandableWalletCard::sendRequested, this,
                &QtWalletUI::onSendUSDTClicked);
        connect(m_usdtWalletCard, &QtExpandableWalletCard::receiveRequested, this,
                &QtWalletUI::onReceiveUSDTClicked);

        m_contentLayout->addWidget(m_usdtWalletCard);
    }

    if (m_ethereumWalletCard && !m_usdcWalletCard) {
        // Create USDC wallet card
        m_usdcWalletCard = new QtExpandableWalletCard(m_themeManager, m_scrollContent);
        m_usdcWalletCard->setCryptocurrency("USD Coin", "USDC", "$");
        const QPixmap cachedUsdcIcon = QtCryptoCard::loadCachedIcon("USDC");
        if (!cachedUsdcIcon.isNull()) {
            m_usdcWalletCard->setIcon(cachedUsdcIcon);
        } else {
            m_usdcWalletCard->setIconCandidates(QtCryptoCard::iconUrlCandidates("USDC"));
        }
        m_usdcWalletCard->setBalance("0.00 USDC");
        m_usdcWalletCard->setTransactionHistory(
            "No transactions yet.<br><br>USDC (USD Coin) is a stablecoin pegged to "
            "the US Dollar. "
            "It operates on the Ethereum network as an ERC20 token.");

        connect(m_usdcWalletCard, &QtExpandableWalletCard::sendRequested, this,
                &QtWalletUI::onSendUSDCClicked);
        connect(m_usdcWalletCard, &QtExpandableWalletCard::receiveRequested, this,
                &QtWalletUI::onReceiveUSDCClicked);

        m_contentLayout->addWidget(m_usdcWalletCard);
    }

    if (m_ethereumWalletCard && !m_daiWalletCard) {
        // Create DAI wallet card
        m_daiWalletCard = new QtExpandableWalletCard(m_themeManager, m_scrollContent);
        m_daiWalletCard->setCryptocurrency("Dai Stablecoin", "DAI", "◈");
        m_daiWalletCard->setBalance("0.00 DAI");
        m_daiWalletCard->setTransactionHistory(
            "No transactions yet.<br><br>DAI is a decentralized stablecoin pegged "
            "to the US Dollar. "
            "It operates on the Ethereum network as an ERC20 token.");

        connect(m_daiWalletCard, &QtExpandableWalletCard::sendRequested, this,
                &QtWalletUI::onSendDAIClicked);
        connect(m_daiWalletCard, &QtExpandableWalletCard::receiveRequested, this,
                &QtWalletUI::onReceiveDAIClicked);

        m_contentLayout->addWidget(m_daiWalletCard);
    }
}

void QtWalletUI::setUserInfo(const QString& username, const QString& address) {
    m_currentUsername = username;
    m_currentAddress = address;

    auto session = Auth::AuthManager::getInstance().getSession(m_sessionId.toStdString());
    if (session) {
        m_realBalanceBTC = sanitizeBalance(session->walletData.btcBalance);
        m_realBalanceLTC = sanitizeBalance(session->walletData.ltcBalance);
        m_realBalanceETH = sanitizeBalance(session->walletData.ethBalance);

        // Only update balances if the wallet cards exist
        if (m_bitcoinWalletCard) {
            m_bitcoinWalletCard->setBalance(QString("%1 BTC").arg(m_realBalanceBTC, 0, 'f', 8));
        }
        if (m_litecoinWalletCard) {
            m_litecoinWalletCard->setBalance(QString("%1 LTC").arg(m_realBalanceLTC, 0, 'f', 8));
        }
        if (m_ethereumWalletCard) {
            m_ethereumWalletCard->setBalance(QString("%1 ETH").arg(m_realBalanceETH, 0, 'f', 8));
        }
        updateUSDBalance();
    }

    // Fetch real balance when address is set
    if (m_wallet || m_litecoinWallet || m_ethereumWallet) {
        fetchRealBalance();
    }
}

void QtWalletUI::onViewBalanceClicked() {
    // Mock mode disabled
    emit viewBalanceRequested();
}

void QtWalletUI::onSendBitcoinClicked() {
    if (m_sendInProgress) {
        return;
    }

    const double currentBalance = m_realBalanceBTC;
    QtSendDialog dialog(QtSendDialog::ChainType::BITCOIN, currentBalance, m_currentBTCPrice, this);
    if (dialog.exec() == QDialog::Accepted) {
        auto txDataOpt = dialog.getTransactionData();
        if (!txDataOpt.has_value()) {
            return;
        }

        auto txData = txDataOpt.value();
        auto txDataOptGuard = qScopeGuard([&txDataOpt]() {
            if (txDataOpt.has_value()) {
                txDataOpt->password.fill(QChar('\0'));
                txDataOpt->password.clear();
            }
        });
        auto passwordGuard = qScopeGuard([&txData]() {
            txData.password.fill(QChar('\0'));
            txData.password.clear();
        });

        if (!m_wallet || !m_walletRepository || m_currentUserId < 0) {
            QMessageBox::critical(this, "Error", "Wallet not initialized");
            return;
        }

        m_sendInProgress = true;
        auto* progressBox = new QMessageBox(this);
        progressBox->setAttribute(Qt::WA_DeleteOnClose);
        progressBox->setWindowTitle("Sending Transaction");
        progressBox->setText("Broadcasting transaction to the network...\nPlease wait.");
        progressBox->setStandardButtons(QMessageBox::NoButton);
        progressBox->setModal(true);
        progressBox->show();

        QPointer<QMessageBox> progressPointer(progressBox);
        auto* watcher = new QFutureWatcher<SendOperationResult>(this);
        connect(watcher, &QFutureWatcher<SendOperationResult>::finished, this,
                [this, watcher, progressPointer]() {
                    onSendOperationFinished(watcher, progressPointer);
                });

        auto future = QtConcurrent::run(
            [txData = std::move(txData), fromAddress = m_currentAddress, userId = m_currentUserId,
             walletRepository = m_walletRepository, wallet = m_wallet,
             generation = m_sessionGeneration]() mutable -> SendOperationResult {
                auto passwordGuard = qScopeGuard([&txData]() {
                    txData.password.fill(QChar('\0'));
                    txData.password.clear();
                });
                try {
                    return sendRealTransaction(
                        txData.recipientAddress, txData.amountSatoshis, txData.estimatedFeeSatoshis,
                        txData.password, fromAddress, userId, walletRepository, wallet, generation);
                } catch (const std::exception& e) {
                    SendOperationResult result;
                    result.generation = generation;
                    result.errorMessage = QString("Failed to send transaction:\n%1").arg(e.what());
                    return result;
                } catch (...) {
                    SendOperationResult result;
                    result.generation = generation;
                    result.errorMessage = "Failed to send transaction due to an unexpected error.";
                    return result;
                }
            });
        watcher->setFuture(future);
    }

    emit sendBitcoinRequested();
}

void QtWalletUI::onReceiveBitcoinClicked() {
    // Show Bitcoin receive dialog with current address
    QtReceiveDialog dialog(QtReceiveDialog::ChainType::BITCOIN, m_currentAddress, this);
    dialog.exec();

    emit receiveBitcoinRequested();
}

void QtWalletUI::onSendLitecoinClicked() {
    if (m_sendInProgress) {
        return;
    }
    if (!m_litecoinWallet) {
        QMessageBox::warning(this, "Litecoin Wallet Not Available",
                             "Litecoin wallet is not initialized. Please restart the application.");
        return;
    }

    const double currentBalance = m_realBalanceLTC;
    QtSendDialog dialog(QtSendDialog::ChainType::LITECOIN, currentBalance, m_currentLTCPrice, this);
    if (dialog.exec() == QDialog::Accepted) {
        auto txDataOpt = dialog.getTransactionData();
        if (!txDataOpt.has_value()) {
            return;
        }

        auto txData = txDataOpt.value();
        auto txDataOptGuard = qScopeGuard([&txDataOpt]() {
            if (txDataOpt.has_value()) {
                txDataOpt->password.fill(QChar('\0'));
                txDataOpt->password.clear();
            }
        });
        auto passwordGuard = qScopeGuard([&txData]() {
            txData.password.fill(QChar('\0'));
            txData.password.clear();
        });

        m_sendInProgress = true;
        auto* progressBox = new QMessageBox(this);
        progressBox->setAttribute(Qt::WA_DeleteOnClose);
        progressBox->setWindowTitle("Sending Litecoin Transaction");
        progressBox->setText("Broadcasting transaction to the Litecoin network...\nPlease wait.");
        progressBox->setStandardButtons(QMessageBox::NoButton);
        progressBox->setModal(true);
        progressBox->show();

        QPointer<QMessageBox> progressPointer(progressBox);
        auto* watcher = new QFutureWatcher<SendOperationResult>(this);
        connect(watcher, &QFutureWatcher<SendOperationResult>::finished, this,
                [this, watcher, progressPointer]() {
                    onSendOperationFinished(watcher, progressPointer);
                });

        auto future = QtConcurrent::run([txData = std::move(txData),
                                         fromAddress = m_litecoinAddress, userId = m_currentUserId,
                                         walletRepository = m_walletRepository,
                                         litecoinWallet = m_litecoinWallet,
                                         generation =
                                             m_sessionGeneration]() mutable -> SendOperationResult {
            SendOperationResult output;
            output.generation = generation;
            auto passwordGuard = qScopeGuard([&txData]() {
                txData.password.fill(QChar('\0'));
                txData.password.clear();
            });

            try {
                std::vector<uint8_t> privateKeyBytes = derivePrivateKeyForAddress(
                    fromAddress, txData.password, walletRepository, userId);
                auto privateKeyGuard = qScopeGuard([&privateKeyBytes]() {
                    Crypto::SecureWipeVector(privateKeyBytes);
                });

                std::map<std::string, std::vector<uint8_t>> privateKeysMap;
                auto privateKeysMapGuard = qScopeGuard([&privateKeysMap]() {
                    for (auto& entry : privateKeysMap) {
                        Crypto::SecureWipeVector(entry.second);
                    }
                    privateKeysMap.clear();
                });
                const std::string fromAddressStd = fromAddress.toStdString();
                privateKeysMap[fromAddressStd] = privateKeyBytes;

                const std::vector<std::string> fromAddresses = {fromAddressStd};
                const std::string toAddress = txData.recipientAddress.toStdString();
                auto result =
                    litecoinWallet->SendFunds(fromAddresses, toAddress, txData.amountLitoshis,
                                              privateKeysMap, txData.estimatedFeeLitoshis);

                if (!result.success) {
                    output.errorMessage = QString("Failed to send transaction:\n%1")
                                              .arg(QString::fromStdString(result.error_message));
                    return output;
                }

                output.success = true;
                output.successMessage =
                    QString(
                        "Transaction sent successfully!\n\n"
                        "Transaction Hash:\n%1\n\n"
                        "Amount: %2 LTC\n"
                        "Fee: %3 LTC\n\n"
                        "You can track your transaction on a Litecoin block explorer.")
                        .arg(QString::fromStdString(result.transaction_hash))
                        .arg(litecoinWallet->ConvertLitoshisToLTC(txData.amountLitoshis), 0, 'f', 8)
                        .arg(litecoinWallet->ConvertLitoshisToLTC(result.total_fees), 0, 'f', 8);
            } catch (const std::exception& e) {
                output.errorMessage = QString("Failed to send transaction:\n%1").arg(e.what());
            } catch (...) {
                output.errorMessage = "Failed to send transaction due to an unexpected error.";
            }
            return output;
        });
        watcher->setFuture(future);
    }

    emit sendLitecoinRequested();
}

void QtWalletUI::onReceiveLitecoinClicked() {
    // Show Litecoin receive dialog with Litecoin address
    if (m_litecoinAddress.isEmpty()) {
        QMessageBox::warning(this, "No Litecoin Address",
                             "Litecoin address not available. Please ensure your "
                             "wallet is set up correctly.");
        return;
    }

    QtReceiveDialog dialog(QtReceiveDialog::ChainType::LITECOIN, m_litecoinAddress, this);
    dialog.exec();

    emit receiveLitecoinRequested();
}

// PHASE 2: Separate Ethereum receive handler
void QtWalletUI::onReceiveEthereumClicked() {
    // Show Ethereum receive dialog with Ethereum address
    if (m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(this, "No Ethereum Address",
                             "Ethereum address not available. Please ensure your "
                             "wallet is set up correctly.");
        return;
    }

    QtReceiveDialog dialog(QtReceiveDialog::ChainType::ETHEREUM, m_ethereumAddress, this);
    dialog.exec();

    emit receiveEthereumRequested();
}

void QtWalletUI::onSendEthereumClicked() {
    if (m_sendInProgress) {
        return;
    }
    if (!m_ethereumWallet) {
        QMessageBox::warning(this, "Ethereum Wallet Not Available",
                             "Ethereum wallet is not initialized. Please restart the application.");
        return;
    }

    const double currentBalance = m_realBalanceETH;
    QtSendDialog dialog(QtSendDialog::ChainType::ETHEREUM, currentBalance, m_currentETHPrice, this);
    if (dialog.exec() == QDialog::Accepted) {
        auto txDataOpt = dialog.getTransactionData();
        if (!txDataOpt.has_value()) {
            return;
        }

        auto txData = txDataOpt.value();
        auto txDataOptGuard = qScopeGuard([&txDataOpt]() {
            if (txDataOpt.has_value()) {
                txDataOpt->password.fill(QChar('\0'));
                txDataOpt->password.clear();
            }
        });
        auto passwordGuard = qScopeGuard([&txData]() {
            txData.password.fill(QChar('\0'));
            txData.password.clear();
        });

        const QString confirmMsg = QString(
                                       "You are about to send %1 ETH to:\n%2\n\n"
                                       "Gas Price: %3 Gwei\n"
                                       "Gas Limit: %4\n"
                                       "Total Cost: %5 ETH\n\n"
                                       "This action cannot be undone. Continue?")
                                       .arg(QString::number(txData.amountETH, 'f', 8))
                                       .arg(txData.recipientAddress)
                                       .arg(txData.gasPriceGwei)
                                       .arg(txData.gasLimit)
                                       .arg(QString::number(txData.totalCostETH, 'f', 8));

        const int response = QMessageBox::question(this, "Confirm Ethereum Transaction", confirmMsg,
                                                   QMessageBox::Yes | QMessageBox::No);
        if (response == QMessageBox::Yes) {
            m_sendInProgress = true;
            auto* progressBox = new QMessageBox(this);
            progressBox->setAttribute(Qt::WA_DeleteOnClose);
            progressBox->setWindowTitle("Sending Ethereum Transaction");
            progressBox->setText(
                "Broadcasting transaction to the Ethereum network...\nPlease wait.");
            progressBox->setStandardButtons(QMessageBox::NoButton);
            progressBox->setModal(true);
            progressBox->show();

            QPointer<QMessageBox> progressPointer(progressBox);
            auto* watcher = new QFutureWatcher<SendOperationResult>(this);
            connect(watcher, &QFutureWatcher<SendOperationResult>::finished, this,
                    [this, watcher, progressPointer]() {
                        onSendOperationFinished(watcher, progressPointer);
                    });

            auto future = QtConcurrent::run(
                [txData = std::move(txData), fromAddress = m_ethereumAddress,
                 userId = m_currentUserId, walletRepository = m_walletRepository,
                 ethereumWallet = m_ethereumWallet, ethPrice = m_currentETHPrice,
                 generation = m_sessionGeneration]() mutable -> SendOperationResult {
                    SendOperationResult output;
                    output.generation = generation;
                    auto passwordGuard = qScopeGuard([&txData]() {
                        txData.password.fill(QChar('\0'));
                        txData.password.clear();
                    });

                    try {
                        std::vector<uint8_t> privateKeyBytes = derivePrivateKeyForAddress(
                            fromAddress, txData.password, walletRepository, userId);
                        auto privateKeyGuard = qScopeGuard([&privateKeyBytes]() {
                            Crypto::SecureWipeVector(privateKeyBytes);
                        });

                        QString privateKeyHex;
                        auto privateKeyHexGuard = qScopeGuard([&privateKeyHex]() {
                            privateKeyHex.fill(QChar('\0'));
                            privateKeyHex.clear();
                        });
                        for (uint8_t byte : privateKeyBytes) {
                            privateKeyHex += QString("%1").arg(byte, 2, 16, QChar('0'));
                        }

                        std::string privateKeyStd = privateKeyHex.toStdString();
                        Crypto::SecureWipeGuard privateKeyStdGuard(privateKeyStd.data(),
                                                                   privateKeyStd.size());
                        auto result = ethereumWallet->SendFunds(
                            fromAddress.toStdString(), txData.recipientAddress.toStdString(),
                            txData.amountETH, privateKeyStd, txData.gasPriceGwei.toStdString(),
                            txData.gasLimit);

                        if (!result.success) {
                            output.errorMessage =
                                QString("Failed to send transaction:\n%1")
                                    .arg(QString::fromStdString(result.error_message));
                            return output;
                        }

                        output.success = true;
                        const QString usdText = ethPrice > 0.0
                                                    ? QString(" ($%1)").arg(QString::number(
                                                          result.total_cost_eth * ethPrice, 'f', 2))
                                                    : QString();
                        output.successMessage =
                            QString(
                                "Transaction sent successfully!\n\n"
                                "Transaction Hash:\n%1\n\n"
                                "Total Cost: %2 ETH%3\n\n"
                                "You can track your transaction on Etherscan.")
                                .arg(QString::fromStdString(result.transaction_hash))
                                .arg(QString::number(result.total_cost_eth, 'f', 8))
                                .arg(usdText);
                    } catch (const std::exception& e) {
                        output.errorMessage =
                            QString("Failed to send transaction:\n%1").arg(e.what());
                    } catch (...) {
                        output.errorMessage =
                            "Failed to send transaction due to an unexpected error.";
                    }
                    return output;
                });
            watcher->setFuture(future);
        }
    }
}

void QtWalletUI::onSendOperationFinished(QFutureWatcher<SendOperationResult>* watcher,
                                         QPointer<QMessageBox> progressBox) {
    if (!watcher) {
        return;
    }

    const SendOperationResult result = watcher->result();
    m_sendInProgress = false;
    if (progressBox) {
        progressBox->close();
    }
    watcher->deleteLater();

    if (result.generation != m_sessionGeneration) {
        return;
    }

    if (result.success) {
        QMessageBox::information(this, "Transaction Sent", result.successMessage);
        fetchRealBalance();
    } else {
        QMessageBox::critical(
            this, "Transaction Failed",
            result.errorMessage.isEmpty() ? "Failed to send transaction." : result.errorMessage);
    }
}

void QtWalletUI::onThemeChanged() {
    // Each QtExpandableWalletCard registers itself with QtThemeManager directly,
    // so we only need to update the wallet page chrome here (avoids double-styling cards).
    applyTheme();
}

// ============================================
// STABLECOIN HANDLERS
// ============================================

void QtWalletUI::onSendUSDTClicked() {
    // USDT uses the same Ethereum address - show info that this is an ERC20 token
    if (m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(this, "No Ethereum Address",
                             "Ethereum address not available. USDT is an ERC20 token on "
                             "Ethereum.\n\n"
                             "Please ensure your Ethereum wallet is set up correctly.");
        return;
    }

    QMessageBox::information(
        this, "Send USDT",
        "To send USDT, use your Ethereum wallet.\n\n"
        "USDT (Tether) is an ERC20 token that operates on the Ethereum network. "
        "You will need ETH in your wallet to pay for gas fees.\n\n"
        "Contract Address:\n0xdAC17F958D2ee523a2206206994597C13D831ec7");
}

void QtWalletUI::onReceiveUSDTClicked() {
    if (m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(this, "No Ethereum Address",
                             "Ethereum address not available. USDT uses the same address as "
                             "Ethereum.\n\n"
                             "Please ensure your Ethereum wallet is set up correctly.");
        return;
    }

    // USDT uses the same address as Ethereum
    QtReceiveDialog dialog(QtReceiveDialog::ChainType::ETHEREUM, m_ethereumAddress, this);
    dialog.setWindowTitle("Receive USDT");
    dialog.exec();
}

void QtWalletUI::onSendUSDCClicked() {
    if (m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(this, "No Ethereum Address",
                             "Ethereum address not available. USDC is an ERC20 token on "
                             "Ethereum.\n\n"
                             "Please ensure your Ethereum wallet is set up correctly.");
        return;
    }

    QMessageBox::information(this, "Send USDC",
                             "To send USDC, use your Ethereum wallet.\n\n"
                             "USDC (USD Coin) is an ERC20 token that operates on the Ethereum "
                             "network. "
                             "You will need ETH in your wallet to pay for gas fees.\n\n"
                             "Contract Address:\n0xA0b86991c6218b36c1d19D4a2e9Eb0cE3606eB48");
}

void QtWalletUI::onReceiveUSDCClicked() {
    if (m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(this, "No Ethereum Address",
                             "Ethereum address not available. USDC uses the same address as "
                             "Ethereum.\n\n"
                             "Please ensure your Ethereum wallet is set up correctly.");
        return;
    }

    // USDC uses the same address as Ethereum
    QtReceiveDialog dialog(QtReceiveDialog::ChainType::ETHEREUM, m_ethereumAddress, this);
    dialog.setWindowTitle("Receive USDC");
    dialog.exec();
}

void QtWalletUI::onSendDAIClicked() {
    if (m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(
            this, "No Ethereum Address",
            "Ethereum address not available. DAI is an ERC20 token on Ethereum.\n\n"
            "Please ensure your Ethereum wallet is set up correctly.");
        return;
    }

    QMessageBox::information(this, "Send DAI",
                             "To send DAI, use your Ethereum wallet.\n\n"
                             "DAI is an ERC20 token that operates on the Ethereum network. "
                             "You will need ETH in your wallet to pay for gas fees.\n\n"
                             "Contract Address:\n0x6B175474E89094C44Da98b954EedeAC495271d0F");
}

void QtWalletUI::onReceiveDAIClicked() {
    if (m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(this, "No Ethereum Address",
                             "Ethereum address not available. DAI uses the same address as "
                             "Ethereum.\n\n"
                             "Please ensure your Ethereum wallet is set up correctly.");
        return;
    }

    // DAI uses the same address as Ethereum
    QtReceiveDialog dialog(QtReceiveDialog::ChainType::ETHEREUM, m_ethereumAddress, this);
    dialog.setWindowTitle("Receive DAI");
    dialog.exec();
}

void QtWalletUI::onReceiveLINKClicked() {
    if (m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(this, "No Ethereum Address",
                             "Ethereum address not available. LINK uses the same address as "
                             "Ethereum.\n\n"
                             "Please ensure your Ethereum wallet is set up correctly.");
        return;
    }

    // LINK is an ERC-20 token and therefore uses the Ethereum receive address.
    QtReceiveDialog dialog(QtReceiveDialog::ChainType::LINK, m_ethereumAddress, this);
    dialog.exec();
}

void QtWalletUI::onSendLINKClicked() {
    if (m_sendInProgress) {
        return;
    }
    if (!m_ethereumWallet || m_ethereumAddress.isEmpty()) {
        QMessageBox::warning(this, "Ethereum Wallet Not Available",
                             "Ethereum wallet is not initialized. LINK is an ERC20 token on "
                             "Ethereum, so the Ethereum wallet must be available.");
        return;
    }

    QtSendDialog dialog(QtSendDialog::ChainType::LINK, m_realBalanceLINK, m_currentLINKPrice, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    auto txDataOpt = dialog.getTransactionData();
    if (!txDataOpt.has_value()) {
        return;
    }

    auto txData = txDataOpt.value();
    auto txDataOptGuard = qScopeGuard([&txDataOpt]() {
        if (txDataOpt.has_value()) {
            txDataOpt->password.fill(QChar('\0'));
            txDataOpt->password.clear();
        }
    });
    auto passwordGuard = qScopeGuard([&txData]() {
        txData.password.fill(QChar('\0'));
        txData.password.clear();
    });

    if (txData.tokenAmountRaw.isEmpty() || !isLinkContract(txData.tokenContractAddress)) {
        QMessageBox::critical(this, "Invalid LINK Transaction",
                              "The LINK amount or contract address is invalid. Please try again.");
        return;
    }

    m_sendInProgress = true;
    auto* progressBox = new QMessageBox(this);
    progressBox->setAttribute(Qt::WA_DeleteOnClose);
    progressBox->setWindowTitle("Sending LINK Transaction");
    progressBox->setText("Broadcasting LINK transaction to the Ethereum network...\nPlease wait.");
    progressBox->setStandardButtons(QMessageBox::NoButton);
    progressBox->setModal(true);
    progressBox->show();

    QPointer<QMessageBox> progressPointer(progressBox);
    auto* watcher = new QFutureWatcher<SendOperationResult>(this);
    connect(watcher, &QFutureWatcher<SendOperationResult>::finished, this,
            [this, watcher, progressPointer]() {
                onSendOperationFinished(watcher, progressPointer);
            });

    auto future = QtConcurrent::run(
        [txData = std::move(txData), fromAddress = m_ethereumAddress, userId = m_currentUserId,
         walletRepository = m_walletRepository, ethereumWallet = m_ethereumWallet,
         generation = m_sessionGeneration]() mutable -> SendOperationResult {
            SendOperationResult output;
            output.generation = generation;

            auto passwordGuard = qScopeGuard([&txData]() {
                txData.password.fill(QChar('\0'));
                txData.password.clear();
            });

            try {
                const QString displayAmount = QString::number(txData.amountToken, 'f', 8);
                return sendRealTokenTransaction(
                    txData.recipientAddress, txData.tokenContractAddress, txData.tokenAmountRaw,
                    txData.gasPriceGwei, txData.gasLimit, txData.password, fromAddress, userId,
                    walletRepository, ethereumWallet, QString::fromLatin1(kLinkSymbol),
                    displayAmount, generation);
            } catch (const std::exception& e) {
                output.errorMessage = QString("Failed to send LINK transaction:\n%1").arg(e.what());
            } catch (...) {
                output.errorMessage = "Failed to send LINK transaction due to an unexpected error.";
            }
            return output;
        });
    watcher->setFuture(future);
}

void QtWalletUI::onImportTokenClicked() {
    // Validate prerequisites with comprehensive checks
    if (!m_ethereumWallet) {
        QMessageBox::warning(this, "Wallet Unavailable",
                             "Your Ethereum wallet is not initialized.\n\n"
                             "Please restart the application and try again.");
        return;
    }

    if (!m_tokenRepository || !m_walletRepository) {
        QMessageBox::critical(this, "Configuration Error",
                              "Token storage is not configured properly.\n\n"
                              "Please restart the application.");
        return;
    }

    if (m_currentUserId < 0) {
        QMessageBox::warning(this, "Not Logged In", "Please log in to import tokens.");
        return;
    }

    // Get Ethereum wallet ID upfront to fail fast
    int ethereumWalletId = getEthereumWalletId();
    if (ethereumWalletId == -1) {
        QMessageBox::warning(this, "No Ethereum Wallet",
                             "No Ethereum wallet found for your account.\n\n"
                             "Please create an Ethereum wallet first.");
        return;
    }

    // Create and show the import dialog. Use a stack-owned dialog so its
    // result remains valid after exec() returns.
    QtTokenImportDialog dialog(this);
    dialog.setThemeManager(m_themeManager);
    dialog.setEthereumWallet(m_ethereumWallet);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }

    auto importData = dialog.getImportData();
    if (!importData.has_value()) {
        return;
    }

    // Validate contract address format
    QString tokenAddress = importData->contractAddress.trimmed();
    if (tokenAddress.isEmpty() || tokenAddress.length() != 42 || !tokenAddress.startsWith("0x")) {
        QMessageBox::warning(this, "Invalid Address",
                             "The contract address format is invalid.\n\n"
                             "Please enter a valid Ethereum address (42 characters "
                             "starting with 0x).");
        return;
    }

    if (isLinkContract(tokenAddress)) {
        QMessageBox::information(
            this, "LINK Already Supported",
            "Chainlink (LINK) is already available as a built-in wallet card and does not need "
            "to be imported.");
        return;
    }

    // Show progress and return to the event loop while the network import runs.
    setLoadingState(true, "ETH");
    if (m_importTokenButton) {
        m_importTokenButton->setEnabled(false);
        m_importTokenButton->setText("Importing...");
    }

    const std::uint64_t generation = m_sessionGeneration;
    auto* watcher = new QFutureWatcher<WalletAPI::ImportTokenResult>(this);
    connect(
        watcher, &QFutureWatcher<WalletAPI::ImportTokenResult>::finished, this,
        [this, watcher, tokenAddress, generation]() {
            const WalletAPI::ImportTokenResult importResult = watcher->result();
            watcher->deleteLater();
            setLoadingState(false, "ETH");
            if (m_importTokenButton) {
                m_importTokenButton->setEnabled(true);
                m_importTokenButton->setText("Import ERC20 Token");
            }
            if (generation != m_sessionGeneration) {
                return;
            }

            if (!importResult.success) {
                const QString errorMsg = QString::fromStdString(importResult.error_message);
                if (errorMsg.contains("already", Qt::CaseInsensitive)) {
                    QMessageBox::information(this, "Token Already Imported",
                                             "This token is already in your wallet.");
                } else if (errorMsg.contains("invalid", Qt::CaseInsensitive) ||
                           errorMsg.contains("not found", Qt::CaseInsensitive) ||
                           errorMsg.contains("contract", Qt::CaseInsensitive)) {
                    QMessageBox::warning(
                        this, "Invalid Token",
                        "The contract address does not appear to be a valid ERC20 token.\n\n"
                        "Please verify the address and try again.");
                } else if (errorMsg.contains("network", Qt::CaseInsensitive) ||
                           errorMsg.contains("connection", Qt::CaseInsensitive)) {
                    QMessageBox::warning(this, "Network Error",
                                         "Unable to connect to the Ethereum network.\n\n"
                                         "Please check your internet connection and try again.");
                } else {
                    QMessageBox::critical(this, "Import Failed",
                                          QString("Failed to import token:\n\n%1").arg(errorMsg));
                }
                return;
            }

            if (!importResult.token_info) {
                QMessageBox::critical(this, "Import Error",
                                      "Token was imported but token information is unavailable.\n\n"
                                      "Please try refreshing your token list.");
                return;
            }

            TokenCardData tokenData;
            tokenData.contractAddress =
                QString::fromStdString(importResult.token_info->contract_address);
            if (tokenData.contractAddress.isEmpty()) {
                tokenData.contractAddress = tokenAddress;
            }
            tokenData.name = QString::fromStdString(importResult.token_info->name);
            tokenData.symbol = QString::fromStdString(importResult.token_info->symbol);
            tokenData.decimals = importResult.token_info->decimals;
            tokenData.balance = "Loading...";
            tokenData.balanceUSD = "";

            if (m_tokenListWidget) {
                m_tokenListWidget->addToken(tokenData);
            }

            QMessageBox::information(this, "Token Imported",
                                     QString("%1 (%2) has been added to your wallet.\n\n"
                                             "Your token balance will be updated shortly.")
                                         .arg(tokenData.name)
                                         .arg(tokenData.symbol));
            QTimer::singleShot(500, this, &QtWalletUI::updateTokenBalances);
        });

    auto future =
        QtConcurrent::run([ethereumWallet = m_ethereumWallet, tokenRepository = m_tokenRepository,
                           ethereumWalletId, tokenAddress]() {
            WalletAPI::ImportTokenResult result{};
            try {
                result = ethereumWallet->importERC20Token(
                    ethereumWalletId, tokenAddress.toStdString(), *tokenRepository);
            } catch (const std::exception& e) {
                result.success = false;
                result.error_message =
                    QString("An unexpected error occurred while importing the token:\n\n%1")
                        .arg(e.what())
                        .toStdString();
            } catch (...) {
                result.success = false;
                result.error_message = "An unexpected error occurred while importing the token.";
            }
            return result;
        });
    watcher->setFuture(future);
}

int QtWalletUI::getEthereumWalletId() {
    if (!m_walletRepository || m_currentUserId < 0) {
        return -1;
    }

    auto userWalletsResult = m_walletRepository->getWalletsByUserId(m_currentUserId);
    if (!userWalletsResult.success) {
        return -1;
    }

    for (const auto& wallet : userWalletsResult.data) {
        if (wallet.walletType == "ethereum") {
            return wallet.id;
        }
    }

    return -1;
}

void QtWalletUI::setupTokenManagement() {
    // Create token list widget for Ethereum wallet
    m_tokenListWidget = new QtTokenListWidget(m_themeManager, this);
    m_tokenListWidget->setEmptyMessage("No custom tokens imported yet.");

    // Connect token list signals
    connect(m_tokenListWidget, &QtTokenListWidget::deleteTokenClicked, this,
            &QtWalletUI::onTokenDeleted);

    // Add token list to Ethereum wallet card
    if (m_ethereumWalletCard) {
        m_ethereumWalletCard->setTokenListWidget(m_tokenListWidget);
    }

    // Load any previously imported tokens
    loadImportedTokens();
}

void QtWalletUI::loadImportedTokens() {
    if (!m_tokenRepository || !m_tokenListWidget) {
        return;
    }

    int ethereumWalletId = getEthereumWalletId();
    if (ethereumWalletId == -1) {
        return;
    }

    // Get tokens for wallet
    auto tokensResult = m_tokenRepository->getTokensForWallet(ethereumWalletId);
    if (!tokensResult.success) {
        return;
    }

    // Clear existing tokens first
    m_tokenListWidget->clearTokens();

    // Add each token to the list widget
    for (const auto& token : tokensResult.data) {
        // LINK has a dedicated built-in wallet card.
        if (isLinkContract(QString::fromStdString(token.contract_address))) {
            continue;
        }

        TokenCardData tokenData;
        tokenData.contractAddress = QString::fromStdString(token.contract_address);
        tokenData.name = QString::fromStdString(token.name);
        tokenData.symbol = QString::fromStdString(token.symbol);
        tokenData.decimals = token.decimals;
        tokenData.balance = "Loading...";
        tokenData.balanceUSD = "";

        m_tokenListWidget->addToken(tokenData);
    }

    // Update balances after loading
    if (!tokensResult.data.empty()) {
        QTimer::singleShot(100, this, &QtWalletUI::updateTokenBalances);
    }
}

void QtWalletUI::updateTokenBalances() {
    if (!m_ethereumWallet || m_ethereumAddress.isEmpty()) {
        return;
    }

    if (!m_tokenRepository || !m_tokenListWidget) {
        return;
    }

    int ethereumWalletId = getEthereumWalletId();
    if (ethereumWalletId == -1) {
        return;
    }

    std::string ethereumAddress = m_ethereumAddress.toStdString();
    WalletAPI::EthereumWallet* ethereumWallet = m_ethereumWallet;
    Repository::TokenRepository* tokenRepository = m_tokenRepository;
    const std::uint64_t generation = m_sessionGeneration;

    auto watcher = new QFutureWatcher<std::vector<TokenBalanceUpdate>>(this);
    connect(watcher, &QFutureWatcher<std::vector<TokenBalanceUpdate>>::finished, this,
            [this, watcher, generation]() {
                if (generation != m_sessionGeneration) {
                    watcher->deleteLater();
                    if (!m_sessionId.isEmpty()) {
                        QTimer::singleShot(0, this, &QtWalletUI::updateTokenBalances);
                    }
                    return;
                }
                auto updates = watcher->result();
                for (const auto& update : updates) {
                    QString contractAddress = QString::fromStdString(update.contractAddress);
                    if (update.success) {
                        m_tokenListWidget->updateTokenBalance(
                            contractAddress, QString::fromStdString(update.balanceText));
                    } else {
                        m_tokenListWidget->updateTokenBalance(contractAddress, "Error", "");
                    }
                }
                watcher->deleteLater();
            });

    auto future =
        QtConcurrent::run([ethereumWallet, tokenRepository, ethereumAddress, ethereumWalletId]() {
            try {
                std::vector<TokenBalanceUpdate> updates;
                auto tokensResult = tokenRepository->getTokensForWallet(ethereumWalletId);
                if (!tokensResult.success) {
                    return updates;
                }

                for (const auto& token : tokensResult.data) {
                    if (isLinkContract(QString::fromStdString(token.contract_address))) {
                        continue;
                    }

                    TokenBalanceUpdate update;
                    update.contractAddress = token.contract_address;

                    auto balanceOpt =
                        ethereumWallet->GetTokenBalance(ethereumAddress, token.contract_address);
                    if (balanceOpt.has_value() && token.decimals >= 0 &&
                        token.decimals <= kMaxTokenDecimals) {
                        double rawBalance = 0.0;
                        try {
                            rawBalance = std::stod(balanceOpt.value());
                        } catch (const std::exception&) {
                            update.success = false;
                            updates.push_back(std::move(update));
                            continue;
                        }

                        const double formattedBalance = rawBalance / std::pow(10.0, token.decimals);
                        if (!std::isfinite(formattedBalance) || formattedBalance < 0.0) {
                            update.success = false;
                            updates.push_back(std::move(update));
                            continue;
                        }
                        update.balanceText =
                            QString::number(formattedBalance, 'f', std::min(token.decimals, 8))
                                .toStdString();
                        update.success = true;
                    } else {
                        update.success = false;
                    }

                    updates.push_back(std::move(update));
                }

                return updates;
            } catch (const std::exception& e) {
                qDebug() << "Exception in refreshTokenBalances:" << e.what();
                return std::vector<TokenBalanceUpdate>{};
            } catch (...) {
                qDebug() << "Unknown exception in refreshTokenBalances";
                return std::vector<TokenBalanceUpdate>{};
            }
        });

    watcher->setFuture(future);
}

void QtWalletUI::onTokenImported(const TokenCardData& tokenData) {
    if (m_tokenListWidget) {
        m_tokenListWidget->addToken(tokenData);
    }
    updateTokenBalances();
}

void QtWalletUI::onTokenDeleted(const QString& contractAddress) {
    if (!m_tokenRepository || !m_tokenListWidget) {
        return;
    }

    int ethereumWalletId = getEthereumWalletId();
    if (ethereumWalletId == -1) {
        QMessageBox::warning(this, "Error", "Could not find your Ethereum wallet.");
        return;
    }

    // Get token info for confirmation message
    auto tokenResult = m_tokenRepository->getToken(ethereumWalletId, contractAddress.toStdString());
    QString tokenName =
        tokenResult.success ? QString::fromStdString(tokenResult.data.symbol) : "this token";

    // Confirm deletion with token name
    QMessageBox::StandardButton reply = QMessageBox::question(
        this, "Remove Token",
        QString("Are you sure you want to remove %1 from your wallet?\n\n"
                "This only removes the token from your view. "
                "Your actual token balance on the blockchain is not affected.")
            .arg(tokenName),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (reply != QMessageBox::Yes) {
        return;
    }

    // Delete from repository
    auto deleteResult =
        m_tokenRepository->deleteToken(ethereumWalletId, contractAddress.toStdString());
    if (deleteResult.success) {
        m_tokenListWidget->removeToken(contractAddress);
        // Brief visual feedback without blocking message box
        if (m_statusLabel) {
            m_statusLabel->setText(QString("%1 removed from wallet").arg(tokenName));
            m_statusLabel->setVisible(true);
            QTimer::singleShot(3000, this, [this]() {
                if (m_statusLabel) {
                    m_statusLabel->setVisible(false);
                }
            });
        }
    } else {
        QMessageBox::warning(this, "Error", "Failed to remove token. Please try again.");
    }
}

void QtWalletUI::applyTheme() {
    updateStyles();
}

QIcon QtWalletUI::createColoredIcon(const QString& svgPath, const QColor& color) {
    QSvgRenderer renderer(svgPath);

    // Check if SVG is valid
    if (!renderer.isValid()) {
        return QIcon();  // Return empty icon if SVG can't be loaded
    }

    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    renderer.render(&painter);
    painter.end();

    // Colorize the icon
    QPixmap coloredPixmap(24, 24);
    coloredPixmap.fill(Qt::transparent);

    QPainter colorPainter(&coloredPixmap);
    colorPainter.setCompositionMode(QPainter::CompositionMode_Source);
    colorPainter.drawPixmap(0, 0, pixmap);
    colorPainter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    colorPainter.fillRect(coloredPixmap.rect(), color);
    colorPainter.end();

    return QIcon(coloredPixmap);
}

void QtWalletUI::updateStyles() {
    // Early return if theme manager or widgets haven't been created yet
    if (!m_themeManager || !m_headerSection || !m_headerTitle || !m_balanceLabel) {
        return;
    }

    // Application-level MainWindow styles are already set on QApplication by QtThemeManager;
    // avoid re-cascading the entire MainWindow stylesheet on this sub-page.
    QtThemeManager::applyStyleSheetIfChanged(this,
                                             QStringLiteral("QtWalletUI { background-color: %1; }")
                                                 .arg(m_themeManager->backgroundColor().name()));

    (void)m_themeManager->surfaceColor().lightness();  // Suppress unused warning

    // Apply proper background colors to scroll area and content
    if (m_scrollArea) {
        m_scrollArea->setStyleSheet(QString(R"(
      QScrollArea {
        background-color: %1;
        border: none;
      }
      QScrollBar:vertical {
        background: %1;
        width: 10px;
        border-radius: 5px;
        margin: 2px;
      }
      QScrollBar::handle:vertical {
        background: %2;
        border-radius: 5px;
        min-height: 20px;
      }
      QScrollBar::handle:vertical:hover {
        background: %3;
      }
      QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
        height: 0px;
      }
      QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
        background: none;
      }
    )")
                                        .arg(m_themeManager->backgroundColor().name())
                                        .arg(m_themeManager->secondaryColor().name())
                                        .arg(m_themeManager->accentColor().name()));
    }

    if (m_scrollContent) {
        m_scrollContent->setStyleSheet(QString(R"(
      QWidget {
        background-color: %1;
      }
    )")
                                           .arg(m_themeManager->backgroundColor().name()));
    }

    if (m_headerSection) {
        m_headerSection->setStyleSheet(QString(R"(
      QWidget {
        background-color: transparent;
      }
    )"));
    }

    // Calculate responsive font sizes based on window width
    int windowWidth = this->width();
    int headerTitleSize, balanceTitleSize, balanceAmountSize, toggleButtonSize;

    if (windowWidth <= 480) {
        // Very small screens - compact sizing
        headerTitleSize = 20;
        balanceTitleSize = 11;
        balanceAmountSize = 18;
        toggleButtonSize = 20;
    } else if (windowWidth <= 768) {
        // Small screens - compact sizing
        headerTitleSize = 24;
        balanceTitleSize = 12;
        balanceAmountSize = 20;
        toggleButtonSize = 22;
    } else if (windowWidth <= 1024) {
        // Tablets and small laptops - balanced sizing
        headerTitleSize = 28;
        balanceTitleSize = 13;
        balanceAmountSize = 22;
        toggleButtonSize = 24;
    } else if (windowWidth <= 1366) {
        // Common laptop screens - balanced sizing
        headerTitleSize = 32;
        balanceTitleSize = 14;
        balanceAmountSize = 24;
        toggleButtonSize = 26;
    } else if (windowWidth <= 1600) {
        // Medium laptop/desktop screens - generous sizing
        headerTitleSize = 42;
        balanceTitleSize = 18;
        balanceAmountSize = 32;
        toggleButtonSize = 26;
    } else if (windowWidth <= 1920) {
        // Full HD screens - generous sizing
        headerTitleSize = 46;
        balanceTitleSize = 19;
        balanceAmountSize = 36;
        toggleButtonSize = 28;
    } else if (windowWidth <= 2560) {
        // QHD screens - spacious sizing
        headerTitleSize = 54;
        balanceTitleSize = 22;
        balanceAmountSize = 42;
        toggleButtonSize = 30;
    } else {
        // 4K and larger - spacious sizing
        headerTitleSize = 60;
        balanceTitleSize = 24;
        balanceAmountSize = 48;
        toggleButtonSize = 32;
    }

    // Header title styling - responsive and bold
    if (m_headerTitle) {
        QString headerTitleStyle = QString(R"(
        QLabel {
            color: %1;
            font-size: %2px;
            font-weight: 700;
            background-color: transparent;
        }
    )")
                                       .arg(m_themeManager->textColor().name())
                                       .arg(headerTitleSize);
        m_headerTitle->setStyleSheet(headerTitleStyle);

        QFont headerFont = m_themeManager->titleFont();
        headerFont.setPointSize(headerTitleSize);
        headerFont.setBold(true);
        m_headerTitle->setFont(headerFont);
    }

    // Balance title - subtle and smaller
    if (m_balanceTitle) {
        QString balanceTitleStyle =
            QString(R"(
        QLabel {
            color: %1;
            font-size: %2px;
            font-weight: 600;
            background-color: transparent;
        }
    )")
                .arg(m_themeManager->dimmedTextColor().name())  // Theme-aware dimmed text
                .arg(balanceTitleSize);
        m_balanceTitle->setStyleSheet(balanceTitleStyle);

        QFont balanceTitleFont = m_themeManager->textFont();
        balanceTitleFont.setPointSize(balanceTitleSize);
        balanceTitleFont.setBold(true);
        m_balanceTitle->setFont(balanceTitleFont);
    }

    // Balance amount - large and prominent with accent color
    if (m_balanceLabel) {
        QString balanceColor =
            m_themeManager->accentColor().name();  // Theme provides proper contrast

        QString balanceAmountStyle = QString(R"(
        QLabel {
            color: %1;
            font-size: %2px;
            font-weight: 700;
            background-color: transparent;
        }
    )")
                                         .arg(balanceColor)
                                         .arg(balanceAmountSize);
        m_balanceLabel->setStyleSheet(balanceAmountStyle);

        QFont balanceAmountFont = m_themeManager->titleFont();
        balanceAmountFont.setPointSize(balanceAmountSize);
        balanceAmountFont.setBold(true);
        m_balanceLabel->setFont(balanceAmountFont);
    }

    // Toggle button - simple and clean with responsive icon size
    if (m_toggleBalanceButton) {
        QString toggleButtonStyle = QString(R"(
        QPushButton {
            background-color: transparent;
            border: none;
            border-radius: 14px;
        }
        QPushButton:hover {
            background-color: %1;
        }
    )")
                                        .arg(m_themeManager->secondaryColor().name());
        m_toggleBalanceButton->setStyleSheet(toggleButtonStyle);

        QString iconPath =
            m_balanceVisible ? ":/icons/icons/eye-open.svg" : ":/icons/icons/eye-closed.svg";
        m_toggleBalanceButton->setIcon(createColoredIcon(iconPath, m_themeManager->textColor()));
        m_toggleBalanceButton->setIconSize(QSize(toggleButtonSize, toggleButtonSize));
        m_toggleBalanceButton->setFixedSize(toggleButtonSize + 8, toggleButtonSize + 8);
        m_toggleBalanceButton->setText("");
    }

    // Refresh button styling - match toggle button style
    if (m_refreshButton) {
        QString refreshButtonStyle = QString(R"(
        QPushButton {
            background-color: transparent;
            border: none;
            border-radius: 14px;
        }
        QPushButton:hover {
            background-color: %1;
        }
        QPushButton:disabled {
            opacity: 0.5;
        }
    )")
                                         .arg(m_themeManager->secondaryColor().name());
        m_refreshButton->setStyleSheet(refreshButtonStyle);

        m_refreshButton->setIcon(
            createColoredIcon(":/icons/icons/refresh.svg", m_themeManager->textColor()));
        m_refreshButton->setIconSize(QSize(toggleButtonSize, toggleButtonSize));
        m_refreshButton->setFixedSize(toggleButtonSize + 8, toggleButtonSize + 8);
        m_refreshButton->setText("");
    }

    if (m_importTokenButton) {
        QString importButtonStyle = QString(R"(
            QPushButton {
                background-color: %1;
                color: %2;
                border: 1px solid %3;
                padding: 8px 16px;
                border-radius: 4px;
                font-weight: 600;
            }
            QPushButton:hover {
                background-color: %4;
            }
            QPushButton:pressed {
                background-color: %5;
            }
        )")
                                        .arg(m_themeManager->surfaceColor().name())
                                        .arg(m_themeManager->textColor().name())
                                        .arg(m_themeManager->accentColor().name())
                                        .arg(m_themeManager->secondaryColor().name())
                                        .arg(m_themeManager->accentColor().name());
        m_importTokenButton->setStyleSheet(importButtonStyle);
    }

    // Stablecoin section header styling
    if (m_stablecoinSectionHeader) {
        const QString sectionHeaderStyle = QString(R"(
            QLabel#sectionHeader {
                color: %1;
                font-size: 18px;
                font-weight: 700;
                background-color: transparent;
                padding: 16px 0 8px 0;
                margin-top: 16px;
            }
        )")
                                               .arg(m_themeManager->textColor().name());
        m_stablecoinSectionHeader->setStyleSheet(sectionHeaderStyle);

        QFont sectionFont = m_themeManager->titleFont();
        sectionFont.setPointSize(18);
        sectionFont.setBold(true);
        m_stablecoinSectionHeader->setFont(sectionFont);
    }

    // Status label styling - ensure proper contrast
    if (m_statusLabel && m_statusLabel->isVisible()) {
        updateStatusLabel();
    }
}

void QtWalletUI::onLogoutClicked() {
    emit logoutRequested();
}

void QtWalletUI::onToggleBalanceClicked() {
    if (!m_toggleBalanceButton) {
        return;
    }

    m_balanceVisible = !m_balanceVisible;

    // Update icon
    QString iconPath =
        m_balanceVisible ? ":/icons/icons/eye-open.svg" : ":/icons/icons/eye-closed.svg";
    m_toggleBalanceButton->setIcon(createColoredIcon(iconPath, m_themeManager->textColor()));

    // Update balance display
    updateUSDBalance();
}

// PHASE 3: Manual refresh handler
void QtWalletUI::onRefreshClicked() {
    if (!m_refreshButton) {
        return;
    }

    // Rate limit: 30 seconds between manual refreshes
    QDateTime now = QDateTime::currentDateTime();
    if (m_lastManualRefresh.isValid() && m_lastManualRefresh.secsTo(now) < 30) {
        int remaining = 30 - m_lastManualRefresh.secsTo(now);
        if (m_statusLabel) {
            m_statusLabel->setText(
                QString("Please wait %1s before refreshing again").arg(remaining));
            m_statusLabel->setVisible(true);

            // Apply warning styling if theme manager is available
            if (m_themeManager) {
                m_statusLabel->setStyleSheet(QString("color: %1; font-weight: 600;")
                                                 .arg(m_themeManager->warningColor().name()));
            }

            // Clear message after 3 seconds
            QTimer::singleShot(3000, this, [this]() {
                if (m_statusLabel)
                    updateStatusLabel();
            });
        }
        return;
    }

    m_lastManualRefresh = now;

    // Refresh both balances and prices
    fetchAllPrices();

    // Refresh wallet balances if in real mode
    if (!m_mockMode && (m_wallet || m_litecoinWallet || m_ethereumWallet)) {
        fetchRealBalance();
    }

    // Visual feedback: briefly disable button
    m_refreshButton->setEnabled(false);

    // Re-enable after 2 seconds
    QTimer::singleShot(2000, this, [this]() {
        if (m_refreshButton) {
            m_refreshButton->setEnabled(true);
        }
    });
}

void QtWalletUI::resizeEvent(QResizeEvent* event) {
    // Add safety check to prevent access violation during resize
    if (!event) {
        return;
    }

    QWidget::resizeEvent(event);

    // Update margins first so scroll area width uses the current layout margins.
    if (m_mainLayout && m_contentLayout) {
        updateResponsiveLayout();
    }

    if (m_scrollArea && m_leftSpacer && m_rightSpacer) {
        updateScrollAreaWidth();
    }

    // Call updateStyles on resize to apply responsive font sizes
    updateStyles();

    // These functions should also have their own safety checks
    adjustButtonLayout();
    updateCardSizes();
}

void QtWalletUI::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);

    if (m_mainLayout && m_contentLayout) {
        updateResponsiveLayout();
    }
    if (m_scrollArea && m_leftSpacer && m_rightSpacer) {
        updateScrollAreaWidth();
    }
    updateStyles();
    adjustButtonLayout();
    updateCardSizes();
}

// PHASE 3: Keyboard shortcuts and accessibility
void QtWalletUI::keyPressEvent(QKeyEvent* event) {
    // F5 or Ctrl+R: Refresh balances and prices
    if (event->key() == Qt::Key_F5 ||
        (event->key() == Qt::Key_R && event->modifiers() & Qt::ControlModifier)) {
        onRefreshClicked();
        event->accept();
        return;
    }

    // Ctrl+H: Toggle balance visibility
    if (event->key() == Qt::Key_H && event->modifiers() & Qt::ControlModifier) {
        onToggleBalanceClicked();
        event->accept();
        return;
    }

    // Ctrl+S: Send Bitcoin (focus on Bitcoin wallet card send button)
    if (event->key() == Qt::Key_S && event->modifiers() & Qt::ControlModifier) {
        onSendBitcoinClicked();
        event->accept();
        return;
    }

    // Ctrl+C: Copy Bitcoin address (when not in a text field)
    if (event->key() == Qt::Key_C && event->modifiers() & Qt::ControlModifier) {
        if (!qApp->focusWidget() || !qobject_cast<QLineEdit*>(qApp->focusWidget())) {
            if (!m_currentAddress.isEmpty()) {
                QApplication::clipboard()->setText(m_currentAddress);
                // Show brief notification
                if (m_statusLabel) {
                    QString oldText = m_statusLabel->text();
                    bool wasVisible = m_statusLabel->isVisible();
                    m_statusLabel->setText("✅ Bitcoin address copied to clipboard");
                    m_statusLabel->setVisible(true);
                    QTimer::singleShot(2000, this, [this, oldText, wasVisible]() {
                        if (m_statusLabel) {
                            m_statusLabel->setText(oldText);
                            m_statusLabel->setVisible(wasVisible);
                        }
                    });
                }
            }
            event->accept();
            return;
        }
    }

    // Pass to base class
    QWidget::keyPressEvent(event);
}

void QtWalletUI::hideEvent(QHideEvent* event) {
    // Reset to default (hidden) state when leaving the page
    if (m_balanceVisible) {
        m_balanceVisible = false;
        updateUSDBalance();
        if (m_toggleBalanceButton) {
            m_toggleBalanceButton->setIcon(
                createColoredIcon(":/icons/icons/eye-closed.svg", m_themeManager->textColor()));
        }
    }

    QWidget::hideEvent(event);
}

void QtWalletUI::updateScrollAreaWidth() {
    // Enhanced null checking to prevent access violations
    if (!m_scrollArea || !m_leftSpacer || !m_rightSpacer || !m_centeringLayout) {
        return;
    }

    const int windowWidth = this->width();
    const int windowHeight = this->height();

    // Validate dimensions to prevent invalid calculations
    if (windowWidth <= 0 || windowHeight <= 0) {
        return;
    }

    const QMargins mainMargins = m_mainLayout ? m_mainLayout->contentsMargins() : QMargins();
    const int availableWidth = qMax(0, windowWidth - mainMargins.left() - mainMargins.right());

    // Never lock minimumWidth to a percentage of the current window width; doing so
    // inflates QStackedWidget::minimumSizeHint() and prevents shrinking on macOS.
    m_scrollArea->setMinimumWidth(0);

    // Apply a 60% maximum width for large and ultra-wide screens
    // to keep content centered and readable in the user's focus area.
    if (windowWidth > 1200 && availableWidth > 0) {
        const int minCenterWidth = qMin(720, availableWidth);
        const int targetWidth =
            qBound(minCenterWidth, static_cast<int>(windowWidth * 0.60), availableWidth);
        m_scrollArea->setMaximumWidth(targetWidth);

        // Enable spacers for centering while giving the scroll area dominant stretch
        // so it fills up to targetWidth without requiring a non-zero minimumWidth.
        m_leftSpacer->changeSize(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
        m_rightSpacer->changeSize(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
        m_centeringLayout->setStretch(0, 1);
        m_centeringLayout->setStretch(1, 1000);
        m_centeringLayout->setStretch(2, 1);
    } else {
        // Full width on smaller screens
        m_scrollArea->setMaximumWidth(QWIDGETSIZE_MAX);

        // Disable spacers
        m_leftSpacer->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
        m_rightSpacer->changeSize(0, 0, QSizePolicy::Fixed, QSizePolicy::Minimum);
        m_centeringLayout->setStretch(0, 0);
        m_centeringLayout->setStretch(1, 1);
        m_centeringLayout->setStretch(2, 0);
    }

    // Ensure layout is refreshed
    m_centeringLayout->invalidate();
}

void QtWalletUI::initializeMockUsers() {
    m_mockUsers.clear();
    // Mock users removed for production security
}

bool QtWalletUI::authenticateMockUser(const QString& username, const QString& password) {
    // Always fail mock authentication
    return false;
}

void QtWalletUI::setMockUser(const QString& username) {
    // Mock user support removed
}

void QtWalletUI::updateMockTransactionHistory() {
    if (!m_bitcoinWalletCard)
        return;

    // Mock transactions removed
}

void QtWalletUI::updateResponsiveLayout() {
    // Add comprehensive safety checks to prevent access violations
    if (!m_mainLayout || !m_contentLayout || !this) {
        qDebug() << "updateResponsiveLayout: Invalid layout pointers detected";
        return;
    }

    int windowWidth = this->width();
    int windowHeight = this->height();

    // Safety check for valid dimensions
    if (windowWidth <= 0 || windowHeight <= 0) {
        qDebug() << "updateResponsiveLayout: Invalid window dimensions";
        return;
    }

    // Responsive symmetric margins and spacing based on available page width.
    // QtSidebar sits outside QtWalletUI in the main window layout, so no extra
    // sidebar/sign-out overlay offsets are needed here.
    int topMargin, horizontalMargin, bottomMargin;
    int contentMargin, spacing;

    if (windowWidth <= 480) {
        // Very small screens (phones portrait) - compact layout
        topMargin = m_themeManager->spacing(3);         // 12px
        horizontalMargin = m_themeManager->spacing(2);  // 8px
        bottomMargin = m_themeManager->spacing(2);      // 8px
        contentMargin = m_themeManager->spacing(2);     // 8px
        spacing = m_themeManager->spacing(2) + 2;       // 10px
    } else if (windowWidth <= 768) {
        // Small screens (phones landscape, small tablets) - compact layout
        topMargin = m_themeManager->spacing(4);         // 16px
        horizontalMargin = m_themeManager->spacing(3);  // 12px
        bottomMargin = m_themeManager->spacing(3);      // 12px
        contentMargin = m_themeManager->spacing(3);     // 12px
        spacing = m_themeManager->spacing(3);           // 12px
    } else if (windowWidth <= 1024) {
        // Tablets and small laptops - balanced layout
        topMargin = m_themeManager->spacing(5);         // 20px
        horizontalMargin = m_themeManager->spacing(4);  // 16px
        bottomMargin = m_themeManager->spacing(4);      // 16px
        contentMargin = m_themeManager->spacing(4);     // 16px
        spacing = m_themeManager->spacing(4);           // 16px
    } else if (windowWidth <= 1366) {
        // Common laptop screens (1366x768) - balanced layout
        topMargin = m_themeManager->spacing(6);          // 24px
        horizontalMargin = m_themeManager->spacing(5);   // 20px
        bottomMargin = m_themeManager->spacing(4);       // 16px
        contentMargin = m_themeManager->spacing(4) + 2;  // 18px
        spacing = m_themeManager->spacing(4) + 2;        // 18px
    } else if (windowWidth <= 1600) {
        // Medium laptop screens (1440p, 1536p, 1600p) - spacious layout
        topMargin = m_themeManager->spacing(6) + 4;     // 28px
        horizontalMargin = m_themeManager->spacing(6);  // 24px
        bottomMargin = m_themeManager->spacing(5);      // 20px
        contentMargin = m_themeManager->spacing(5);     // 20px
        spacing = m_themeManager->spacing(5);           // 20px
    } else if (windowWidth <= 1920) {
        // Full HD laptops - spacious layout
        topMargin = m_themeManager->spacing(8);          // 32px
        horizontalMargin = m_themeManager->spacing(6);   // 24px
        bottomMargin = m_themeManager->spacing(5);       // 20px
        contentMargin = m_themeManager->spacing(5) + 2;  // 22px
        spacing = m_themeManager->spacing(5) + 2;        // 22px
    } else if (windowWidth <= 2560) {
        // Large desktop monitors (1440p, QHD) - generous layout
        topMargin = m_themeManager->spacing(8) + 4;      // 36px
        horizontalMargin = m_themeManager->spacing(8);   // 32px
        bottomMargin = m_themeManager->spacing(6);       // 24px
        contentMargin = m_themeManager->spacing(6) + 4;  // 28px
        spacing = m_themeManager->spacing(6);            // 24px
    } else {
        // 4K and ultra-wide monitors - luxurious layout
        topMargin = m_themeManager->spacing(10);         // 40px
        horizontalMargin = m_themeManager->spacing(10);  // 40px
        bottomMargin = m_themeManager->spacing(8);       // 32px
        contentMargin = m_themeManager->spacing(6) + 8;  // 32px
        spacing = m_themeManager->spacing(6) + 2;        // 26px
    }

    // Apply calculated margins with optimized spacing
    m_mainLayout->setContentsMargins(horizontalMargin, topMargin, horizontalMargin, bottomMargin);
    m_contentLayout->setContentsMargins(contentMargin, contentMargin, contentMargin, contentMargin);
    m_mainLayout->setSpacing(spacing);
    m_contentLayout->setSpacing(spacing);

    // Adjust header and card sizing for better proportions - more refined padding
    // with safety checks
    if (m_headerSection) {
        int headerVerticalPadding;
        if (windowWidth <= 768) {
            headerVerticalPadding = m_themeManager->spacing(3);  // 12px
        } else if (windowWidth <= 1366) {
            headerVerticalPadding = m_themeManager->spacing(4);  // 16px
        } else if (windowWidth <= 1920) {
            headerVerticalPadding = m_themeManager->spacing(6);  // 24px
        } else {
            headerVerticalPadding = m_themeManager->spacing(6) + 6;  // 30px (24 + 6)
        }

        // Add additional safety check to prevent access violation
        if (headerVerticalPadding >= 0 && headerVerticalPadding <= 100) {
            m_headerSection->setContentsMargins(0, headerVerticalPadding, 0, headerVerticalPadding);
        } else {
            qDebug() << "updateResponsiveLayout: Invalid header padding value"
                     << headerVerticalPadding;
        }
    }
}

void QtWalletUI::adjustButtonLayout() {
    // Responsive layout handled by the reusable wallet card component
}

void QtWalletUI::updateCardSizes() {
    // Card sizing handled by the reusable wallet card component
}

void QtWalletUI::fetchBTCPrice() {
    if (!m_priceFetcher) {
        return;
    }

    // Fetch price in background (this may take a moment)
    auto priceOpt = m_priceFetcher->GetBTCPrice();
    if (priceOpt.has_value()) {
        m_currentBTCPrice = priceOpt.value();
        updateUSDBalance();
    }
    // On failure, retain the last known price; zero means unavailable.
}

void QtWalletUI::fetchLTCPrice() {
    if (!m_priceFetcher) {
        return;
    }

    // Fetch LTC price using the generic GetCryptoPrice method
    auto priceDataOpt = m_priceFetcher->GetCryptoPrice("litecoin");
    if (priceDataOpt.has_value()) {
        m_currentLTCPrice = priceDataOpt.value().usd_price;
        updateUSDBalance();
    }
    // On failure, retain the last known price; zero means unavailable.
}

// PHASE 2: Fetch Ethereum price
void QtWalletUI::fetchETHPrice() {
    if (!m_priceFetcher) {
        return;
    }

    // Fetch ETH price using the generic GetCryptoPrice method
    auto priceDataOpt = m_priceFetcher->GetCryptoPrice("ethereum");
    if (priceDataOpt.has_value()) {
        m_currentETHPrice = priceDataOpt.value().usd_price;
        updateUSDBalance();
    }
    // On failure, retain the last known price; zero means unavailable.
}

// PHASE 2: Fetch all cryptocurrency prices
void QtWalletUI::fetchAllPrices() {
    if (!m_priceFetchWatcher || m_priceFetchWatcher->isRunning()) {
        return;
    }

    auto future = QtConcurrent::run([]() {
        try {
            PriceFetchResult result;
            PriceService::PriceFetcher fetcher;

            if (auto btcData = fetcher.GetCryptoPrice("bitcoin"); btcData.has_value()) {
                result.btcPrice = btcData->usd_price;
            }

            if (auto ltcData = fetcher.GetCryptoPrice("litecoin"); ltcData.has_value()) {
                result.ltcPrice = ltcData->usd_price;
            }

            if (auto ethData = fetcher.GetCryptoPrice("ethereum"); ethData.has_value()) {
                result.ethPrice = ethData->usd_price;
            }

            if (auto linkData = fetcher.GetCryptoPrice("link"); linkData.has_value()) {
                result.linkPrice = linkData->usd_price;
            }

            return result;
        } catch (const std::exception& e) {
            qDebug() << "Exception in fetchPrices:" << e.what();
            return PriceFetchResult{};
        } catch (...) {
            qDebug() << "Unknown exception in fetchPrices";
            return PriceFetchResult{};
        }
    });

    m_priceFetchWatcher->setFuture(future);
}

void QtWalletUI::updateUSDBalance() {
    // Early return if balance label doesn't exist yet
    if (!m_balanceLabel) {
        return;
    }

    // Always respect the visibility toggle, regardless of user state
    if (!m_balanceVisible) {
        m_balanceLabel->setText("••••••");
        return;
    }

    // Calculate total balance including BTC, LTC, ETH, and imported tokens.
    double btcBalance = 0.0;
    double ltcBalance = 0.0;
    double ethBalance = 0.0;
    double linkBalance = 0.0;
    double tokensUsdValue = 0.0;

    // Use real balance if not in mock mode
    if (!m_mockMode) {
        btcBalance = m_realBalanceBTC;
        ltcBalance = m_realBalanceLTC;
        ethBalance = m_realBalanceETH;
        linkBalance = m_realBalanceLINK;
        tokensUsdValue = m_cachedTokenUsdValue;
    }

    // Never present a valuation based on invented fallback prices.
    if ((btcBalance > 0.0 && m_currentBTCPrice <= 0.0) ||
        (ltcBalance > 0.0 && m_currentLTCPrice <= 0.0) ||
        (ethBalance > 0.0 && m_currentETHPrice <= 0.0) ||
        (linkBalance > 0.0 && m_currentLINKPrice <= 0.0)) {
        m_balanceLabel->setText("USD price unavailable");
        return;
    }

    const double totalUsdBalance = btcBalance * m_currentBTCPrice + ltcBalance * m_currentLTCPrice +
                                   ethBalance * m_currentETHPrice +
                                   linkBalance * m_currentLINKPrice + tokensUsdValue;
    m_balanceLabel->setText(QString("$%L1 USD").arg(totalUsdBalance, 0, 'f', 2));
}

void QtWalletUI::onPriceUpdateTimer() {
    // PHASE 2: This runs every 60 seconds to refresh both BTC and ETH prices
    fetchAllPrices();
}

void QtWalletUI::onPriceFetchFinished() {
    if (!m_priceFetchWatcher) {
        return;
    }

    PriceFetchResult result = m_priceFetchWatcher->result();
    if (result.btcPrice > 0.0) {
        m_currentBTCPrice = result.btcPrice;
    }
    if (result.ltcPrice > 0.0) {
        m_currentLTCPrice = result.ltcPrice;
    }
    if (result.ethPrice > 0.0) {
        m_currentETHPrice = result.ethPrice;
    }
    if (result.linkPrice > 0.0) {
        m_currentLINKPrice = result.linkPrice;
    }

    updateUSDBalance();
}

// === Real Wallet Integration Methods ===

void QtWalletUI::setWallet(WalletAPI::SimpleWallet* wallet) {
    m_wallet = wallet;
    // Fetch initial balance when wallet is set
    if (m_wallet && !m_currentAddress.isEmpty()) {
        fetchRealBalance();
    }
}

void QtWalletUI::setLitecoinWallet(WalletAPI::LitecoinWallet* ltcWallet) {
    m_litecoinWallet = ltcWallet;
    // Fetch initial balance when wallet is set
    if (m_litecoinWallet && !m_litecoinAddress.isEmpty()) {
        fetchRealBalance();
    }
}

void QtWalletUI::setLitecoinAddress(const QString& address) {
    m_litecoinAddress = address;
    // Fetch balance if wallet is already set
    if (m_litecoinWallet && !m_litecoinAddress.isEmpty()) {
        fetchRealBalance();
    }
}

// PHASE 1 FIX: Ethereum wallet initialization
void QtWalletUI::setEthereumWallet(WalletAPI::EthereumWallet* ethWallet) {
    m_ethereumWallet = ethWallet;
    // Fetch initial balance when wallet is set
    if (m_ethereumWallet && !m_ethereumAddress.isEmpty()) {
        fetchRealBalance();
    }

    if (m_ethereumWallet && m_tokenRepository && m_ethereumWalletCard && !m_tokenListWidget) {
        setupTokenManagement();
    }
}

void QtWalletUI::setEthereumAddress(const QString& address) {
    m_ethereumAddress = address;
    // Fetch balance if wallet is already set
    if (m_ethereumWallet && !m_ethereumAddress.isEmpty()) {
        fetchRealBalance();
    }
}

void QtWalletUI::fetchRealBalance() {
    const bool hasBitcoin = m_wallet && !m_currentAddress.isEmpty();
    const bool hasLitecoin = m_litecoinWallet && !m_litecoinAddress.isEmpty();
    const bool hasEthereum = m_ethereumWallet && !m_ethereumAddress.isEmpty();
    if (!hasBitcoin && !hasLitecoin && !hasEthereum) {
        return;
    }

    if (!m_balanceFetchWatcher) {
        return;
    }

    if (m_balanceFetchWatcher->isRunning()) {
        // Coalesce requests that arrive while an earlier fetch is in flight (e.g.,
        // when ETH, LTC, and BTC addresses are populated sequentially on login).
        m_balanceFetchPending = true;
        return;
    }
    m_balanceFetchPending = false;

    if (hasBitcoin) {
        setLoadingState(true, "Bitcoin");
    }
    if (hasLitecoin) {
        setLoadingState(true, "Litecoin");
    }
    if (hasEthereum) {
        setLoadingState(true, "Ethereum");
    }

    std::string address = m_currentAddress.toStdString();
    std::string litecoinAddress = m_litecoinAddress.toStdString();
    std::string ethereumAddress = m_ethereumAddress.toStdString();
    WalletAPI::SimpleWallet* wallet = m_wallet;
    WalletAPI::LitecoinWallet* litecoinWallet = m_litecoinWallet;
    WalletAPI::EthereumWallet* ethereumWallet = m_ethereumWallet;
    Repository::TokenRepository* tokenRepository = m_tokenRepository;
    int ethereumWalletId = getEthereumWalletId();
    double currentBtcPrice = m_currentBTCPrice;
    double currentEthPrice = m_currentETHPrice;
    const std::uint64_t generation = m_sessionGeneration;

    auto future = QtConcurrent::run([wallet, litecoinWallet, ethereumWallet, tokenRepository,
                                     address, litecoinAddress, ethereumAddress, ethereumWalletId,
                                     currentBtcPrice, currentEthPrice, generation]() {
        BalanceFetchResult result;
        result.generation = generation;

        if (wallet && !address.empty()) {
            try {
                uint64_t balanceSatoshis = wallet->GetBalance(address);
                result.btcBalance = wallet->ConvertSatoshisToBTC(balanceSatoshis);
                result.btcTransactions = wallet->GetTransactionHistory(address, 10);
                result.btcSuccess = true;
            } catch (const std::exception& e) {
                result.errorMessage = "Failed to fetch Bitcoin balance: " + std::string(e.what());
            }
        }

        if (litecoinWallet && !litecoinAddress.empty()) {
            try {
                uint64_t balanceLitoshis = litecoinWallet->GetBalance(litecoinAddress);
                result.ltcBalance = litecoinWallet->ConvertLitoshisToLTC(balanceLitoshis);
                result.ltcTransactions = litecoinWallet->GetTransactionHistory(litecoinAddress, 10);
                result.ltcSuccess = true;
            } catch (const std::exception& e) {
                if (result.errorMessage.empty()) {
                    result.errorMessage =
                        "Failed to fetch Litecoin balance: " + std::string(e.what());
                }
            }
        }

        if (ethereumWallet && !ethereumAddress.empty()) {
            try {
                result.ethBalance = ethereumWallet->GetBalance(ethereumAddress);
                result.ethTransactions = ethereumWallet->GetTransactionHistory(ethereumAddress, 10);
                result.ethSuccess = true;
            } catch (const std::exception& e) {
                if (result.errorMessage.empty()) {
                    result.errorMessage =
                        "Failed to fetch Ethereum balance: " + std::string(e.what());
                }
            }

            // LINK is a built-in ERC-20 wallet, independent of imported tokens.
            try {
                auto linkBalanceOpt =
                    ethereumWallet->GetTokenBalance(ethereumAddress, kLinkContractAddress);
                if (linkBalanceOpt.has_value()) {
                    const double rawBalance = std::stod(linkBalanceOpt.value());
                    const double formattedLink = rawBalance / std::pow(10.0, kLinkDecimals);
                    if (std::isfinite(formattedLink) && formattedLink >= 0.0) {
                        result.linkBalance = formattedLink;
                        result.linkSuccess = true;
                    }
                }
            } catch (const std::exception& e) {
                if (result.errorMessage.empty()) {
                    result.errorMessage = "Failed to fetch LINK balance: " + std::string(e.what());
                }
            }
        }

        if (tokenRepository && ethereumWallet && !ethereumAddress.empty() &&
            ethereumWalletId != -1) {
            auto tokensResult = tokenRepository->getTokensForWallet(ethereumWalletId);
            if (tokensResult.success) {
                PriceService::PriceFetcher priceFetcher;

                for (const auto& token : tokensResult.data) {
                    // LINK is rendered by its dedicated built-in card.
                    if (isLinkContract(QString::fromStdString(token.contract_address))) {
                        continue;
                    }
                    if (token.decimals < 0 || token.decimals > kMaxTokenDecimals) {
                        continue;
                    }

                    auto balanceOpt =
                        ethereumWallet->GetTokenBalance(ethereumAddress, token.contract_address);
                    if (!balanceOpt.has_value()) {
                        continue;
                    }

                    double rawBalance = 0.0;
                    try {
                        rawBalance = std::stod(balanceOpt.value());
                    } catch (const std::exception&) {
                        continue;
                    }

                    double formattedBalance = rawBalance / std::pow(10.0, token.decimals);
                    if (!std::isfinite(formattedBalance) || formattedBalance < 0.0) {
                        continue;
                    }

                    TokenBalanceUpdate balanceUpdate;
                    balanceUpdate.contractAddress = token.contract_address;
                    balanceUpdate.balanceText =
                        QString::number(formattedBalance, 'f', std::min(token.decimals, 8))
                            .toStdString();
                    balanceUpdate.success = true;
                    result.tokenBalances.push_back(std::move(balanceUpdate));

                    double tokenPriceUsd = 0.0;
                    std::string symbolUpper = token.symbol;
                    std::transform(symbolUpper.begin(), symbolUpper.end(), symbolUpper.begin(),
                                   [](unsigned char c) {
                                       return std::toupper(c);
                                   });

                    std::string symbolLower = token.symbol;
                    std::transform(symbolLower.begin(), symbolLower.end(), symbolLower.begin(),
                                   [](unsigned char c) {
                                       return std::tolower(c);
                                   });

                    if (auto priceData = priceFetcher.GetCryptoPrice(symbolLower);
                        priceData.has_value()) {
                        tokenPriceUsd = priceData->usd_price;
                    }

                    if (tokenPriceUsd <= 0.0) {
                        if (symbolUpper == "WBTC" && currentBtcPrice > 0.0) {
                            tokenPriceUsd = currentBtcPrice;
                        } else if (symbolUpper == "WETH" && currentEthPrice > 0.0) {
                            tokenPriceUsd = currentEthPrice;
                        }
                    }

                    result.tokenUsdValue += formattedBalance * tokenPriceUsd;
                }
            }
        }

        return result;
    });

    m_balanceFetchWatcher->setFuture(future);
}

void QtWalletUI::onBalanceUpdateTimer() {
    // Periodically refresh balance if we're in real wallet mode
    if (!m_mockMode && (m_wallet || m_litecoinWallet || m_ethereumWallet)) {
        fetchRealBalance();
    }
}

void QtWalletUI::onBalanceFetchFinished() {
    if (!m_balanceFetchWatcher) {
        return;
    }

    BalanceFetchResult result = m_balanceFetchWatcher->result();

    if (result.generation != m_sessionGeneration) {
        m_balanceFetchPending = false;
        // A new session became active while this fetch was in flight. Start a fresh
        // fetch for the new session instead of applying stale data.
        if (!m_sessionId.isEmpty()) {
            QTimer::singleShot(0, this, &QtWalletUI::fetchRealBalance);
        }
        return;
    }

    if (!result.errorMessage.empty()) {
        setErrorState(QString::fromStdString(result.errorMessage));
    }

    if (result.btcSuccess) {
        m_realBalanceBTC = sanitizeBalance(result.btcBalance);
        if (m_bitcoinWalletCard) {
            m_bitcoinWalletCard->setBalance(QString("%1 BTC").arg(m_realBalanceBTC, 0, 'f', 8));
            m_bitcoinWalletCard->setTransactionHistory(
                formatBitcoinTransactionHistory(result.btcTransactions));
        }
    }

    if (result.ltcSuccess) {
        m_realBalanceLTC = sanitizeBalance(result.ltcBalance);
        if (m_litecoinWalletCard) {
            m_litecoinWalletCard->setBalance(QString("%1 LTC").arg(m_realBalanceLTC, 0, 'f', 8));
            m_litecoinWalletCard->setTransactionHistory(
                formatBitcoinTransactionHistory(result.ltcTransactions));
        }
    }

    if (result.ethSuccess) {
        m_realBalanceETH = sanitizeBalance(result.ethBalance);
        if (m_ethereumWalletCard) {
            m_ethereumWalletCard->setBalance(QString("%1 ETH").arg(m_realBalanceETH, 0, 'f', 8));
            m_ethereumWalletCard->setTransactionHistory(formatEthereumTransactionHistory(
                result.ethTransactions, m_ethereumAddress.toStdString()));
        }
    }

    if (result.linkSuccess) {
        m_realBalanceLINK = sanitizeBalance(result.linkBalance);
        if (m_linkWalletCard) {
            m_linkWalletCard->setBalance(QString("%1 LINK").arg(m_realBalanceLINK, 0, 'f', 8));
        }
    }

    if (m_tokenListWidget && !result.tokenBalances.empty()) {
        for (const auto& update : result.tokenBalances) {
            QString contractAddress = QString::fromStdString(update.contractAddress);
            if (update.success) {
                m_tokenListWidget->updateTokenBalance(contractAddress,
                                                      QString::fromStdString(update.balanceText));
            } else {
                m_tokenListWidget->updateTokenBalance(contractAddress, "Error", "");
            }
        }
    }

    m_cachedTokenUsdValue = sanitizeBalance(result.tokenUsdValue);
    updateUSDBalance();

    if (m_wallet && !m_currentAddress.isEmpty()) {
        setLoadingState(false, "Bitcoin");
    }
    if (m_litecoinWallet && !m_litecoinAddress.isEmpty()) {
        setLoadingState(false, "Litecoin");
    }
    if (m_ethereumWallet && !m_ethereumAddress.isEmpty()) {
        setLoadingState(false, "Ethereum");
    }

    if (m_balanceFetchPending) {
        m_balanceFetchPending = false;
        QTimer::singleShot(0, this, &QtWalletUI::fetchRealBalance);
    }
}

void QtWalletUI::setRepositories(Repository::UserRepository* userRepo,
                                 Repository::WalletRepository* walletRepo) {
    m_userRepository = userRepo;
    m_walletRepository = walletRepo;
}

void QtWalletUI::setTokenRepository(Repository::TokenRepository* tokenRepo) {
    m_tokenRepository = tokenRepo;

    // Setup token management after repository is set
    if (m_tokenRepository && m_ethereumWallet && m_ethereumWalletCard && !m_tokenListWidget) {
        setupTokenManagement();
    }
}

void QtWalletUI::setCurrentUserId(int userId) {
    m_currentUserId = userId;
}

QtWalletUI::SendOperationResult QtWalletUI::sendRealTransaction(
    const QString& recipientAddress, uint64_t amountSatoshis, uint64_t feeSatoshis,
    const QString& password, const QString& fromAddress, int userId,
    Repository::WalletRepository* walletRepository, WalletAPI::SimpleWallet* wallet,
    std::uint64_t generation) {
    SendOperationResult output;
    output.generation = generation;
    if (!wallet || !walletRepository || userId < 0) {
        throw std::runtime_error("Wallet or repositories not properly initialized");
    }

    // Step 1: Retrieve and decrypt the user's seed phrase
    std::string passwordStd = password.toStdString();
    Crypto::SecureWipeGuard passwordGuard(passwordStd.empty() ? nullptr : passwordStd.data(),
                                          passwordStd.size());
    auto seedResult = walletRepository->retrieveDecryptedSeed(userId, passwordStd);
    if (!seedResult.success) {
        throw std::runtime_error("Failed to decrypt seed: " + seedResult.errorMessage);
    }
    auto mnemonicGuard = qScopeGuard([&seedResult]() {
        Crypto::SecureWipeMnemonic(seedResult.data);
    });

    // Step 2: Derive master key from seed
    std::array<uint8_t, 64> seed{};
    Crypto::SecureWipeGuard seedGuard(seed.data(), seed.size());
    if (!Crypto::BIP39_SeedFromMnemonic(seedResult.data, "", seed)) {
        throw std::runtime_error("Failed to derive seed from mnemonic");
    }

    Crypto::BIP32ExtendedKey masterKey;
    auto masterKeyGuard = qScopeGuard([&masterKey]() {
        Crypto::SecureWipeExtendedKey(masterKey);
    });
    if (!Crypto::BIP32_MasterKeyFromSeed(seed, masterKey)) {
        throw std::runtime_error("Failed to derive master key");
    }

    // Step 3: Derive the private key for the current address (testnet BIP44 path:
    // m/44'/1'/0'/0/0)
    Crypto::BIP32ExtendedKey addressKey;
    auto addressKeyGuard = qScopeGuard([&addressKey]() {
        Crypto::SecureWipeExtendedKey(addressKey);
    });
    if (!Crypto::BIP44_DeriveAddressKey(masterKey, 0, false, 0, addressKey, true)) {
        throw std::runtime_error("Failed to derive address key");
    }

    // Step 4: Get WIF private key
    std::string wifPrivateKey;
    auto wifGuard = qScopeGuard([&wifPrivateKey]() {
        Crypto::SecureWipeString(wifPrivateKey);
    });
    if (!Crypto::BIP32_GetWIF(addressKey, wifPrivateKey, true)) {
        throw std::runtime_error("Failed to get WIF private key");
    }

    // Step 5: Create private keys map for WalletAPI
    std::map<std::string, std::vector<uint8_t>> privateKeysMap;
    auto privateKeysMapGuard = qScopeGuard([&privateKeysMap]() {
        for (auto& entry : privateKeysMap) {
            Crypto::SecureWipeVector(entry.second);
        }
        privateKeysMap.clear();
    });
    std::string fromAddressStd = fromAddress.toStdString();

    // Convert WIF to raw private key bytes (WIF is base58 encoded, we need raw
    // bytes) For simplicity, we'll use the key directly from the extended key
    std::vector<uint8_t> privateKeyBytes(addressKey.key.begin(), addressKey.key.end());
    auto privateKeyGuard = qScopeGuard([&privateKeyBytes]() {
        Crypto::SecureWipeVector(privateKeyBytes);
    });
    privateKeysMap[fromAddressStd] = privateKeyBytes;

    // Step 6: Prepare addresses
    std::vector<std::string> fromAddresses = {fromAddressStd};
    std::string toAddress = recipientAddress.toStdString();

    // Step 7: Send the transaction using WalletAPI
    WalletAPI::SendTransactionResult result =
        wallet->SendFunds(fromAddresses, toAddress, amountSatoshis, privateKeysMap, feeSatoshis);

    // Step 8: Handle result
    if (!result.success) {
        throw std::runtime_error("Transaction failed: " + result.error_message);
    }

    output.success = true;
    output.successMessage =
        QString(
            "Transaction broadcast successfully!\n\n"
            "Transaction Hash:\n%1\n\n"
            "Amount: %2 BTC\n"
            "Fee: %3 BTC\n\n"
            "The transaction will appear in your history once confirmed.")
            .arg(QString::fromStdString(result.transaction_hash))
            .arg(static_cast<double>(amountSatoshis) / 100000000.0, 0, 'f', 8)
            .arg(static_cast<double>(result.total_fees) / 100000000.0, 0, 'f', 8);

    // Sensitive material is wiped by the RAII guards above on every path.
    return output;
}

QtWalletUI::SendOperationResult QtWalletUI::sendRealTokenTransaction(
    const QString& recipientAddress, const QString& contractAddress, const QString& amountRaw,
    const QString& gasPriceGwei, uint64_t gasLimit, const QString& password,
    const QString& fromAddress, int userId, Repository::WalletRepository* walletRepository,
    WalletAPI::EthereumWallet* wallet, const QString& tokenSymbol, const QString& displayAmount,
    std::uint64_t generation) {
    SendOperationResult output;
    output.generation = generation;

    if (!wallet || !walletRepository || userId < 0) {
        throw std::runtime_error("Wallet or repositories not properly initialized");
    }
    if (amountRaw.isEmpty() || contractAddress.isEmpty()) {
        throw std::runtime_error("Invalid token amount or contract address");
    }

    std::string passwordStd = password.toStdString();
    Crypto::SecureWipeGuard passwordGuard(passwordStd.empty() ? nullptr : passwordStd.data(),
                                          passwordStd.size());

    std::vector<uint8_t> privateKeyBytes =
        derivePrivateKeyForAddress(fromAddress, password, walletRepository, userId);
    auto privateKeyGuard = qScopeGuard([&privateKeyBytes]() {
        Crypto::SecureWipeVector(privateKeyBytes);
    });

    QString privateKeyHex;
    auto privateKeyHexGuard = qScopeGuard([&privateKeyHex]() {
        privateKeyHex.fill(QChar('\0'));
        privateKeyHex.clear();
    });
    for (uint8_t byte : privateKeyBytes) {
        privateKeyHex += QString("%1").arg(byte, 2, 16, QChar('0'));
    }

    std::string privateKeyStd = privateKeyHex.toStdString();
    Crypto::SecureWipeGuard privateKeyStdGuard(privateKeyStd.data(), privateKeyStd.size());

    auto result = wallet->SendToken(fromAddress.toStdString(), contractAddress.toStdString(),
                                    recipientAddress.toStdString(), amountRaw.toStdString(),
                                    privateKeyStd, gasPriceGwei.toStdString(), gasLimit);
    if (!result.success) {
        throw std::runtime_error("Transaction failed: " + result.error_message);
    }

    output.success = true;
    output.successMessage = QString(
                                "Transaction sent successfully!\n\n"
                                "Transaction Hash:\n%1\n\n"
                                "Amount: %2 %3\n"
                                "Gas Fee: %4 ETH\n\n"
                                "You can track this transaction on Etherscan.")
                                .arg(QString::fromStdString(result.transaction_hash))
                                .arg(displayAmount)
                                .arg(tokenSymbol)
                                .arg(QString::number(result.total_cost_eth, 'f', 8));
    return output;
}

std::vector<uint8_t> QtWalletUI::derivePrivateKeyForAddress(
    const QString& address, const QString& password, Repository::WalletRepository* walletRepository,
    int userId) {
    if (!walletRepository || userId < 0) {
        throw std::runtime_error("Wallet repository not properly initialized");
    }

    // Step 1: Retrieve and decrypt the user's seed phrase
    std::string passwordStd = password.toStdString();
    Crypto::SecureWipeGuard passwordGuard(passwordStd.empty() ? nullptr : passwordStd.data(),
                                          passwordStd.size());
    auto seedResult = walletRepository->retrieveDecryptedSeed(userId, passwordStd);
    if (!seedResult.success) {
        throw std::runtime_error("Failed to decrypt seed: " + seedResult.errorMessage);
    }
    auto mnemonicGuard = qScopeGuard([&seedResult]() {
        Crypto::SecureWipeMnemonic(seedResult.data);
    });

    // Step 2: Derive master key from seed
    std::array<uint8_t, 64> seed{};
    Crypto::SecureWipeGuard seedGuard(seed.data(), seed.size());
    if (!Crypto::BIP39_SeedFromMnemonic(seedResult.data, "", seed)) {
        throw std::runtime_error("Failed to derive seed from mnemonic");
    }

    Crypto::BIP32ExtendedKey masterKey;
    auto masterKeyGuard = qScopeGuard([&masterKey]() {
        Crypto::SecureWipeExtendedKey(masterKey);
    });
    if (!Crypto::BIP32_MasterKeyFromSeed(seed, masterKey)) {
        throw std::runtime_error("Failed to derive master key");
    }

    // Step 3: Determine chain type based on address format
    bool isEthereum = address.startsWith("0x");
    bool isLitecoin =
        address.startsWith("L") || address.startsWith("M") || address.startsWith("ltc1");

    Crypto::BIP32ExtendedKey addressKey;
    auto addressKeyGuard = qScopeGuard([&addressKey]() {
        Crypto::SecureWipeExtendedKey(addressKey);
    });
    if (isEthereum) {
        // Ethereum BIP44 path: m/44'/60'/0'/0/0
        if (!Crypto::BIP44_DeriveEthereumAddressKey(masterKey, 0, false, 0, addressKey)) {
            throw std::runtime_error("Failed to derive Ethereum address key");
        }
    } else if (isLitecoin) {
        // Litecoin BIP44 path: m/44'/2'/0'/0/0
        // Use derive path directly for specific coin type 2
        std::string path = "m/44'/2'/0'/0/0";
        if (!Crypto::BIP32_DerivePath(masterKey, path, addressKey)) {
            throw std::runtime_error("Failed to derive Litecoin address key");
        }
    } else {
        // Bitcoin
        bool isSegWit = address.startsWith("bc1") || address.startsWith("tb1");
        if (isSegWit) {
            // Bitcoin BIP84 path: m/84'/0'/0'/0/0 (mainnet) or m/84'/1'/0'/0/0 (testnet)
            if (!Crypto::BIP84_DeriveAddressKey(masterKey, 0, false, 0, addressKey, true)) {
                throw std::runtime_error("Failed to derive Bitcoin SegWit address key");
            }
        } else {
            // Bitcoin BIP44 path: m/44'/0'/0'/0/0 (mainnet) or m/44'/1'/0'/0/0 (testnet)
            if (!Crypto::BIP44_DeriveAddressKey(masterKey, 0, false, 0, addressKey, true)) {
                throw std::runtime_error("Failed to derive Bitcoin address key");
            }
        }
    }

    // Step 4: Extract private key bytes
    std::vector<uint8_t> privateKeyBytes(addressKey.key.begin(), addressKey.key.end());

    return privateKeyBytes;
}

// PHASE 2: Loading and error state management

void QtWalletUI::setLoadingState(bool loading, const QString& chain) {
    if (chain.toLower() == "bitcoin" || chain.toLower() == "btc") {
        m_isLoadingBTC = loading;
    } else if (chain.toLower() == "litecoin" || chain.toLower() == "ltc") {
        m_isLoadingLTC = loading;
    } else if (chain.toLower() == "ethereum" || chain.toLower() == "eth") {
        m_isLoadingETH = loading;
    }

    clearErrorState();
    updateStatusLabel();
}

void QtWalletUI::setErrorState(const QString& errorMessage) {
    m_lastErrorMessage = errorMessage;
    m_isLoadingBTC = false;
    m_isLoadingLTC = false;
    m_isLoadingETH = false;
    updateStatusLabel();
}

void QtWalletUI::clearErrorState() {
    m_lastErrorMessage.clear();
    updateStatusLabel();
}

void QtWalletUI::updateStatusLabel() {
    if (!m_statusLabel) {
        return;
    }

    QString statusText;
    QString styleClass;

    // Check for errors first
    if (!m_lastErrorMessage.isEmpty()) {
        statusText = "⚠️ " + m_lastErrorMessage;
        styleClass = "error";
        m_statusLabel->setVisible(true);
    }
    // Check for loading states
    else if (m_isLoadingBTC && m_isLoadingLTC && m_isLoadingETH) {
        statusText = "Loading Bitcoin, Litecoin, and Ethereum balances...";
        styleClass = "loading";
        m_statusLabel->setVisible(true);
    } else if (m_isLoadingBTC && m_isLoadingLTC) {
        statusText = "Loading Bitcoin and Litecoin balances...";
        styleClass = "loading";
        m_statusLabel->setVisible(true);
    } else if (m_isLoadingBTC && m_isLoadingETH) {
        statusText = "Loading Bitcoin and Ethereum balances...";
        styleClass = "loading";
        m_statusLabel->setVisible(true);
    } else if (m_isLoadingLTC && m_isLoadingETH) {
        statusText = "Loading Litecoin and Ethereum balances...";
        styleClass = "loading";
        m_statusLabel->setVisible(true);
    } else if (m_isLoadingBTC) {
        statusText = "Loading Bitcoin balance...";
        styleClass = "loading";
        m_statusLabel->setVisible(true);
    } else if (m_isLoadingLTC) {
        statusText = "Loading Litecoin balance...";
        styleClass = "loading";
        m_statusLabel->setVisible(true);
    } else if (m_isLoadingETH) {
        statusText = "Loading Ethereum balance...";
        styleClass = "loading";
        m_statusLabel->setVisible(true);
    }
    // No status to show
    else {
        m_statusLabel->setVisible(false);
        return;
    }

    m_statusLabel->setText(statusText);

    // Apply styling based on state
    if (m_themeManager) {
        QColor textColor, bgColor;
        if (styleClass == "error") {
            textColor = m_themeManager->errorColor();
            bgColor = m_themeManager->lightError();
        } else {
            textColor = m_themeManager->textColor();
            bgColor = m_themeManager->backgroundColor();
        }

        m_statusLabel->setStyleSheet(QString("QLabel {"
                                             "  color: %1;"
                                             "  background-color: %2;"
                                             "  padding: 8px;"
                                             "  border-radius: 4px;"
                                             "  font-size: 12px;"
                                             "}")
                                         .arg(textColor.name())
                                         .arg(bgColor.name()));
    }
}

// PHASE 3: Transaction history formatting helpers

QString QtWalletUI::formatBitcoinTransactionHistory(const std::vector<std::string>& txHashes) {
    if (txHashes.empty()) {
        return "No transactions yet.<br><br>Send testnet Bitcoin to your address "
               "to see it appear "
               "here!";
    }

    QString historyHtml;
    historyHtml += "<div style='font-size: 12px;'>";
    historyHtml += QString("<b>Recent Transactions</b> (%1 total)<br><br>").arg(txHashes.size());

    int count = 0;
    for (const auto& txHash : txHashes) {
        if (count >= 5)
            break;  // Show only first 5 transactions

        QString shortHash = QString::fromStdString(txHash).left(16) + "...";
        historyHtml += QString(
                           "<div style='margin-bottom: 12px; padding: 8px; background: "
                           "rgba(128,128,128,0.1); "
                           "border-radius: 4px;'>"
                           "<b>TX:</b> <span style='font-family: monospace;'>%1</span><br>"
                           "<span style='font-size: 10px; color: #666;'>Tap to view on "
                           "block explorer</span>"
                           "</div>")
                           .arg(shortHash);

        count++;
    }

    if (txHashes.size() > 5) {
        historyHtml += QString("<br><i>... and %1 more transactions</i>").arg(txHashes.size() - 5);
    }

    historyHtml += "</div>";
    return historyHtml;
}

QString QtWalletUI::formatEthereumTransactionHistory(
    const std::vector<EthereumService::Transaction>& txs, const std::string& userAddress) {
    if (txs.empty()) {
        return "No transactions yet.<br><br>Send Ethereum to your address to see "
               "it appear here!";
    }

    QString historyHtml;
    historyHtml += "<div style='font-size: 12px;'>";
    historyHtml += QString("<b>Recent Transactions</b> (%1 total)<br><br>").arg(txs.size());

    int count = 0;
    const QString userAddressQString = QString::fromStdString(userAddress);
    for (const auto& tx : txs) {
        if (count >= 5)
            break;  // Show only first 5 transactions

        // Ethereum addresses are hexadecimal and may use different EIP-55 casing.
        const bool received =
            QString::fromStdString(tx.to).compare(userAddressQString, Qt::CaseInsensitive) == 0;
        QString type = received ? "Received" : "Sent";
        QString typeColor = received ? m_themeManager->positiveColor().name()  // Green for received
                                     : m_themeManager->negativeColor().name();  // Red for sent
        QString statusIcon = tx.is_error ? "❌" : "✅";
        QString shortHash = QString::fromStdString(tx.hash).left(16) + "...";

        historyHtml += QString(
                           "<div style='margin-bottom: 12px; padding: 8px; background: "
                           "rgba(128,128,128,0.1); border-radius: 4px;'>"
                           "<b style='color: %1;'>%2:</b> %3 ETH %4<br>"
                           "<span style='font-family: monospace; font-size: "
                           "10px;'>%5</span><br>"
                           "<span style='font-size: 10px; color: #666;'>Block: %6</span>"
                           "</div>")
                           .arg(typeColor)
                           .arg(type)
                           .arg(tx.value_eth, 0, 'f', 6)
                           .arg(statusIcon)
                           .arg(shortHash)
                           .arg(QString::fromStdString(tx.block_number));

        count++;
    }

    if (txs.size() > 5) {
        historyHtml += QString("<br><i>... and %1 more transactions</i>").arg(txs.size() - 5);
    }

    historyHtml += "</div>";
    return historyHtml;
}
void QtWalletUI::setSessionId(const QString& sessionId) {
    if (sessionId != m_sessionId) {
        ++m_sessionGeneration;
    }
    m_sessionId = sessionId;
}

void QtWalletUI::clearSessionData() {
    ++m_sessionGeneration;
    m_sessionId.clear();
    m_currentUserId = -1;
    m_currentUsername.clear();
    m_currentAddress.clear();
    m_litecoinAddress.clear();
    m_ethereumAddress.clear();

    m_realBalanceBTC = 0.0;
    m_realBalanceLTC = 0.0;
    m_realBalanceETH = 0.0;
    m_realBalanceLINK = 0.0;
    m_cachedTokenUsdValue = 0.0;
    m_lastManualRefresh = QDateTime();
    m_isLoadingBTC = false;
    m_isLoadingLTC = false;
    m_isLoadingETH = false;
    m_balanceFetchPending = false;
    m_lastErrorMessage.clear();

    if (m_bitcoinWalletCard) {
        m_bitcoinWalletCard->setBalance("0.00000000 BTC");
        m_bitcoinWalletCard->setTransactionHistory("No transactions yet.");
    }
    if (m_litecoinWalletCard) {
        m_litecoinWalletCard->setBalance("0.00000000 LTC");
        m_litecoinWalletCard->setTransactionHistory("No transactions yet.");
    }
    if (m_ethereumWalletCard) {
        m_ethereumWalletCard->setBalance("0.00000000 ETH");
        m_ethereumWalletCard->setTransactionHistory("No transactions yet.");
    }
    if (m_linkWalletCard) {
        m_linkWalletCard->setBalance("0.00000000 LINK");
        m_linkWalletCard->setTransactionHistory("No transactions yet.");
    }
    if (m_usdtWalletCard) {
        m_usdtWalletCard->setBalance("0.00 USDT");
        m_usdtWalletCard->setTransactionHistory("No transactions yet.");
    }
    if (m_usdcWalletCard) {
        m_usdcWalletCard->setBalance("0.00 USDC");
        m_usdcWalletCard->setTransactionHistory("No transactions yet.");
    }
    if (m_daiWalletCard) {
        m_daiWalletCard->setBalance("0.00 DAI");
        m_daiWalletCard->setTransactionHistory("No transactions yet.");
    }
    if (m_tokenListWidget) {
        m_tokenListWidget->clearTokens();
    }

    updateStatusLabel();
    updateUSDBalance();
}

double QtWalletUI::calculateTotalTokenUSDValue() {
    double total = 0.0;

    if (!m_tokenListWidget) {
        return total;
    }

    // Access token cards through public interface
    // Since we can't directly access private members, we'll use the data from the
    // database and calculate USD values based on token prices

    int ethereumWalletId = getEthereumWalletId();
    if (ethereumWalletId == -1) {
        return total;
    }

    if (!m_tokenRepository) {
        return total;
    }

    // Get tokens for wallet
    auto tokensResult = m_tokenRepository->getTokensForWallet(ethereumWalletId);
    if (!tokensResult.success) {
        return total;
    }

    // For now, we'll use a simplified approach since token USD values aren't
    // stored In a real implementation, you would fetch token prices from an API
    // For demonstration, we'll use placeholder values
    for (const auto& token : tokensResult.data) {
        if (isLinkContract(QString::fromStdString(token.contract_address))) {
            continue;
        }

        // Fetch token balance from blockchain
        if (m_ethereumWallet && !m_ethereumAddress.isEmpty()) {
            auto balanceOpt = m_ethereumWallet->GetTokenBalance(m_ethereumAddress.toStdString(),
                                                                token.contract_address);

            if (balanceOpt.has_value()) {
                QString rawBalance = QString::fromStdString(balanceOpt.value());
                double balanceValue = rawBalance.toDouble();

                // Apply decimals formatting
                double formattedBalance = balanceValue / std::pow(10.0, token.decimals);

                // Try to get real token price from price fetcher
                double tokenPriceUSD = 0.0;
                QString symbolUpper = QString::fromStdString(token.symbol).toUpper();

                if (m_priceFetcher) {
                    // Try to get price for this token symbol
                    auto priceDataOpt =
                        m_priceFetcher->GetCryptoPrice(symbolUpper.toLower().toStdString());
                    if (priceDataOpt.has_value()) {
                        tokenPriceUSD = priceDataOpt.value().usd_price;
                    }
                }

                // Wrapped assets may use a successfully fetched underlying price.
                // Otherwise leave the value unknown rather than inventing a price.
                if (tokenPriceUSD <= 0.0) {
                    if (symbolUpper == "WBTC" && m_currentBTCPrice > 0.0) {
                        tokenPriceUSD = m_currentBTCPrice;
                    } else if (symbolUpper == "WETH" && m_currentETHPrice > 0.0) {
                        tokenPriceUSD = m_currentETHPrice;
                    }
                }

                double tokenValueUSD = formattedBalance * tokenPriceUSD;
                total += tokenValueUSD;
            }
        }
    }

    return total;
}
