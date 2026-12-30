#include "QtExpandableWalletCard.h"
#include "QtThemeManager.h"
#include "QtTokenListWidget.h"
#include <qglobal.h>
#include <QDebug>
#include <QEvent>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QSizePolicy>

QtExpandableWalletCard::QtExpandableWalletCard(QtThemeManager* themeManager, QWidget* parent)
    : QFrame(parent),
      m_themeManager(themeManager),
      m_networkManager(new QNetworkAccessManager(this)),
      m_collapsedHeader(nullptr),
      m_cryptoLogo(nullptr),
      m_cryptoName(nullptr),
      m_balanceLabel(nullptr),
      m_expandIndicator(nullptr),
      m_expandedContent(nullptr),
      m_sendButton(nullptr),
      m_receiveButton(nullptr),
      m_tokenListWidget(nullptr),
      m_historyHeader(nullptr),
      m_historyTitleLabel(nullptr),
      m_historyExpandIndicator(nullptr),
      m_historyContent(nullptr),
      m_historyText(nullptr),
      m_expandAnimation(nullptr),
      m_historyExpandAnimation(nullptr),
      m_isExpanded(false),
      m_isHistoryExpanded(false),
      m_cryptoSymbol(),
      m_iconCandidates(),
      m_iconCandidateIndex(0),
      m_iconRequestId(0) {
    setupUI();

    // The expanded content is revealed by animating its maximum height. The
    // surrounding layouts pick up every step, so the card and its scroll area
    // grow and shrink along with it.
    m_expandAnimation = new QPropertyAnimation(m_expandedContent, "maximumHeight", this);
    m_expandAnimation->setDuration(EXPAND_DURATION);
    m_expandAnimation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_expandAnimation, &QPropertyAnimation::finished, this,
            &QtExpandableWalletCard::onExpandAnimationFinished);

    m_historyExpandAnimation = new QPropertyAnimation(m_historyContent, "maximumHeight", this);
    m_historyExpandAnimation->setDuration(EXPAND_DURATION);
    m_historyExpandAnimation->setEasingCurve(QEasingCurve::OutCubic);
    connect(m_historyExpandAnimation, &QPropertyAnimation::finished, this,
            &QtExpandableWalletCard::onHistoryExpandAnimationFinished);

    applyTheme();

    if (m_networkManager) {
        connect(m_networkManager, &QNetworkAccessManager::finished, this,
                &QtExpandableWalletCard::onIconDownloaded);
    }

    // Register for visibility-aware theme updates (deferred while wallet page is hidden)
    if (m_themeManager) {
        m_themeManager->registerThemedWidget(this, [this]() {
            onThemeChanged();
        });
    }
}

void QtExpandableWalletCard::setupUI() {
    setProperty("class", "card");
    setObjectName("expandableWalletCard");

    QVBoxLayout* mainLayout = new QVBoxLayout(this);
    if (m_themeManager) {
        mainLayout->setContentsMargins(m_themeManager->spacing(6), m_themeManager->spacing(6),
                                       m_themeManager->spacing(6), m_themeManager->spacing(6));
    }
    mainLayout->setSpacing(0);

    // Collapsed header (clickable)
    m_collapsedHeader = new QWidget(this);
    m_collapsedHeader->setObjectName("walletButton");
    m_collapsedHeader->setCursor(Qt::PointingHandCursor);
    m_collapsedHeader->installEventFilter(this);

    QHBoxLayout* collapsedLayout = new QHBoxLayout(m_collapsedHeader);
    if (m_themeManager) {
        collapsedLayout->setContentsMargins(
            m_themeManager->spacing(5), m_themeManager->compactSpacing(),
            m_themeManager->spacing(5), m_themeManager->compactSpacing());
        collapsedLayout->setSpacing(m_themeManager->standardSpacing());
    }

    // Crypto logo container with background (circular)
    QWidget* logoContainer = new QWidget(m_collapsedHeader);
    logoContainer->setObjectName("logoContainer");
    logoContainer->setFixedSize(48, 48);

    QHBoxLayout* logoLayout = new QHBoxLayout(logoContainer);
    logoLayout->setContentsMargins(0, 0, 0, 0);
    logoLayout->setAlignment(Qt::AlignCenter);

    m_cryptoLogo = new QLabel("₿", logoContainer);
    m_cryptoLogo->setObjectName("cryptoLogo");
    m_cryptoLogo->setAlignment(Qt::AlignCenter);
    m_cryptoLogo->setScaledContents(false);
    logoLayout->addWidget(m_cryptoLogo);

    collapsedLayout->addWidget(logoContainer);

    // Balance container
    QWidget* balanceContainer = new QWidget(m_collapsedHeader);
    balanceContainer->setObjectName("balanceContainer");
    balanceContainer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    QVBoxLayout* balanceLayout = new QVBoxLayout(balanceContainer);
    balanceLayout->setContentsMargins(0, 0, 0, 0);
    balanceLayout->setSpacing(2);

    m_cryptoName = new QLabel("BITCOIN", balanceContainer);
    m_cryptoName->setObjectName("cryptoName");
    m_cryptoName->setMinimumWidth(0);
    m_cryptoName->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    balanceLayout->addWidget(m_cryptoName);

    m_balanceLabel = new QLabel("0.00000000 BTC", balanceContainer);
    m_balanceLabel->setObjectName("balanceAmount");
    m_balanceLabel->setMinimumWidth(0);
    m_balanceLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    balanceLayout->addWidget(m_balanceLabel);

    collapsedLayout->addWidget(balanceContainer, 1);

    // Expand indicator
    m_expandIndicator = new QLabel("⌄", m_collapsedHeader);
    m_expandIndicator->setObjectName("expandIndicator");
    collapsedLayout->addWidget(m_expandIndicator);

    mainLayout->addWidget(m_collapsedHeader);

    // Expanded content
    m_expandedContent = new QWidget(this);
    m_expandedContent->setObjectName("expandedCard");
    // The content is revealed by clamping its height, so it must be exactly as
    // tall as its own layout asks for. The default policy lets the surrounding
    // layouts squeeze it below its natural height (the reveal then stalls) or
    // stretch the card while the content is clamped (the header then stretches).
    m_expandedContent->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_expandedContent->setVisible(false);

    QVBoxLayout* expandedLayout = new QVBoxLayout(m_expandedContent);
    expandedLayout->setContentsMargins(25, 20, 25, 25);
    expandedLayout->setSpacing(20);

    // Action buttons
    QHBoxLayout* actionsLayout = new QHBoxLayout();
    actionsLayout->setSpacing(15);

    m_sendButton = new QPushButton("Send", m_expandedContent);
    m_sendButton->setObjectName("actionButton");
    m_sendButton->setCursor(Qt::PointingHandCursor);
    connect(m_sendButton, &QPushButton::clicked, this, &QtExpandableWalletCard::sendRequested);

    m_receiveButton = new QPushButton("Receive", m_expandedContent);
    m_receiveButton->setObjectName("actionButton");
    m_receiveButton->setCursor(Qt::PointingHandCursor);
    connect(m_receiveButton, &QPushButton::clicked, this,
            &QtExpandableWalletCard::receiveRequested);

    actionsLayout->addWidget(m_sendButton);
    actionsLayout->addWidget(m_receiveButton);
    expandedLayout->addLayout(actionsLayout);

    // Token list section (for Ethereum wallet)
    if (m_themeManager) {
        m_tokenListWidget = new QtTokenListWidget(m_themeManager, m_expandedContent);
        m_tokenListWidget->setMaximumHeight(300);
        m_tokenListWidget->hide();
        expandedLayout->addWidget(m_tokenListWidget);
    }

    // Transaction history section (collapsible; starts unexpanded)
    QWidget* historySection = new QWidget(m_expandedContent);
    historySection->setObjectName("historySection");
    QVBoxLayout* historyLayout = new QVBoxLayout(historySection);
    historyLayout->setContentsMargins(8, 8, 8, 8);
    historyLayout->setSpacing(0);

    m_historyHeader = new QWidget(historySection);
    m_historyHeader->setObjectName("historyHeader");
    m_historyHeader->setCursor(Qt::PointingHandCursor);
    m_historyHeader->installEventFilter(this);

    QHBoxLayout* historyHeaderLayout = new QHBoxLayout(m_historyHeader);
    historyHeaderLayout->setContentsMargins(8, 6, 8, 6);
    historyHeaderLayout->setSpacing(8);

    m_historyTitleLabel = new QLabel("Transaction History", m_historyHeader);
    m_historyTitleLabel->setObjectName("historyTitle");
    historyHeaderLayout->addWidget(m_historyTitleLabel);

    historyHeaderLayout->addStretch(1);

    m_historyExpandIndicator = new QLabel("⌄", m_historyHeader);
    m_historyExpandIndicator->setObjectName("historyExpandIndicator");
    historyHeaderLayout->addWidget(m_historyExpandIndicator);

    historyLayout->addWidget(m_historyHeader);

    m_historyContent = new QWidget(historySection);
    m_historyContent->setObjectName("historyContent");
    // Same height-clamping reveal pattern as m_expandedContent so the parent
    // card and scroll area grow and shrink smoothly with the transaction history.
    m_historyContent->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    m_historyContent->setVisible(false);

    QVBoxLayout* historyContentLayout = new QVBoxLayout(m_historyContent);
    historyContentLayout->setContentsMargins(4, 10, 4, 4);
    historyContentLayout->setSpacing(0);

    m_historyText = new QTextEdit(m_historyContent);
    m_historyText->setReadOnly(true);
    m_historyText->setObjectName("historyText");
    m_historyText->setMinimumHeight(150);
    m_historyText->setHtml("No transactions yet.");
    historyContentLayout->addWidget(m_historyText);

    historyLayout->addWidget(m_historyContent);

    expandedLayout->addWidget(historySection);

    mainLayout->addWidget(m_expandedContent);
}

void QtExpandableWalletCard::setCryptocurrency(const QString& name, const QString& symbol,
                                               const QString& logoText) {
    if (m_cryptoName) {
        m_cryptoName->setText(name.toUpper());
    }
    m_cryptoSymbol = symbol;

    // Download crypto icon
    QString iconUrl = getCryptoIconUrl(symbol);

    // Set placeholder while loading (use theme color)
    if (m_cryptoLogo && m_themeManager) {
        m_cryptoLogo->clear();
        QColor placeholderColor = m_themeManager->secondaryColor();
        placeholderColor.setAlpha(25);  // 10% opacity
        m_cryptoLogo->setStyleSheet(QString("border-radius: 24px; background-color: %1;")
                                        .arg(placeholderColor.name(QColor::HexArgb)));
    }

    setIconCandidates({iconUrl});
}

void QtExpandableWalletCard::setIcon(const QPixmap& pixmap) {
    if (pixmap.isNull()) {
        return;
    }

    // Invalidate any in-flight icon download so it cannot overwrite this icon.
    ++m_iconRequestId;
    m_iconCandidates.clear();
    m_iconCandidateIndex = 0;

    applyIconPixmap(pixmap);
}

void QtExpandableWalletCard::setIconCandidates(const QStringList& urls) {
    ++m_iconRequestId;
    m_iconCandidates = urls;
    m_iconCandidateIndex = 0;

    if (m_iconCandidates.isEmpty()) {
        setFallbackIcon();
        return;
    }

    startIconDownload(m_iconCandidates.at(m_iconCandidateIndex));
}

void QtExpandableWalletCard::startIconDownload(const QString& url) {
    if (!m_networkManager || url.trimmed().isEmpty()) {
        ++m_iconCandidateIndex;
        if (m_iconCandidateIndex < m_iconCandidates.size()) {
            startIconDownload(m_iconCandidates.at(m_iconCandidateIndex));
        } else {
            setFallbackIcon();
        }
        return;
    }

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, "CriptoGualet/1.0");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = m_networkManager->get(request);
    if (reply) {
        reply->setProperty("iconRequestId", m_iconRequestId);
    }
}

void QtExpandableWalletCard::applyIconPixmap(const QPixmap& pixmap) {
    if (!m_cryptoLogo || pixmap.isNull()) {
        return;
    }

    // Get device pixel ratio for high DPI support
    qreal dpr = devicePixelRatioF();
    int iconSize = 48;  // Display size in logical pixels

    // Calculate the target size in device pixels for crisp rendering
    int targetSize = qRound(iconSize * dpr);

    // Create a high-quality scaled pixmap using QImage for better interpolation
    QImage sourceImage = pixmap.toImage();

    // Scale using high-quality bilinear/bicubic interpolation
    QImage scaledImage = sourceImage.scaled(targetSize, targetSize, Qt::KeepAspectRatio,
                                            Qt::SmoothTransformation);

    // Convert back to pixmap and set device pixel ratio
    QPixmap scaledPixmap = QPixmap::fromImage(scaledImage);
    scaledPixmap.setDevicePixelRatio(dpr);

    m_cryptoLogo->setPixmap(scaledPixmap);
    m_cryptoLogo->setStyleSheet("background: transparent; border: none;");
}

void QtExpandableWalletCard::setBalance(const QString& balance) {
    if (m_balanceLabel) {
        m_balanceLabel->setText(balance);
    }
}

void QtExpandableWalletCard::setTransactionHistory(const QString& historyHtml) {
    if (m_historyText) {
        m_historyText->setHtml(historyHtml);
    }
}

void QtExpandableWalletCard::setTokenListWidget(QtTokenListWidget* tokenListWidget) {
    // If there's an old token list widget, remove and delete it.
    if (m_tokenListWidget) {
        if (m_expandedContent && m_expandedContent->layout()) {
            m_expandedContent->layout()->removeWidget(m_tokenListWidget);
        }
        m_tokenListWidget->deleteLater();
    }

    m_tokenListWidget = tokenListWidget;

    if (m_tokenListWidget) {
        if (m_expandedContent) {
            QVBoxLayout* expandedLayout = qobject_cast<QVBoxLayout*>(m_expandedContent->layout());
            if (expandedLayout) {
                // Insert the token list widget after the actions layout.
                expandedLayout->insertWidget(1, m_tokenListWidget);
                m_tokenListWidget->show();
            }
        }
    }
}

QString QtExpandableWalletCard::getCryptoIconUrl(const QString& symbol) {
    // Use CoinGecko assets API
    // Format: https://assets.coingecko.com/coins/images/{id}/large/{coin}.png
    static const QMap<QString, QString> symbolToImagePath = {
        {"BTC", "1/large/bitcoin.png"},
        {"LTC", "2/large/litecoin.png"},
        {"ETH", "279/large/ethereum.png"},
        {"USDT", "325/large/tether.png"},
        {"BNB", "825/large/binance-coin-logo.png"},
        {"SOL", "4128/large/solana.png"},
        {"USDC", "6319/large/usd-coin.png"},
        {"DAI", "9956/large/Badge_Dai.png"},
        {"XRP", "44/large/xrp.png"},
        {"DOGE", "5/large/dogecoin.png"},
        {"ADA", "975/large/cardano.png"},
        {"TRX", "1094/large/tron-logo.png"},
        {"AVAX", "12559/large/Avalanche_Circle_RedWhite_Trans.png"},
        {"SHIB", "11939/large/shiba.png"},
        {"DOT", "12171/large/polkadot.png"},
        {"LINK", "877/large/Chainlink_Logo_500.png"},
        {"MATIC", "4713/large/matic-token-icon.png"}};

    QString imagePath = symbolToImagePath.value(symbol.toUpper(), "1/large/bitcoin.png");
    return QString("https://assets.coingecko.com/coins/images/%1").arg(imagePath);
}

void QtExpandableWalletCard::onIconDownloaded(QNetworkReply* reply) {
    if (!reply) {
        return;
    }

    const quint64 replyRequestId = reply->property("iconRequestId").toULongLong();
    if (replyRequestId != m_iconRequestId) {
        reply->deleteLater();
        return;
    }

    if (reply->error() == QNetworkReply::NoError) {
        QByteArray imageData = reply->readAll();
        QPixmap pixmap;

        if (pixmap.loadFromData(imageData)) {
            applyIconPixmap(pixmap);

            qDebug() << "Successfully loaded wallet icon from" << reply->url().toString()
                     << "Original size:" << pixmap.size();
            reply->deleteLater();
            return;
        } else {
            qDebug() << "Failed to load image data from" << reply->url().toString();
        }
    } else {
        qDebug() << "Network error downloading wallet icon:" << reply->errorString() << "from"
                 << reply->url().toString();
    }
    reply->deleteLater();

    ++m_iconCandidateIndex;
    if (m_iconCandidateIndex < m_iconCandidates.size()) {
        startIconDownload(m_iconCandidates.at(m_iconCandidateIndex));
    } else {
        setFallbackIcon();
    }
}

void QtExpandableWalletCard::setFallbackIcon() {
    if (!m_cryptoLogo || !m_themeManager) {
        return;
    }

    // Get device pixel ratio for high DPI support
    qreal dpr = devicePixelRatioF();
    int iconSize = 48;
    int scaledSize = qRound(iconSize * dpr);

    // Create a simple colored circle as fallback with crypto symbol
    QPixmap fallback(scaledSize, scaledSize);
    fallback.fill(Qt::transparent);
    fallback.setDevicePixelRatio(dpr);

    QPainter painter(&fallback);
    painter.setRenderHint(QPainter::Antialiasing);

    // Use theme colors for fallback icon
    QColor circleColor = m_themeManager->secondaryColor();
    circleColor.setAlpha(50);  // ~20% opacity
    QColor symbolColor = m_themeManager->subtitleColor();

    // Draw colored circle
    painter.setBrush(circleColor);
    painter.setPen(Qt::NoPen);
    painter.drawEllipse(0, 0, scaledSize, scaledSize);

    // Draw crypto symbol (use first letter of crypto name or default to ₿)
    painter.setPen(symbolColor);
    QFont font = painter.font();
    font.setPointSize(20);
    font.setBold(true);
    painter.setFont(font);

    QString symbol = m_cryptoSymbol.isEmpty() ? "₿" : m_cryptoSymbol.left(1).toUpper();
    painter.drawText(QRect(0, 0, scaledSize, scaledSize), Qt::AlignCenter, symbol);

    m_cryptoLogo->setPixmap(fallback);
    m_cryptoLogo->setStyleSheet("");
}

void QtExpandableWalletCard::toggleExpanded() {
    m_isExpanded = !m_isExpanded;

    if (m_expandIndicator) {
        m_expandIndicator->setText(m_isExpanded ? "⌃" : "⌄");
    }

    if (!m_expandedContent)
        return;

    // Toggling while an animation is still running must continue from the height
    // that is on screen right now, instead of snapping to the fully open or fully
    // closed height first.
    m_expandAnimation->stop();
    const int startHeight = currentContentHeight();

    if (m_isExpanded) {
        if (startHeight == 0) {
            // Opening from collapsed: always start with transaction history unexpanded.
            collapseHistoryImmediately();
        } else if (m_isHistoryExpanded && m_historyContent) {
            // Re-expanding mid-collapse: release any clamped history height from an
            // interrupted history animation so the target height is complete.
            m_historyContent->setMaximumHeight(QWIDGETSIZE_MAX);
        } else {
            collapseHistoryImmediately();
        }
    } else if (m_historyExpandAnimation) {
        // Freeze any in-flight history animation while the wallet card collapses.
        m_historyExpandAnimation->stop();
    }

    const int endHeight = m_isExpanded ? m_expandedContent->sizeHint().height() : 0;

    m_expandAnimation->setStartValue(startHeight);
    m_expandAnimation->setEndValue(endHeight);

    if (m_isExpanded) {
        // Constrain the height first, so the content is never shown at its full size.
        m_expandedContent->setMaximumHeight(startHeight);
        m_expandedContent->setVisible(true);
    }

    if (startHeight == endHeight) {
        // Already at the target height (e.g. collapsing content that has not
        // opened yet): apply the final state instead of running a no-op animation.
        onExpandAnimationFinished();
        return;
    }

    m_expandAnimation->start();
}

void QtExpandableWalletCard::onExpandAnimationFinished() {
    // Go by the animation's target rather than m_isExpanded, so this is also
    // correct when toggleExpanded() calls it directly for a zero-distance animation.
    if (m_expandAnimation->endValue().toInt() == 0) {
        // Fully collapsed: hide the content so the layout stops reserving space,
        // and reset transaction history to unexpanded for the next time the wallet opens.
        m_expandedContent->setVisible(false);
        collapseHistoryImmediately();
    } else {
        // Fully expanded: lift the height limit so the content can grow on its
        // own (token list, transaction history) without being measured again.
        m_expandedContent->setMaximumHeight(QWIDGETSIZE_MAX);
    }
}

void QtExpandableWalletCard::toggleHistoryExpanded() {
    if (!m_isExpanded || !m_historyContent || !m_historyExpandAnimation) {
        return;
    }

    if (m_expandAnimation && m_expandAnimation->state() == QAbstractAnimation::Running) {
        m_expandAnimation->stop();
        m_expandedContent->setMaximumHeight(QWIDGETSIZE_MAX);
    }

    m_isHistoryExpanded = !m_isHistoryExpanded;

    if (m_historyExpandIndicator) {
        m_historyExpandIndicator->setText(m_isHistoryExpanded ? "⌃" : "⌄");
    }

    m_historyExpandAnimation->stop();
    const int startHeight = currentHistoryHeight();
    const int endHeight = m_isHistoryExpanded ? m_historyContent->sizeHint().height() : 0;

    m_historyExpandAnimation->setStartValue(startHeight);
    m_historyExpandAnimation->setEndValue(endHeight);

    if (m_isHistoryExpanded) {
        m_historyContent->setMaximumHeight(startHeight);
        m_historyContent->setVisible(true);
    }

    if (startHeight == endHeight) {
        onHistoryExpandAnimationFinished();
        return;
    }

    m_historyExpandAnimation->start();
}

void QtExpandableWalletCard::onHistoryExpandAnimationFinished() {
    if (m_historyExpandAnimation->endValue().toInt() == 0) {
        m_historyContent->setVisible(false);
    }
    m_historyContent->setMaximumHeight(QWIDGETSIZE_MAX);
}

int QtExpandableWalletCard::currentContentHeight() const {
    if (m_expandedContent->isHidden()) {
        return 0;
    }

    // While animating, the height limit is the animated height. Once an
    // expansion has finished the limit is lifted and the real geometry applies.
    const int heightLimit = m_expandedContent->maximumHeight();
    return heightLimit == QWIDGETSIZE_MAX ? m_expandedContent->height() : heightLimit;
}

int QtExpandableWalletCard::currentHistoryHeight() const {
    if (!m_historyContent || m_historyContent->isHidden()) {
        return 0;
    }

    const int heightLimit = m_historyContent->maximumHeight();
    return heightLimit == QWIDGETSIZE_MAX ? m_historyContent->height() : heightLimit;
}

void QtExpandableWalletCard::collapseHistoryImmediately() {
    if (m_historyExpandAnimation) {
        m_historyExpandAnimation->stop();
    }
    m_isHistoryExpanded = false;
    if (m_historyExpandIndicator) {
        m_historyExpandIndicator->setText("⌄");
    }
    if (m_historyContent) {
        m_historyContent->setVisible(false);
        m_historyContent->setMaximumHeight(QWIDGETSIZE_MAX);
    }
}

bool QtExpandableWalletCard::eventFilter(QObject* obj, QEvent* event) {
    if (event->type() == QEvent::MouseButtonPress) {
        if (obj == m_collapsedHeader) {
            toggleExpanded();
            return true;
        }
        if (obj == m_historyHeader) {
            toggleHistoryExpanded();
            return true;
        }
    }
    return QFrame::eventFilter(obj, event);
}

void QtExpandableWalletCard::applyTheme() {
    updateStyles();
}

void QtExpandableWalletCard::onThemeChanged() {
    // Update all styling when theme changes
    updateStyles();

    // Re-apply placeholder color if logo hasn't loaded yet
    if (m_cryptoLogo && (m_cryptoLogo->pixmap().isNull()) && m_themeManager) {
        QColor placeholderColor = m_themeManager->secondaryColor();
        placeholderColor.setAlpha(25);  // 10% opacity
        m_cryptoLogo->setStyleSheet(QString("border-radius: 24px; background-color: %1;")
                                        .arg(placeholderColor.name(QColor::HexArgb)));
    }
}

void QtExpandableWalletCard::updateStyles() {
    if (!m_themeManager)
        return;

    // Get QColor objects for manipulation
    QColor surfaceColor = m_themeManager->surfaceColor();
    QColor accentColor = m_themeManager->accentColor();
    QColor backgroundColor = m_themeManager->backgroundColor();

    // Get QString color names for direct use
    QString surface = surfaceColor.name();
    QString accent = accentColor.name();
    QString text = m_themeManager->textColor().name();
    QString textSecondary = m_themeManager->subtitleColor().name();
    QString primary = m_themeManager->primaryColor().name();
    QString background = backgroundColor.name();

    // Note: isDarkTheme could be used for conditional styling in the future
    (void)surfaceColor.lightness();  // Suppress unused warning

    // Card styling with rounded corners and subtle shadow
    QString walletCardCss =
        QString(R"(
    QFrame#expandableWalletCard {
      background-color: %1;
      border: 1px solid %2;
      border-radius: 16px;
    }
    QWidget#walletButton {
      background-color: transparent;
      border: none;
      border-radius: 16px;
      padding: 8px;
    }
    QWidget#walletButton:hover {
      background-color: %3;
    }
    QWidget#expandedCard {
      background-color: %1;
      border: none;
      border-bottom-left-radius: 16px;
      border-bottom-right-radius: 16px;
    }
    QWidget#logoContainer {
      background-color: %4;
      border: none;
      border-radius: 24px;
    }
    QWidget#balanceContainer {
      background-color: transparent;
      border: none;
    }
    QWidget#historySection {
      background-color: %5;
      border: 1px solid %6;
      border-radius: 12px;
      padding: 4px;
    }
    QWidget#historyHeader {
      background-color: transparent;
      border: none;
      border-radius: 8px;
    }
    QWidget#historyHeader:hover {
      background-color: %3;
    }
    QWidget#historyContent {
      background-color: transparent;
      border: none;
    }
  )")
            .arg(surface)                                   // %1 - card background
            .arg(m_themeManager->secondaryColor().name())   // %2 - outer border (subtle)
            .arg(m_themeManager->secondaryColor().name())   // %3 - hover (theme-aware)
            .arg(m_themeManager->surfaceColor().name())     // %4 - logo container background
            .arg(m_themeManager->backgroundColor().name())  // %5 - history section bg
            .arg(m_themeManager->secondaryColor().name());  // %6 - history section border

    setStyleSheet(walletCardCss);

    // Logo styling with high contrast
    // Use accent color for icon on foreground background for extra contrast
    QString logoStyle = QString(R"(
    QLabel#cryptoLogo {
      color: %1;
      font-size: 22px;
      font-weight: bold;
      background: transparent;
      border: none;
    }
  )")
                            .arg(accent);
    if (m_cryptoLogo)
        m_cryptoLogo->setStyleSheet(logoStyle);

    // Crypto name styling - uses theme-aware subtitle color
    QString cryptoNameColor = m_themeManager->subtitleColor().name();

    QString nameStyle = QString(R"(
    QLabel#cryptoName {
      color: %1;
      font-size: 10px;
      font-weight: 600;
      letter-spacing: 0.5px;
      background-color: transparent;
    }
  )")
                            .arg(cryptoNameColor);
    if (m_cryptoName)
        m_cryptoName->setStyleSheet(nameStyle);

    // Balance styling - uses theme text color for proper contrast
    QString balanceColor = m_themeManager->textColor().name();
    QString balanceStyle = QString(R"(
    QLabel#balanceAmount {
      color: %1;
      font-size: 14px;
      font-weight: 700;
      background-color: transparent;
    }
  )")
                               .arg(balanceColor);
    if (m_balanceLabel)
        m_balanceLabel->setStyleSheet(balanceStyle);

    // Expand indicator styling - use accent color for better visibility
    QString indicatorStyle = QString(R"(
    QLabel#expandIndicator {
      color: %1;
      font-size: 18px;
      font-weight: bold;
      background-color: transparent;
    }
  )")
                                 .arg(accent);
    if (m_expandIndicator)
        m_expandIndicator->setStyleSheet(indicatorStyle);

    // Action button styling with rounded corners and modern look
    QString buttonTextColor =
        QColor(Qt::white).name();  // White text on accent buttons for contrast

    QString buttonStyle =
        QString(R"(
    QPushButton#actionButton {
      background-color: %1;
      color: %2;
      border: none;
      border-radius: 10px;
      padding: 14px 28px;
      font-size: 14px;
      font-weight: 600;
      text-align: center;
    }
    QPushButton#actionButton:hover {
      background-color: %3;
    }
    QPushButton#actionButton:pressed {
      background-color: %4;
    }
  )")
            .arg(accent)                                             // normal state
            .arg(buttonTextColor)                                    // text color
            .arg(m_themeManager->accentColor().lighter(115).name())  // hover state
            .arg(m_themeManager->accentColor().darker(110).name());  // pressed state
    if (m_sendButton)
        m_sendButton->setStyleSheet(buttonStyle);
    if (m_receiveButton)
        m_receiveButton->setStyleSheet(buttonStyle);

    // History title styling using theme text color
    QString historyTitleStyle = QString(R"(
    QLabel#historyTitle {
      color: %1;
      font-size: 15px;
      font-weight: 700;
      background-color: transparent;
    }
  )")
                                    .arg(text);
    if (m_historyTitleLabel)
        m_historyTitleLabel->setStyleSheet(historyTitleStyle);

    // History expand indicator styling
    QString historyIndicatorStyle = QString(R"(
    QLabel#historyExpandIndicator {
      color: %1;
      font-size: 16px;
      font-weight: bold;
      background-color: transparent;
    }
  )")
                                        .arg(accent);
    if (m_historyExpandIndicator)
        m_historyExpandIndicator->setStyleSheet(historyIndicatorStyle);

    // History text area styling - modern and clean
    QString historyBgColor = m_themeManager->backgroundColor().name();
    QString historyBorderColor = m_themeManager->defaultBorderColor().name();

    QString textEditStyle = QString(R"(
    QTextEdit#historyText {
      background-color: %1;
      color: %2;
      border: 1px solid %3;
      border-radius: 10px;
      padding: 16px;
      font-family: %4;
      font-size: %5px;
      selection-background-color: %6;
      selection-color: %7;
    }
    QTextEdit#historyText:focus {
      border: 1px solid %8;
    }
    QScrollBar:vertical {
      background: %1;
      width: 10px;
      border-radius: 5px;
      margin: 2px;
    }
    QScrollBar::handle:vertical {
      background: %3;
      border-radius: 5px;
      min-height: 20px;
    }
    QScrollBar::handle:vertical:hover {
      background: %8;
    }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
      height: 0px;
    }
    QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
      background: none;
    }
  )")
                                .arg(historyBgColor)                       // %1 - background color
                                .arg(text)                                 // %2 - text color
                                .arg(historyBorderColor)                   // %3 - border
                                .arg(m_themeManager->textFont().family())  // %4 - font family
                                .arg(m_themeManager->textFont().pointSize())  // %5 - font size
                                .arg(accent)                                  // %6 - selection bg
                                .arg(surface)                                 // %7 - selection text
                                .arg(accent);                                 // %8 - focus border
    if (m_historyText)
        m_historyText->setStyleSheet(textEditStyle);
}
