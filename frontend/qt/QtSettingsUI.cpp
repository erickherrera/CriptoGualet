#include "QtSettingsUI.h"
#include "../../backend/blockchain/include/BitcoinProvider.h"
#include "../../backend/core/include/Auth.h"
#include "../../backend/repository/include/Repository/SettingsRepository.h"
#include "../../backend/repository/include/Repository/UserRepository.h"
#include "../../backend/repository/include/Repository/WalletRepository.h"
#include "../../backend/utils/include/QRGenerator.h"
#include "../../backend/utils/include/SharedTypes.h"
#include "QtPasswordConfirmDialog.h"
#include "QtThemeManager.h"
#include <QTimer>
#include <QtConcurrent>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFutureWatcher>
#include <QGraphicsDropShadowEffect>
#include <QGroupBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QScreen>
#include <QScrollArea>
#include <QUrl>
#include <QVBoxLayout>
#include <QVariant>
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

namespace {
std::string getCurrentUsername() {
    std::lock_guard<std::mutex> lock(g_usersMutex);
    return g_currentUser;
}

QImage renderQRCodeImage(const QR::QRData& qrData, int targetSize = 220) {
    if (qrData.width <= 0 || qrData.height <= 0 ||
        qrData.data.size() <
            static_cast<size_t>(qrData.width) * static_cast<size_t>(qrData.height)) {
        return QImage();
    }

    // Standard QR quiet zone of 4 modules around the matrix ensures reliable scanning
    // on both dark and light themes.
    constexpr int kQuietZoneModules = 4;
    const int totalWidth = qrData.width + 2 * kQuietZoneModules;
    const int totalHeight = qrData.height + 2 * kQuietZoneModules;
    const int scale = std::max(1, targetSize / std::max(totalWidth, totalHeight));

    QImage qrImage(totalWidth * scale, totalHeight * scale, QImage::Format_RGB32);
    qrImage.fill(Qt::white);

    for (int y = 0; y < qrData.height; ++y) {
        for (int x = 0; x < qrData.width; ++x) {
            // QRGenerator stores 0 = black module, 255 = white module.
            const bool isDarkModule = qrData.data[static_cast<size_t>(y) * qrData.width + x] < 128;
            if (isDarkModule) {
                const int px = (x + kQuietZoneModules) * scale;
                const int py = (y + kQuietZoneModules) * scale;
                for (int sy = 0; sy < scale; ++sy) {
                    for (int sx = 0; sx < scale; ++sx) {
                        qrImage.setPixel(px + sx, py + sy, qRgb(0, 0, 0));
                    }
                }
            }
        }
    }

    return qrImage;
}

constexpr const char* kSettingsProviderTypeKey = "btc.provider";
constexpr const char* kSettingsRpcUrlKey = "btc.rpc.url";
constexpr const char* kSettingsRpcUsernameKey = "btc.rpc.username";
constexpr const char* kSettingsRpcPasswordKey = "btc.rpc.password";
constexpr const char* kSettingsRpcAllowInsecureKey = "btc.rpc.allow_insecure";
constexpr const char* kSettingsProviderFallbackKey = "btc.provider.fallback";

QSize configureHalfScreenDialogCard(QDialog* dialog, QFrame* card, const QString& objectName,
                                    QWidget* owner, QtThemeManager* themeManager) {
    QScreen* activeScreen = owner ? owner->screen() : nullptr;
    if (!activeScreen) {
        activeScreen = QGuiApplication::primaryScreen();
    }

    if (activeScreen) {
        dialog->setGeometry(activeScreen->geometry());
    } else if (owner) {
        dialog->resize(owner->size());
    }

    const QSize displaySize = activeScreen ? activeScreen->availableGeometry().size()
                                           : (owner ? owner->size() : QSize(1280, 720));
    const QSize cardSize(qMax(1, qRound(displaySize.width() * 0.5)),
                         qMax(1, qRound(displaySize.height() * 0.5)));

    card->setObjectName(objectName);
    card->setFixedSize(cardSize);

    const QString cardStyle = QString(R"(
        QFrame#%1 {
            background-color: %2;
            border-radius: 4px;
            border: 1px solid %3;
        }
    )")
                                  .arg(objectName)
                                  .arg(themeManager->surfaceColor().name())
                                  .arg(themeManager->secondaryColor().name());
    card->setStyleSheet(cardStyle);

    QGraphicsDropShadowEffect* shadow = new QGraphicsDropShadowEffect(card);
    shadow->setBlurRadius(24);
    shadow->setColor(QColor(0, 0, 0, 80));
    shadow->setOffset(0, 6);
    card->setGraphicsEffect(shadow);

    return cardSize;
}

QScrollArea* createDialogScrollArea(QWidget* parent, QWidget** outContent,
                                    QVBoxLayout** outLayout) {
    QScrollArea* scrollArea = new QScrollArea(parent);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scrollArea->setStyleSheet(
        "QScrollArea { background: transparent; border: none; }"
        "QScrollArea > QWidget > QWidget { background: transparent; }");

    QWidget* content = new QWidget(scrollArea);
    content->setStyleSheet("background: transparent;");
    QVBoxLayout* layout = new QVBoxLayout(content);
    layout->setContentsMargins(0, 0, 4, 0);
    layout->setSpacing(12);
    scrollArea->setWidget(content);

    *outContent = content;
    *outLayout = layout;
    return scrollArea;
}

QIcon createThemeSwatchIcon(const QColor& bgColor, const QColor& accentColor,
                            const QColor& borderColor) {
    constexpr int kSize = 32;
    QPixmap pixmap(kSize, kSize);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);

    const QRectF bounds(2.0, 2.0, kSize - 4.0, kSize - 4.0);
    QPainterPath clipPath;
    clipPath.addRoundedRect(bounds, 7.0, 7.0);

    painter.save();
    painter.setClipPath(clipPath);
    painter.fillRect(QRectF(bounds.left(), bounds.top(), bounds.width() / 2.0, bounds.height()),
                     bgColor);
    painter.fillRect(QRectF(bounds.left() + bounds.width() / 2.0, bounds.top(),
                            bounds.width() / 2.0, bounds.height()),
                     accentColor);
    painter.restore();

    painter.setPen(QPen(borderColor, 2.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(bounds, 7.0, 7.0);

    return QIcon(pixmap);
}

class ThemeComboBox : public QComboBox {
  public:
    explicit ThemeComboBox(QtThemeManager* themeManager, QWidget* parent = nullptr)
        : QComboBox(parent), m_themeManager(themeManager) {
    }

  protected:
    void paintEvent(QPaintEvent* event) override {
        QComboBox::paintEvent(event);

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);

        const bool highlighted = underMouse() || hasFocus() || (view() && view()->isVisible());
        QColor chevronColor = palette().color(QPalette::Text);
        if (m_themeManager) {
            chevronColor =
                highlighted ? m_themeManager->accentColor() : m_themeManager->textColor();
        }

        const qreal cx = width() - 18.0;
        const qreal cy = height() / 2.0;
        const bool popupOpen = view() && view()->isVisible();

        QPainterPath chevron;
        if (popupOpen) {
            chevron.moveTo(cx - 4.5, cy + 2.0);
            chevron.lineTo(cx, cy - 2.5);
            chevron.lineTo(cx + 4.5, cy + 2.0);
        } else {
            chevron.moveTo(cx - 4.5, cy - 2.0);
            chevron.lineTo(cx, cy + 2.5);
            chevron.lineTo(cx + 4.5, cy - 2.0);
        }

        painter.setPen(QPen(chevronColor, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(chevron);
    }

  private:
    QtThemeManager* m_themeManager;
};
}  // namespace

QtSettingsUI::QtSettingsUI(QWidget* parent)
    : QWidget(parent),
      m_themeManager(&QtThemeManager::instance()),
      m_mainLayout(nullptr),
      m_centeringLayout(nullptr),
      m_leftSpacer(nullptr),
      m_rightSpacer(nullptr),
      m_scrollArea(nullptr),
      m_centerContainer(nullptr),
      m_titleLabel(nullptr),
      m_appearanceTitleLabel(nullptr),
      m_appearanceDescriptionLabel(nullptr),
      m_walletPlaceholder(nullptr),
      m_themeSelector(nullptr),
      m_2FATitleLabel(nullptr),
      m_2FAStatusLabel(nullptr),
      m_enable2FAButton(nullptr),
      m_disable2FAButton(nullptr),
      m_2FADescriptionLabel(nullptr),
      m_userRepository(nullptr),
      m_walletRepository(nullptr),
      m_settingsRepository(nullptr),
      m_currentUserId(-1),
      m_btcProviderStatusLabel(nullptr),
      m_hardwareStatusLabel(nullptr) {
    setupUI();
    applyTheme();
    update2FAStatus();

    // Register for visibility-aware theme updates (hidden pages defer work until shown)
    if (m_themeManager) {
        m_themeManager->registerThemedWidget(this, [this]() {
            applyTheme();
        });
    }
}

void QtSettingsUI::setRepositories(Repository::UserRepository* userRepository,
                                   Repository::WalletRepository* walletRepository,
                                   Repository::SettingsRepository* settingsRepository) {
    m_userRepository = userRepository;
    m_walletRepository = walletRepository;
    m_settingsRepository = settingsRepository;
    loadAdvancedSettings();
}

void QtSettingsUI::setCurrentUserId(int userId) {
    m_currentUserId = userId;
    loadAdvancedSettings();
}

void QtSettingsUI::setupUI() {
    // Main layout - maximize width for laptop screens
    QVBoxLayout* outerLayout = new QVBoxLayout(this);
    outerLayout->setContentsMargins(0, 0, 0, 0);
    outerLayout->setSpacing(0);

    // Use a Scroll Area for laptop screens
    m_scrollArea = new QScrollArea(this);
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scrollArea->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    // Don't set stylesheet here - will be set in updateStyles()

    // Container that fills the width
    m_centerContainer = new QWidget();
    m_centerContainer->setObjectName("centerContainer");
    // Removed setMaximumWidth(900) to maximize space usage
    // Don't set stylesheet here - will be set in updateStyles()

    m_mainLayout = new QVBoxLayout(m_centerContainer);
    // Optimized for laptop screens (reduced margins/spacing)
    // Increased top margin to account for floating Sign Out button
    m_mainLayout->setContentsMargins(
        m_themeManager->spacing(6),  // 24px
        m_themeManager->spacing(8),  // 32px - increased for floating button
        m_themeManager->spacing(6),  // 24px
        m_themeManager->spacing(5)   // 20px
    );
    m_mainLayout->setSpacing(m_themeManager->spacing(4));  // 16px

    m_scrollArea->setWidget(m_centerContainer);

    // Create a horizontal layout to center content with max width
    m_centeringLayout = new QHBoxLayout();

    // Add left spacer (expanding)
    m_leftSpacer = new QSpacerItem(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_centeringLayout->addItem(m_leftSpacer);

    // Add scroll area directly to centering layout
    m_centeringLayout->addWidget(m_scrollArea);

    // Add right spacer (expanding)
    m_rightSpacer = new QSpacerItem(0, 0, QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_centeringLayout->addItem(m_rightSpacer);

    // Add centering layout to outer layout
    outerLayout->addLayout(m_centeringLayout);

    // Initialize responsive layout
    QTimer::singleShot(0, this, [this]() {
        updateScrollAreaWidth();
    });

    // Title
    m_titleLabel = new QLabel("Settings", m_centerContainer);
    m_titleLabel->setProperty("class", "title");
    m_titleLabel->setAlignment(Qt::AlignLeft);
    m_mainLayout->addWidget(m_titleLabel);

    // Theme Settings Group
    QGroupBox* themeGroup = new QGroupBox("Appearance", m_centerContainer);
    themeGroup->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    QVBoxLayout* themeLayout = new QVBoxLayout(themeGroup);
    themeLayout->setContentsMargins(15, 18, 15, 15);
    themeLayout->setSpacing(8);

    m_appearanceTitleLabel = new QLabel("Color Theme", themeGroup);
    m_appearanceTitleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_appearanceTitleLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    themeLayout->addWidget(m_appearanceTitleLabel);

    m_appearanceDescriptionLabel = new QLabel(
        "Choose a light or dark color scheme. Changes apply immediately across all screens.",
        themeGroup);
    m_appearanceDescriptionLabel->setProperty("class", "subtitle");
    m_appearanceDescriptionLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_appearanceDescriptionLabel->setWordWrap(true);
    m_appearanceDescriptionLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    themeLayout->addWidget(m_appearanceDescriptionLabel);

    // Theme selector button (left-aligned to match section action controls)
    m_themeSelector = new ThemeComboBox(m_themeManager, themeGroup);
    m_themeSelector->setObjectName("themeSelector");
    m_themeSelector->setCursor(Qt::PointingHandCursor);
    m_themeSelector->setIconSize(QSize(16, 16));
    m_themeSelector->setMinimumWidth(220);
    m_themeSelector->setMaximumWidth(260);
    m_themeSelector->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);

    auto* themeListView = new QListView(m_themeSelector);
    themeListView->setCursor(Qt::PointingHandCursor);
    m_themeSelector->setView(themeListView);

    m_themeSelector->addItem(
        createThemeSwatchIcon(QColor(15, 23, 42), QColor(59, 130, 246), QColor(100, 116, 139)),
        "Dark - Blue", static_cast<int>(ThemeType::DARK));
    m_themeSelector->addItem(
        createThemeSwatchIcon(QColor(255, 255, 255), QColor(59, 130, 246), QColor(148, 163, 184)),
        "Light - Blue", static_cast<int>(ThemeType::LIGHT));
    m_themeSelector->addItem(
        createThemeSwatchIcon(QColor(9, 9, 11), QColor(168, 85, 247), QColor(63, 63, 70)),
        "Dark - Purple", static_cast<int>(ThemeType::CRYPTO_DARK));
    m_themeSelector->addItem(
        createThemeSwatchIcon(QColor(255, 255, 255), QColor(168, 85, 247), QColor(161, 161, 170)),
        "Light - Purple", static_cast<int>(ThemeType::CRYPTO_LIGHT));

    ThemeType currentTheme = m_themeManager->getCurrentTheme();
    m_themeSelector->setCurrentIndex(m_themeSelector->findData(static_cast<int>(currentTheme)));

    connect(m_themeSelector, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this](int index) {
                int themeValue = m_themeSelector->itemData(index).toInt();
                emit themeChangeRequested(static_cast<ThemeType>(themeValue));
            });

    QHBoxLayout* themeControlLayout = new QHBoxLayout();
    themeControlLayout->setContentsMargins(0, 4, 0, 0);
    themeControlLayout->setSpacing(0);
    themeControlLayout->addWidget(m_themeSelector);
    themeControlLayout->addStretch();
    themeLayout->addLayout(themeControlLayout);

    m_mainLayout->addWidget(themeGroup);

    // Security Settings Group - 2FA
    QGroupBox* securityGroup = new QGroupBox("Security", m_centerContainer);
    securityGroup->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    securityGroup->setVisible(true);
    QVBoxLayout* securityLayout = new QVBoxLayout(securityGroup);
    securityLayout->setContentsMargins(15, 20, 15,
                                       15);  // Compacted (was 20, 25, 20, 20)
    securityLayout->setSpacing(8);           // Compacted (was 12)
    // Apply group box styling immediately for visibility
    QString groupBoxStyle = QString(R"(
        QGroupBox {
            background-color: %1;
            border: 1px solid %2;
            border-radius: 8px;
            margin-top: 10px;
            padding-top: 20px;
            font-size: 16px;
            font-weight: 600;
            color: %3;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 15px;
            padding: 0 5px;
            margin-top: 5px;
        }
    )")
                                .arg(m_themeManager->surfaceColor().name())
                                .arg(m_themeManager->secondaryColor().name())
                                .arg(m_themeManager->textColor().name());
    securityGroup->setStyleSheet(groupBoxStyle);

    // 2FA Title
    m_2FATitleLabel = new QLabel("Two-Factor Authentication (2FA)", securityGroup);
    m_2FATitleLabel->setProperty("class", "title");
    m_2FATitleLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_2FATitleLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    m_2FATitleLabel->setWordWrap(false);
    securityLayout->addWidget(m_2FATitleLabel);

    // 2FA Description
    m_2FADescriptionLabel = new QLabel(
        "Two-factor authentication adds an extra layer of security by requiring "
        "a code from your authenticator app when signing in. Compatible with "
        "Google Authenticator, Authy, Microsoft Authenticator, and other TOTP "
        "apps.",
        securityGroup);
    m_2FADescriptionLabel->setProperty("class", "subtitle");
    m_2FADescriptionLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_2FADescriptionLabel->setWordWrap(true);
    m_2FADescriptionLabel->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    securityLayout->addWidget(m_2FADescriptionLabel);

    // 2FA Status Label
    m_2FAStatusLabel = new QLabel("Loading...", securityGroup);
    m_2FAStatusLabel->setProperty("class", "subtitle");
    m_2FAStatusLabel->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
    m_2FAStatusLabel->setWordWrap(true);
    m_2FAStatusLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    securityLayout->addWidget(m_2FAStatusLabel);

    // Button container
    QHBoxLayout* buttonLayout = new QHBoxLayout();
    buttonLayout->setContentsMargins(0, 0, 0, 0);
    buttonLayout->setSpacing(10);

    // Enable 2FA Button (shown when 2FA is disabled)
    m_enable2FAButton = new QPushButton("Enable 2FA", securityGroup);
    m_enable2FAButton->setProperty("class", "accent-button");
    m_enable2FAButton->setMinimumWidth(120);
    m_enable2FAButton->setMaximumWidth(150);
    m_enable2FAButton->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    m_enable2FAButton->setEnabled(true);
    buttonLayout->addWidget(m_enable2FAButton);
    m_enable2FAButton->hide();  // Initially hidden, will be shown by
                                // update2FAStatus() if needed

    // Disable 2FA Button (shown when 2FA is enabled)
    m_disable2FAButton = new QPushButton("Disable 2FA", securityGroup);
    m_disable2FAButton->setProperty("class", "secondary-button");
    m_disable2FAButton->setMinimumWidth(120);
    m_disable2FAButton->setMaximumWidth(150);
    m_disable2FAButton->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
    m_disable2FAButton->setEnabled(true);
    buttonLayout->addWidget(m_disable2FAButton);
    m_disable2FAButton->hide();  // Initially hidden, will be shown by
                                 // update2FAStatus() if needed

    buttonLayout->addStretch();
    securityLayout->addLayout(buttonLayout);

    // Connect signals for 2FA enablement
    connect(m_enable2FAButton, &QPushButton::clicked, this, &QtSettingsUI::onEnable2FAClicked);
    connect(m_disable2FAButton, &QPushButton::clicked, this, &QtSettingsUI::onDisable2FAClicked);

    // Update 2FA status to show/hide appropriate buttons
    update2FAStatus();

    m_mainLayout->addWidget(securityGroup);

    QGroupBox* walletGroup = new QGroupBox("Advanced wallet settings", m_centerContainer);
    QVBoxLayout* walletLayout = new QVBoxLayout(walletGroup);
    walletLayout->setContentsMargins(15, 15, 15, 15);  // Compacted (was 20)
    walletLayout->setSpacing(12);

    m_walletPlaceholder =
        new QLabel("Configure node providers and hardware wallets for this device.", walletGroup);
    m_walletPlaceholder->setProperty("class", "subtitle");
    m_walletPlaceholder->setWordWrap(true);
    QFont italicFont = m_themeManager->textFont();
    italicFont.setItalic(true);
    m_walletPlaceholder->setFont(italicFont);
    walletLayout->addWidget(m_walletPlaceholder);

    // --- Bitcoin Provider Section (Refactored to Floating Dialog) ---
    QFrame* providerSection = new QFrame(walletGroup);
    QVBoxLayout* providerSectionLayout = new QVBoxLayout(providerSection);
    providerSectionLayout->setContentsMargins(0, 10, 0, 10);
    providerSectionLayout->setSpacing(8);

    QLabel* providerHeader = new QLabel("Bitcoin Node Provider", providerSection);
    providerHeader->setStyleSheet(QString("font-weight: 600; font-size: 16px; color: %1;")
                                      .arg(m_themeManager->textColor().name()));

    m_btcProviderStatusLabel = new QLabel("Loading provider settings...", providerSection);
    m_btcProviderStatusLabel->setProperty("class", "subtitle");
    m_btcProviderStatusLabel->setWordWrap(true);

    QPushButton* configureProviderButton =
        new QPushButton("Configure Node Provider", providerSection);
    configureProviderButton->setObjectName("configureProviderButton");
    configureProviderButton->setCursor(Qt::PointingHandCursor);
    configureProviderButton->setMinimumWidth(200);
    configureProviderButton->setStyleSheet(m_themeManager->getOutlinedButtonStyleSheet());

    providerSectionLayout->addWidget(providerHeader);
    providerSectionLayout->addWidget(m_btcProviderStatusLabel);
    providerSectionLayout->addWidget(configureProviderButton, 0, Qt::AlignLeft);

    walletLayout->addWidget(providerSection);

    // Connect configuration button to floating dialog logic
    connect(configureProviderButton, &QPushButton::clicked, this, [this]() {
        if (!m_settingsRepository || m_currentUserId <= 0) {
            QMessageBox::warning(this, "Not Signed In", "Please sign in to configure settings.");
            return;
        }

        // Create floating dialog
        QDialog* dialog = new QDialog(this);
        dialog->setWindowTitle("Configure Bitcoin Node");
        dialog->setModal(true);

        dialog->setWindowFlags(Qt::FramelessWindowHint | Qt::Dialog);
        dialog->setAttribute(Qt::WA_TranslucentBackground);
        dialog->setStyleSheet("QDialog { background-color: rgba(0, 0, 0, 150); }");

        // Main card layout
        QVBoxLayout* dialogLayout = new QVBoxLayout(dialog);
        dialogLayout->setContentsMargins(0, 0, 0, 0);
        dialogLayout->setAlignment(Qt::AlignCenter);

        // Card Frame (50% of active display, rectangular standard dialog shape)
        QFrame* card = new QFrame(dialog);
        configureHalfScreenDialogCard(dialog, card, QStringLiteral("rpcCard"), this,
                                      m_themeManager);

        QVBoxLayout* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(24, 20, 24, 20);
        cardLayout->setSpacing(12);

        // Header
        QLabel* titleLabel = new QLabel("Bitcoin Node Configuration", card);
        titleLabel->setStyleSheet(QString("font-size: 20px; font-weight: 700; color: %1;")
                                      .arg(m_themeManager->textColor().name()));
        cardLayout->addWidget(titleLabel);

        QLabel* descLabel =
            new QLabel("Connect to BlockCypher's public API or your own Bitcoin Core node.", card);
        descLabel->setWordWrap(true);
        descLabel->setStyleSheet(
            QString("font-size: 13px; color: %1;").arg(m_themeManager->subtitleColor().name()));
        cardLayout->addWidget(descLabel);

        // Scrollable form body so controls never clip on smaller displays
        QWidget* formContent = nullptr;
        QVBoxLayout* formLayout = nullptr;
        QScrollArea* formScrollArea = createDialogScrollArea(card, &formContent, &formLayout);
        cardLayout->addWidget(formScrollArea, 1);

        // Form Content
        QComboBox* providerSelector = new QComboBox(formContent);
        providerSelector->addItem("BlockCypher (default)", "blockcypher");
        providerSelector->addItem("Bitcoin Core RPC", "rpc");

        QFrame* rpcFrame = new QFrame(formContent);
        QVBoxLayout* rpcLayout = new QVBoxLayout(rpcFrame);
        rpcLayout->setContentsMargins(0, 0, 0, 0);
        rpcLayout->setSpacing(10);

        QLineEdit* urlEdit = new QLineEdit(rpcFrame);
        urlEdit->setPlaceholderText("RPC URL (e.g., http://127.0.0.1:8332)");

        QLineEdit* userEdit = new QLineEdit(rpcFrame);
        userEdit->setPlaceholderText("RPC Username");

        QLineEdit* passEdit = new QLineEdit(rpcFrame);
        passEdit->setPlaceholderText("RPC Password");
        passEdit->setEchoMode(QLineEdit::Password);

        QCheckBox* insecureCheck = new QCheckBox("Allow HTTP (Insecure)", rpcFrame);
        QCheckBox* fallbackCheck = new QCheckBox("Fallback to BlockCypher on failure", rpcFrame);

        rpcLayout->addWidget(new QLabel("Node Details:", rpcFrame));
        rpcLayout->addWidget(urlEdit);
        rpcLayout->addWidget(userEdit);
        rpcLayout->addWidget(passEdit);
        rpcLayout->addWidget(insecureCheck);
        rpcLayout->addWidget(fallbackCheck);

        formLayout->addWidget(new QLabel("Provider Type:", formContent));
        formLayout->addWidget(providerSelector);
        formLayout->addWidget(rpcFrame);
        formLayout->addStretch();

        // Load current settings
        std::vector<std::string> keys = {
            kSettingsProviderTypeKey, kSettingsRpcUrlKey,           kSettingsRpcUsernameKey,
            kSettingsRpcPasswordKey,  kSettingsRpcAllowInsecureKey, kSettingsProviderFallbackKey};
        std::map<std::string, std::string> settings;
        auto settingsResult = m_settingsRepository->getUserSettings(m_currentUserId, keys);
        if (settingsResult.success) {
            settings = settingsResult.data;
        } else {
            QMessageBox::warning(dialog, "Load Warning",
                                 "Unable to load existing provider settings. Showing defaults.");
        }

        auto findSetting = [&settings](const char* key) -> std::optional<std::string> {
            auto it = settings.find(key);
            if (it == settings.end()) {
                return std::nullopt;
            }
            return it->second;
        };

        QString currentProvider =
            QString::fromStdString(findSetting(kSettingsProviderTypeKey).value_or("blockcypher"))
                .trimmed();
        int providerIndex = providerSelector->findData(currentProvider);
        providerSelector->setCurrentIndex(providerIndex >= 0 ? providerIndex : 0);

        urlEdit->setText(QString::fromStdString(findSetting(kSettingsRpcUrlKey).value_or("")));
        userEdit->setText(
            QString::fromStdString(findSetting(kSettingsRpcUsernameKey).value_or("")));
        passEdit->setText(
            QString::fromStdString(findSetting(kSettingsRpcPasswordKey).value_or("")));
        // SECURITY: Match CriptoGualetQt::applyBitcoinProviderSettings defaults:
        // allowInsecureHttp defaults to false; enableFallback defaults to true.
        const auto allowInsecureVal = findSetting(kSettingsRpcAllowInsecureKey);
        insecureCheck->setChecked(allowInsecureVal.has_value() &&
                                  (*allowInsecureVal == "true" || *allowInsecureVal == "1"));
        const auto fallbackVal = findSetting(kSettingsProviderFallbackKey);
        fallbackCheck->setChecked(!fallbackVal.has_value() || *fallbackVal == "true" ||
                                  *fallbackVal == "1");

        // Logic to show/hide RPC fields
        auto updateVisibility = [=](int index) {
            bool isRpc = providerSelector->itemData(index).toString() == "rpc";
            rpcFrame->setVisible(isRpc);
        };
        connect(providerSelector, QOverload<int>::of(&QComboBox::currentIndexChanged),
                updateVisibility);
        updateVisibility(providerSelector->currentIndex());

        // Styling inputs
        urlEdit->setStyleSheet(m_themeManager->getLineEditStyleSheet());
        userEdit->setStyleSheet(m_themeManager->getLineEditStyleSheet());
        passEdit->setStyleSheet(m_themeManager->getLineEditStyleSheet());

        providerSelector->setStyleSheet(QString(R"(
          QComboBox {
              background-color: %1;
              border: 2px solid %2;
              border-radius: 8px;
              padding: 10px;
              color: %3;
          }
          QComboBox QAbstractItemView {
              background-color: %1;
              color: %3;
              selection-background-color: %4;
          }
      )")
                                            .arg(m_themeManager->surfaceColor().name())
                                            .arg(m_themeManager->secondaryColor().name())
                                            .arg(m_themeManager->textColor().name())
                                            .arg(m_themeManager->accentColor().name()));

        // Action Buttons
        QHBoxLayout* btnLayout = new QHBoxLayout();
        btnLayout->setSpacing(15);

        QPushButton* testBtn = new QPushButton("Test Connection", card);
        QPushButton* cancelBtn = new QPushButton("Cancel", card);
        QPushButton* saveBtn = new QPushButton("Save Configuration", card);

        saveBtn->setStyleSheet(m_themeManager->getButtonStyleSheet());
        cancelBtn->setStyleSheet(m_themeManager->getButtonStyleSheet());
        testBtn->setStyleSheet(m_themeManager->getButtonStyleSheet());

        btnLayout->addWidget(testBtn);
        btnLayout->addStretch();
        btnLayout->addWidget(cancelBtn);
        btnLayout->addWidget(saveBtn);

        cardLayout->addLayout(btnLayout);
        dialogLayout->addWidget(card);

        // Connect Buttons
        connect(cancelBtn, &QPushButton::clicked, dialog, &QDialog::reject);

        auto validateAndBuildConfig = [=](BitcoinProviders::ProviderConfig& config) -> bool {
            const QString typeStr = providerSelector->currentData().toString().trimmed();
            // Match the application's default Bitcoin network.
            config.network = "btc/test3";

            if (typeStr == "rpc") {
                const QString rpcUrl = urlEdit->text().trimmed();
                const QString rpcUsername = userEdit->text().trimmed();
                const QString rpcPassword = passEdit->text();
                const bool allowInsecure = insecureCheck->isChecked();
                const bool enableFallback = fallbackCheck->isChecked();

                if (rpcUrl.isEmpty()) {
                    QMessageBox::warning(dialog, "Missing URL", "Please enter an RPC URL.");
                    return false;
                }

                if (rpcUrl.startsWith("http://", Qt::CaseInsensitive) && !allowInsecure) {
                    QMessageBox::warning(
                        dialog, "Insecure RPC URL",
                        "This RPC URL uses HTTP. Enable 'Allow HTTP (Insecure)' for a local "
                        "loopback node, or use HTTPS.");
                    return false;
                }

                config.type = BitcoinProviders::ProviderType::BitcoinRpc;
                config.rpcUrl = rpcUrl.toStdString();
                config.rpcUsername = rpcUsername.toStdString();
                config.rpcPassword = rpcPassword.toStdString();
                config.allowInsecureHttp = allowInsecure;
                config.enableFallback = enableFallback;

                if (!BitcoinProviders::CreateProvider(config)) {
                    QMessageBox::warning(
                        dialog, "Invalid RPC Configuration",
                        "Please check your RPC settings.\n\n"
                        "• URL must use HTTPS, or loopback HTTP (localhost / 127.0.0.1 / [::1]) "
                        "when 'Allow HTTP (Insecure)' is enabled.\n"
                        "• URL must not contain credentials (@), fragments (#), or whitespace.\n"
                        "• Username must not contain ':'.");
                    return false;
                }
            } else {
                config.type = BitcoinProviders::ProviderType::BlockCypher;
            }
            return true;
        };

        connect(testBtn, &QPushButton::clicked, [=]() {
            BitcoinProviders::ProviderConfig config;
            if (!validateAndBuildConfig(config)) {
                return;
            }

            // Disable UI during test
            testBtn->setEnabled(false);
            testBtn->setText("Testing...");

            // Run test in background to avoid freezing UI
            QFutureWatcher<std::pair<bool, std::string>>* watcher =
                new QFutureWatcher<std::pair<bool, std::string>>(dialog);

            QFuture<std::pair<bool, std::string>> future = QtConcurrent::run([config]() {
                try {
                    auto provider = BitcoinProviders::CreateProvider(config);
                    if (!provider) {
                        return std::make_pair(
                            false, std::string("Failed to create provider configuration. Check "
                                               "settings (e.g. insecure HTTP)."));
                    }
                    return provider->testConnection();
                } catch (const std::exception& e) {
                    return std::make_pair(
                        false, std::string("Exception during connection test: ") + e.what());
                } catch (...) {
                    return std::make_pair(false,
                                          std::string("Unknown exception during connection test"));
                }
            });

            QPointer<QDialog> safeDialog(dialog);
            QPointer<QPushButton> safeTestBtn(testBtn);
            connect(watcher, &QFutureWatcher<std::pair<bool, std::string>>::finished,
                    [safeDialog, safeTestBtn, watcher]() {
                        auto result = watcher->result();
                        watcher->deleteLater();
                        if (!safeDialog || !safeTestBtn) {
                            return;
                        }
                        safeTestBtn->setEnabled(true);
                        safeTestBtn->setText("Test Connection");

                        if (result.first) {
                            QMessageBox::information(safeDialog, "Success",
                                                     QString::fromStdString(result.second));
                        } else {
                            QMessageBox::warning(safeDialog, "Connection Failed",
                                                 QString::fromStdString(result.second));
                        }
                    });

            watcher->setFuture(future);
        });

        connect(saveBtn, &QPushButton::clicked, [=, this]() {
            BitcoinProviders::ProviderConfig config;
            if (!validateAndBuildConfig(config)) {
                return;
            }

            const QString type = providerSelector->currentData().toString().trimmed();
            const QString rpcUrl = urlEdit->text().trimmed();
            const QString rpcUsername = userEdit->text().trimmed();
            const QString rpcPassword = passEdit->text();
            const bool allowInsecure = insecureCheck->isChecked();
            const bool enableFallback = fallbackCheck->isChecked();

            auto saveSetting = [this](const char* key, const std::string& value) -> bool {
                return m_settingsRepository->setUserSetting(m_currentUserId, key, value).success;
            };

            bool allSaved = saveSetting(kSettingsProviderTypeKey, type.toStdString());
            if (allSaved && type == "rpc") {
                allSaved =
                    saveSetting(kSettingsRpcUrlKey, rpcUrl.toStdString()) &&
                    saveSetting(kSettingsRpcUsernameKey, rpcUsername.toStdString()) &&
                    saveSetting(kSettingsRpcPasswordKey, rpcPassword.toStdString()) &&
                    saveSetting(kSettingsRpcAllowInsecureKey, allowInsecure ? "true" : "false") &&
                    saveSetting(kSettingsProviderFallbackKey, enableFallback ? "true" : "false");
            }

            if (!allSaved) {
                QMessageBox::warning(
                    dialog, "Save Failed",
                    "Failed to persist Bitcoin provider settings. Please try again.");
                return;
            }

            emit bitcoinProviderSettingsChanged(type, rpcUrl, rpcUsername, rpcPassword,
                                                allowInsecure, enableFallback);

            dialog->accept();
            loadAdvancedSettings();  // Refresh main UI summary
            QMessageBox::information(this, "Saved", "Bitcoin provider settings saved.");
        });

        dialog->exec();
        delete dialog;
    });

    // --- Hardware Wallet Section (Refactored to Floating Dialog) ---
    QFrame* hardwareSection = new QFrame(walletGroup);
    QVBoxLayout* hardwareSectionLayout = new QVBoxLayout(hardwareSection);
    hardwareSectionLayout->setContentsMargins(0, 10, 0, 10);
    hardwareSectionLayout->setSpacing(8);

    QLabel* hardwareHeader = new QLabel("Hardware Wallet (Bitcoin)", hardwareSection);
    hardwareHeader->setStyleSheet(QString("font-weight: 600; font-size: 16px; color: %1;")
                                      .arg(m_themeManager->textColor().name()));

    m_hardwareStatusLabel = new QLabel("No hardware wallet configured.", hardwareSection);
    m_hardwareStatusLabel->setProperty("class", "subtitle");
    m_hardwareStatusLabel->setWordWrap(true);

    QPushButton* configureHardwareButton =
        new QPushButton("Configure Hardware Wallet", hardwareSection);
    configureHardwareButton->setObjectName("configureHardwareButton");
    configureHardwareButton->setCursor(Qt::PointingHandCursor);
    configureHardwareButton->setMinimumWidth(200);
    configureHardwareButton->setStyleSheet(m_themeManager->getOutlinedButtonStyleSheet());

    hardwareSectionLayout->addWidget(hardwareHeader);
    hardwareSectionLayout->addWidget(m_hardwareStatusLabel);
    hardwareSectionLayout->addWidget(configureHardwareButton, 0, Qt::AlignLeft);

    walletLayout->addWidget(hardwareSection);

    m_mainLayout->addWidget(walletGroup);

    // Connect configuration button
    connect(configureHardwareButton, &QPushButton::clicked, this, [this]() {
        if (!m_settingsRepository || m_currentUserId <= 0) {
            QMessageBox::warning(this, "Not Signed In",
                                 "Please sign in to configure hardware wallet.");
            return;
        }

        QDialog* dialog = new QDialog(this);
        dialog->setWindowTitle("Configure Hardware Wallet");
        dialog->setModal(true);

        dialog->setWindowFlags(Qt::FramelessWindowHint | Qt::Dialog);
        dialog->setAttribute(Qt::WA_TranslucentBackground);
        dialog->setStyleSheet("QDialog { background-color: rgba(0, 0, 0, 150); }");

        QVBoxLayout* dialogLayout = new QVBoxLayout(dialog);
        dialogLayout->setContentsMargins(0, 0, 0, 0);
        dialogLayout->setAlignment(Qt::AlignCenter);

        // Card Frame (50% of active display, rectangular standard dialog shape)
        QFrame* card = new QFrame(dialog);
        configureHalfScreenDialogCard(dialog, card, QStringLiteral("hwCard"), this, m_themeManager);

        QVBoxLayout* cardLayout = new QVBoxLayout(card);
        cardLayout->setContentsMargins(24, 20, 24, 20);
        cardLayout->setSpacing(12);

        // Header
        QLabel* titleLabel = new QLabel("Hardware Wallet Setup", card);
        titleLabel->setStyleSheet(QString("font-size: 20px; font-weight: 700; color: %1;")
                                      .arg(m_themeManager->textColor().name()));
        cardLayout->addWidget(titleLabel);

        QLabel* descLabel = new QLabel("Connect your Trezor, Ledger, or Coldcard via USB.", card);
        descLabel->setWordWrap(true);
        descLabel->setStyleSheet(
            QString("font-size: 13px; color: %1;").arg(m_themeManager->subtitleColor().name()));
        cardLayout->addWidget(descLabel);

        // Scrollable form body so controls never clip on smaller displays
        QWidget* formContent = nullptr;
        QVBoxLayout* formLayout = nullptr;
        QScrollArea* formScrollArea = createDialogScrollArea(card, &formContent, &formLayout);
        cardLayout->addWidget(formScrollArea, 1);

        // Controls
        QComboBox* deviceSelector = new QComboBox(formContent);

        QPushButton* detectBtn = new QPushButton("Detect Devices", formContent);

        QLineEdit* pathEdit = new QLineEdit(formContent);
        pathEdit->setText("m/84'/0'/0'");
        pathEdit->setPlaceholderText("Derivation Path (e.g. m/84'/0'/0')");

        QCheckBox* testnetCheck = new QCheckBox("Use Testnet (btc/test3)", formContent);
        testnetCheck->setChecked(true);

        QLabel* statusLbl = new QLabel("Connect device and click Detect.", formContent);
        statusLbl->setWordWrap(true);
        statusLbl->setStyleSheet(QString("color: %1;").arg(m_themeManager->subtitleColor().name()));

        // Styling
        pathEdit->setStyleSheet(m_themeManager->getLineEditStyleSheet());

        deviceSelector->setStyleSheet(QString(R"(
          QComboBox {
              background-color: %1;
              border: 2px solid %2;
              border-radius: 8px;
              padding: 10px;
              color: %3;
          }
          QComboBox QAbstractItemView {
              background-color: %1;
              color: %3;
              selection-background-color: %4;
          }
      )")
                                          .arg(m_themeManager->surfaceColor().name())
                                          .arg(m_themeManager->secondaryColor().name())
                                          .arg(m_themeManager->textColor().name())
                                          .arg(m_themeManager->accentColor().name()));

        detectBtn->setStyleSheet(m_themeManager->getButtonStyleSheet());

        formLayout->addWidget(new QLabel("Device Selection:", formContent));
        QHBoxLayout* selLayout = new QHBoxLayout();
        selLayout->addWidget(deviceSelector, 1);
        selLayout->addWidget(detectBtn);
        formLayout->addLayout(selLayout);

        formLayout->addWidget(new QLabel("Derivation Path:", formContent));
        formLayout->addWidget(pathEdit);
        formLayout->addWidget(testnetCheck);
        formLayout->addWidget(statusLbl);
        formLayout->addStretch();

        // Buttons
        QHBoxLayout* actionLayout = new QHBoxLayout();
        QPushButton* importBtn = new QPushButton("Import Xpub", card);
        QPushButton* cancelBtn = new QPushButton("Close", card);

        importBtn->setStyleSheet(m_themeManager->getButtonStyleSheet());
        cancelBtn->setStyleSheet(m_themeManager->getButtonStyleSheet());

        actionLayout->addStretch();
        actionLayout->addWidget(cancelBtn);
        actionLayout->addWidget(importBtn);

        cardLayout->addLayout(actionLayout);
        dialogLayout->addWidget(card);

        // Logic: Detect Devices (async to keep UI responsive)
        connect(detectBtn, &QPushButton::clicked, [=]() {
            detectBtn->setEnabled(false);
            importBtn->setEnabled(false);
            statusLbl->setText("Scanning for devices...");

            QProcess* process = new QProcess(dialog);
            QTimer* timeoutTimer = new QTimer(process);
            timeoutTimer->setSingleShot(true);
            timeoutTimer->setInterval(10000);

            QPointer<QDialog> safeDialog(dialog);
            QPointer<QComboBox> safeSelector(deviceSelector);
            QPointer<QLabel> safeStatus(statusLbl);
            QPointer<QPushButton> safeDetectBtn(detectBtn);
            QPointer<QPushButton> safeImportBtn(importBtn);
            auto finishedFlag = std::make_shared<bool>(false);

            auto restoreButtons = [safeDetectBtn, safeImportBtn]() {
                if (safeDetectBtn) {
                    safeDetectBtn->setEnabled(true);
                }
                if (safeImportBtn) {
                    safeImportBtn->setEnabled(true);
                }
            };

            connect(timeoutTimer, &QTimer::timeout, process,
                    [process, safeStatus, restoreButtons, finishedFlag]() {
                        if (*finishedFlag) {
                            return;
                        }
                        *finishedFlag = true;
                        process->kill();
                        if (safeStatus) {
                            safeStatus->setText("Error: Detection timed out.");
                        }
                        restoreButtons();
                        process->deleteLater();
                    });

            connect(process, &QProcess::errorOccurred, process,
                    [process, timeoutTimer, safeStatus, restoreButtons,
                     finishedFlag](QProcess::ProcessError error) {
                        if (*finishedFlag) {
                            return;
                        }
                        if (error == QProcess::FailedToStart) {
                            *finishedFlag = true;
                            timeoutTimer->stop();
                            if (safeStatus) {
                                safeStatus->setText(
                                    "Error: HWI tool ('hwi') not found. Please install HWI and "
                                    "ensure it is in your PATH.");
                            }
                            restoreButtons();
                            process->deleteLater();
                        }
                    });

            connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), process,
                    [process, timeoutTimer, safeDialog, safeSelector, safeStatus, restoreButtons,
                     finishedFlag](int exitCode, QProcess::ExitStatus exitStatus) {
                        if (*finishedFlag) {
                            return;
                        }
                        *finishedFlag = true;
                        timeoutTimer->stop();
                        const QString output =
                            QString::fromUtf8(process->readAllStandardOutput()).trimmed();
                        const QString errorOutput =
                            QString::fromUtf8(process->readAllStandardError()).trimmed();
                        process->deleteLater();

                        if (!safeDialog || !safeSelector || !safeStatus) {
                            return;
                        }
                        restoreButtons();

                        if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                            safeStatus->setText(errorOutput.isEmpty()
                                                    ? "Error running HWI detection."
                                                    : errorOutput);
                            return;
                        }

                        if (output.isEmpty()) {
                            safeStatus->setText(errorOutput.isEmpty() ? "No devices found."
                                                                      : errorOutput);
                            return;
                        }

                        QJsonParseError err;
                        QJsonDocument doc = QJsonDocument::fromJson(output.toUtf8(), &err);
                        if (err.error != QJsonParseError::NoError || !doc.isArray()) {
                            safeStatus->setText("Error parsing HWI response.");
                            return;
                        }

                        safeSelector->clear();
                        for (const auto& val : doc.array()) {
                            if (!val.isObject()) {
                                continue;
                            }
                            QJsonObject obj = val.toObject();
                            QString type = obj["type"].toString();
                            QString model = obj["model"].toString();
                            QString label = model.isEmpty() ? type : model;
                            if (label.trimmed().isEmpty()) {
                                label = "Hardware Wallet";
                            }

                            QVariantMap data;
                            data["fingerprint"] = obj["fingerprint"].toString();
                            safeSelector->addItem(label, data);
                        }

                        if (safeSelector->count() > 0) {
                            safeStatus->setText(
                                QString("Found %1 device(s).").arg(safeSelector->count()));
                        } else {
                            safeStatus->setText("No compatible devices found.");
                        }
                    });

            timeoutTimer->start();
            process->start("hwi", QStringList() << "enumerate");
        });

        // Logic: Import Xpub (async to keep UI responsive)
        connect(importBtn, &QPushButton::clicked, [=, this]() {
            if (!m_walletRepository || m_currentUserId <= 0) {
                QMessageBox::warning(dialog, "Unavailable",
                                     "Wallet repository is not available. Please sign in again.");
                return;
            }
            if (deviceSelector->count() == 0) {
                statusLbl->setText("Please detect a device first.");
                return;
            }

            const QString path = pathEdit->text().trimmed();
            if (path.isEmpty()) {
                statusLbl->setText("Please enter a derivation path.");
                return;
            }

            QVariantMap deviceData = deviceSelector->currentData().toMap();
            QString fingerprint = deviceData["fingerprint"].toString();

            QStringList args;
            if (testnetCheck->isChecked()) {
                args << "--testnet";
            }
            if (!fingerprint.isEmpty()) {
                args << "-f" << fingerprint;
            }
            args << "getxpub" << path;

            statusLbl->setText("Requesting public key from device...");
            detectBtn->setEnabled(false);
            importBtn->setEnabled(false);

            QProcess* process = new QProcess(dialog);
            QTimer* timeoutTimer = new QTimer(process);
            timeoutTimer->setSingleShot(true);
            timeoutTimer->setInterval(15000);

            QPointer<QDialog> safeDialog(dialog);
            QPointer<QLabel> safeStatus(statusLbl);
            QPointer<QPushButton> safeDetectBtn(detectBtn);
            QPointer<QPushButton> safeImportBtn(importBtn);
            auto finishedFlag = std::make_shared<bool>(false);

            auto restoreButtons = [safeDetectBtn, safeImportBtn]() {
                if (safeDetectBtn) {
                    safeDetectBtn->setEnabled(true);
                }
                if (safeImportBtn) {
                    safeImportBtn->setEnabled(true);
                }
            };

            connect(timeoutTimer, &QTimer::timeout, process,
                    [process, safeStatus, restoreButtons, finishedFlag]() {
                        if (*finishedFlag) {
                            return;
                        }
                        *finishedFlag = true;
                        process->kill();
                        if (safeStatus) {
                            safeStatus->setText("Error: Device request timed out.");
                        }
                        restoreButtons();
                        process->deleteLater();
                    });

            connect(process, &QProcess::errorOccurred, process,
                    [process, timeoutTimer, safeStatus, restoreButtons,
                     finishedFlag](QProcess::ProcessError error) {
                        if (*finishedFlag) {
                            return;
                        }
                        if (error == QProcess::FailedToStart) {
                            *finishedFlag = true;
                            timeoutTimer->stop();
                            if (safeStatus) {
                                safeStatus->setText(
                                    "Error: HWI tool ('hwi') not found. Please install HWI and "
                                    "ensure it is in your PATH.");
                            }
                            restoreButtons();
                            process->deleteLater();
                        }
                    });

            connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), process,
                    [this, process, timeoutTimer, safeDialog, safeStatus, restoreButtons,
                     finishedFlag, path](int exitCode, QProcess::ExitStatus exitStatus) {
                        if (*finishedFlag) {
                            return;
                        }
                        *finishedFlag = true;
                        timeoutTimer->stop();
                        const QString output =
                            QString::fromUtf8(process->readAllStandardOutput()).trimmed();
                        const QString errorOutput =
                            QString::fromUtf8(process->readAllStandardError()).trimmed();
                        process->deleteLater();

                        if (!safeDialog || !safeStatus) {
                            return;
                        }
                        restoreButtons();

                        if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                            safeStatus->setText(errorOutput.isEmpty() ? "Failed to retrieve xpub."
                                                                      : errorOutput);
                            return;
                        }

                        QJsonParseError parseError;
                        QJsonDocument doc = QJsonDocument::fromJson(output.toUtf8(), &parseError);
                        QString xpub = output;
                        if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
                            const QJsonObject obj = doc.object();
                            if (obj.contains("error")) {
                                safeStatus->setText(
                                    obj.value("error").toString("Failed to retrieve xpub."));
                                return;
                            }
                            if (obj.contains("xpub")) {
                                xpub = obj.value("xpub").toString().trimmed();
                            }
                        }

                        if (xpub.isEmpty() || xpub.contains("error", Qt::CaseInsensitive)) {
                            safeStatus->setText(errorOutput.isEmpty() ? "Failed to retrieve xpub."
                                                                      : errorOutput);
                            return;
                        }

                        if (!m_walletRepository || m_currentUserId <= 0) {
                            safeStatus->setText("Wallet repository is unavailable.");
                            return;
                        }

                        // Save to wallet
                        auto wallets =
                            m_walletRepository->getWalletsByType(m_currentUserId, "bitcoin", true);
                        if (wallets.success && !wallets.data.empty()) {
                            auto updateRes = m_walletRepository->updateWallet(
                                wallets.data.front().id, std::nullopt, path.toStdString(),
                                xpub.toStdString());
                            if (updateRes.success) {
                                safeDialog->accept();
                                loadAdvancedSettings();
                                QMessageBox::information(this, "Success",
                                                         "Hardware wallet imported successfully.");
                            } else {
                                safeStatus->setText("Database error saving wallet.");
                            }
                        } else {
                            safeStatus->setText("No Bitcoin wallet found for user.");
                        }
                    });

            timeoutTimer->start();
            process->start("hwi", args);
        });

        connect(cancelBtn, &QPushButton::clicked, dialog, &QDialog::reject);
        dialog->exec();
        delete dialog;
    });

    // Add stretch at the end
    m_mainLayout->addStretch();
}

void QtSettingsUI::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateScrollAreaWidth();
}

void QtSettingsUI::updateScrollAreaWidth() {
    if (m_scrollArea && m_leftSpacer && m_rightSpacer && m_centeringLayout) {
        int windowWidth = this->width();
        int windowHeight = this->height();

        if (windowWidth <= 0 || windowHeight <= 0) {
            return;
        }

        m_scrollArea->setMinimumWidth(0);

        // Apply a 55% maximum width for large and ultra-wide screens
        // to keep content centered and readable in the user's focus area.
        if (windowWidth > 1200) {
            int targetWidth =
                qBound(qMin(660, windowWidth), static_cast<int>(windowWidth * 0.55), windowWidth);
            m_scrollArea->setMaximumWidth(targetWidth);

            // Enable spacers for centering without locking minimumWidth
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
}

void QtSettingsUI::applyTheme() {
    updateStyles();

    if (m_themeManager && m_themeSelector) {
        ThemeType currentTheme = m_themeManager->getCurrentTheme();
        int newIndex = m_themeSelector->findData(static_cast<int>(currentTheme));
        if (m_themeSelector->currentIndex() != newIndex) {
            m_themeSelector->blockSignals(true);
            m_themeSelector->setCurrentIndex(newIndex);
            m_themeSelector->blockSignals(false);
        }
    }
}

void QtSettingsUI::updateStyles() {
    // Early return if theme manager hasn't been set
    if (!m_themeManager) {
        return;
    }

    const QString bgColor = m_themeManager->backgroundColor().name();
    const QString textColor = m_themeManager->textColor().name();
    const QString surfaceColor = m_themeManager->surfaceColor().name();
    const QString accentColor = m_themeManager->accentColor().name();
    const QString subtitleColor = m_themeManager->subtitleColor().name();
    const QString secondaryColor = m_themeManager->secondaryColor().name();

    // Update layout spacing and margins based on new theme
    if (m_mainLayout) {
        m_mainLayout->setContentsMargins(m_themeManager->spacing(6),  // 24px
                                         m_themeManager->spacing(5),  // 20px
                                         m_themeManager->spacing(6),  // 24px
                                         m_themeManager->spacing(5)   // 20px
        );
        m_mainLayout->setSpacing(m_themeManager->spacing(4));  // 16px
    }

    // Style scroll area with explicit background color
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
                                        .arg(bgColor)
                                        .arg(secondaryColor)
                                        .arg(accentColor));
    }

    // Style center container with explicit background color
    if (m_centerContainer) {
        m_centerContainer->setStyleSheet(
            QString("QWidget#centerContainer { background-color: %1; }").arg(bgColor));
    }

    // Set main widget background
    this->setStyleSheet(QString("QtSettingsUI { background-color: %1; }").arg(bgColor));

    // Title label styling
    if (m_titleLabel) {
        m_titleLabel->setStyleSheet(
            QString("QLabel { color: %1; background-color: transparent; }").arg(textColor));
        m_titleLabel->setFont(m_themeManager->titleFont());
    }

    // Style 2FA labels directly
    QString labelSubtitleStyle =
        QString("QLabel { color: %1; background-color: transparent; }").arg(subtitleColor);
    QString labelTitleStyle =
        QString("QLabel { color: %1; background-color: transparent; }").arg(textColor);

    if (m_appearanceTitleLabel) {
        m_appearanceTitleLabel->setStyleSheet(
            QString("QLabel { color: %1; font-size: 16px; font-weight: 600; "
                    "background-color: transparent; }")
                .arg(textColor));
    }
    if (m_appearanceDescriptionLabel) {
        m_appearanceDescriptionLabel->setStyleSheet(labelSubtitleStyle);
    }
    if (m_2FATitleLabel) {
        m_2FATitleLabel->setStyleSheet(labelTitleStyle);
        m_2FATitleLabel->setFont(m_themeManager->titleFont());
    }
    if (m_2FADescriptionLabel) {
        m_2FADescriptionLabel->setStyleSheet(labelSubtitleStyle);
    }
    if (m_2FAStatusLabel) {
        m_2FAStatusLabel->setStyleSheet(labelSubtitleStyle);
    }
    if (m_walletPlaceholder) {
        m_walletPlaceholder->setStyleSheet(labelSubtitleStyle);
    }
    if (m_btcProviderStatusLabel) {
        m_btcProviderStatusLabel->setStyleSheet(labelSubtitleStyle);
    }
    if (m_hardwareStatusLabel) {
        m_hardwareStatusLabel->setStyleSheet(labelSubtitleStyle);
    }

    // Group box styling
    QString groupBoxStyle = QString(R"(
        QGroupBox {
            background-color: %1;
            border: 1px solid %2;
            border-radius: 8px;
            margin-top: 10px;
            padding-top: 22px;
            font-size: 15px;
            font-weight: 600;
            color: %3;
        }
        QGroupBox::title {
            subcontrol-origin: margin;
            subcontrol-position: top left;
            left: 12px;
            padding: 0 3px;
            margin-top: 4px;
        }
    )")
                                .arg(surfaceColor)
                                .arg(secondaryColor)
                                .arg(textColor);

    // Apply to all group boxes
    for (QGroupBox* groupBox : findChildren<QGroupBox*>()) {
        groupBox->setStyleSheet(groupBoxStyle);
    }

    // Combo box styling
    const QColor accentQColor = m_themeManager->accentColor();
    const QString comboHoverTint = QString("rgba(%1, %2, %3, 28)")
                                       .arg(accentQColor.red())
                                       .arg(accentQColor.green())
                                       .arg(accentQColor.blue());
    QString comboBoxStyle = QString(R"(
        QComboBox {
            background-color: %1;
            color: %2;
            border: 2px solid %3;
            border-radius: 8px;
            padding: 8px 34px 8px 12px;
            min-width: 200px;
            font-weight: 500;
        }
        QComboBox:hover {
            background-color: %5;
            border-color: %4;
        }
        QComboBox:focus, QComboBox:on {
            border-color: %4;
        }
        QComboBox::drop-down {
            subcontrol-origin: padding;
            subcontrol-position: top right;
            width: 32px;
            border: none;
            background: transparent;
        }
        QComboBox::down-arrow {
            image: none;
            border: none;
            width: 0px;
            height: 0px;
        }
        QComboBox QAbstractItemView {
            background-color: %6;
            color: %2;
            border: 1px solid %3;
            border-radius: 8px;
            padding: 4px;
            outline: none;
            selection-background-color: %4;
            selection-color: #ffffff;
        }
        QComboBox QAbstractItemView::item {
            padding: 8px 12px;
            min-height: 24px;
            border-radius: 6px;
        }
    )")
                                .arg(bgColor)
                                .arg(textColor)
                                .arg(secondaryColor)
                                .arg(accentColor)
                                .arg(comboHoverTint)
                                .arg(surfaceColor);

    if (m_themeSelector) {
        m_themeSelector->setStyleSheet(comboBoxStyle);
        m_themeSelector->setFont(m_themeManager->textFont());
    }

    // Button styling for 2FA buttons
    QString buttonStyle = QString(R"(
        QPushButton {
            background-color: %1;
            color: %2;
            border: 2px solid %3;
            border-radius: 8px;
            padding: 8px 16px;
            font-weight: 600;
            min-height: 20px;
        }
        QPushButton:hover {
            background-color: %4;
            border-color: %3;
        }
        QPushButton:pressed {
            background-color: %5;
        }
    )")
                              .arg(surfaceColor)
                              .arg(textColor)
                              .arg(accentColor)
                              .arg(m_themeManager->secondaryColor().lighter(110).name())
                              .arg(m_themeManager->accentColor().darker(120).name());

    if (m_enable2FAButton) {
        m_enable2FAButton->setStyleSheet(buttonStyle);
    }
    if (m_disable2FAButton) {
        m_disable2FAButton->setStyleSheet(buttonStyle);
    }

    // Update outlined buttons
    QPushButton* providerBtn = findChild<QPushButton*>("configureProviderButton");
    if (providerBtn) {
        providerBtn->setStyleSheet(m_themeManager->getOutlinedButtonStyleSheet());
    }

    QPushButton* hardwareBtn = findChild<QPushButton*>("configureHardwareButton");
    if (hardwareBtn) {
        hardwareBtn->setStyleSheet(m_themeManager->getOutlinedButtonStyleSheet());
    }

    // Force visual refresh
    update();
}

void QtSettingsUI::update2FAStatus() {
    const std::string currentUser = getCurrentUsername();
    if (currentUser.empty()) {
        if (m_2FAStatusLabel) {
            m_2FAStatusLabel->setText("Please sign in to manage 2FA settings.");
        }
        if (m_enable2FAButton)
            m_enable2FAButton->hide();
        if (m_disable2FAButton)
            m_disable2FAButton->hide();
        return;
    }

    const Auth::TwoFactorStatus status = Auth::GetTwoFactorStatus(currentUser);

    if (status == Auth::TwoFactorStatus::ERROR_STATUS) {
        if (m_2FAStatusLabel) {
            m_2FAStatusLabel->setText("Unable to determine two-factor authentication status.");
            m_2FAStatusLabel->setProperty("status", "error");
            m_2FAStatusLabel->style()->unpolish(m_2FAStatusLabel);
            m_2FAStatusLabel->style()->polish(m_2FAStatusLabel);
        }
        if (m_enable2FAButton)
            m_enable2FAButton->hide();
        if (m_disable2FAButton)
            m_disable2FAButton->hide();
        return;
    }

    const bool isEnabled = status == Auth::TwoFactorStatus::ENABLED;

    if (isEnabled) {
        if (m_2FAStatusLabel) {
            m_2FAStatusLabel->setText("✓ Two-factor authentication is enabled");
            // We can use dynamic properties for semantic coloring if needed
            m_2FAStatusLabel->setProperty("status", "success");
            m_2FAStatusLabel->style()->unpolish(m_2FAStatusLabel);
            m_2FAStatusLabel->style()->polish(m_2FAStatusLabel);
        }
        if (m_enable2FAButton)
            m_enable2FAButton->hide();
        if (m_disable2FAButton) {
            m_disable2FAButton->show();
            m_disable2FAButton->setEnabled(true);
        }
    } else {
        if (m_2FAStatusLabel) {
            m_2FAStatusLabel->setText("Two-factor authentication is disabled");
            m_2FAStatusLabel->setProperty("status", "normal");
            m_2FAStatusLabel->style()->unpolish(m_2FAStatusLabel);
            m_2FAStatusLabel->style()->polish(m_2FAStatusLabel);
        }
        if (m_enable2FAButton) {
            m_enable2FAButton->show();
            m_enable2FAButton->setEnabled(true);
        }
        if (m_disable2FAButton)
            m_disable2FAButton->hide();
    }
}

void QtSettingsUI::refresh2FAStatus() {
    update2FAStatus();
    loadAdvancedSettings();
}

void QtSettingsUI::loadAdvancedSettings() {
    if (!m_btcProviderStatusLabel && !m_hardwareStatusLabel) {
        return;
    }

    if (!m_settingsRepository || m_currentUserId <= 0) {
        if (m_btcProviderStatusLabel) {
            m_btcProviderStatusLabel->setText("Sign in to configure provider settings.");
        }
        if (m_hardwareStatusLabel) {
            m_hardwareStatusLabel->setText("Sign in to manage hardware wallets.");
        }
        return;
    }

    if (m_btcProviderStatusLabel) {
        std::vector<std::string> keys = {kSettingsProviderTypeKey, kSettingsRpcUrlKey,
                                         kSettingsProviderFallbackKey};
        auto settingsResult = m_settingsRepository->getUserSettings(m_currentUserId, keys);
        if (!settingsResult.success) {
            m_btcProviderStatusLabel->setText("Unable to load provider settings.");
        } else {
            const auto& settings = settingsResult.data;
            auto providerIt = settings.find(kSettingsProviderTypeKey);
            const QString provider = providerIt != settings.end()
                                         ? QString::fromStdString(providerIt->second).trimmed()
                                         : QStringLiteral("blockcypher");

            if (provider == "rpc") {
                auto urlIt = settings.find(kSettingsRpcUrlKey);
                const QString rpcUrl = urlIt != settings.end()
                                           ? QString::fromStdString(urlIt->second).trimmed()
                                           : QString();
                auto fallbackIt = settings.find(kSettingsProviderFallbackKey);
                const bool fallbackEnabled = fallbackIt == settings.end() ||
                                             fallbackIt->second == "true" ||
                                             fallbackIt->second == "1";

                if (rpcUrl.isEmpty()) {
                    m_btcProviderStatusLabel->setText(
                        "Bitcoin Core RPC selected (URL not configured).");
                } else {
                    m_btcProviderStatusLabel->setText(
                        fallbackEnabled
                            ? QString("Bitcoin Core RPC: %1 (fallback to BlockCypher enabled)")
                                  .arg(rpcUrl)
                            : QString("Bitcoin Core RPC: %1").arg(rpcUrl));
                }
            } else {
                m_btcProviderStatusLabel->setText("BlockCypher (default)");
            }
        }
    }

    if (m_hardwareStatusLabel) {
        if (!m_walletRepository) {
            m_hardwareStatusLabel->setText("Hardware wallet status unavailable.");
        } else {
            auto walletResult =
                m_walletRepository->getWalletsByType(m_currentUserId, "bitcoin", true);
            if (!walletResult.success) {
                m_hardwareStatusLabel->setText("Unable to load hardware wallet status.");
            } else if (walletResult.data.empty()) {
                m_hardwareStatusLabel->setText("No Bitcoin wallet found.");
            } else {
                const auto& wallet = walletResult.data.front();
                if (wallet.extendedPublicKey.has_value() && !wallet.extendedPublicKey->empty()) {
                    const QString xpub = QString::fromStdString(*wallet.extendedPublicKey);
                    const QString preview =
                        xpub.size() > 16 ? QString("%1…%2").arg(xpub.left(8), xpub.right(6)) : xpub;
                    m_hardwareStatusLabel->setText(
                        QString("Hardware wallet xpub imported (%1).").arg(preview));
                } else {
                    m_hardwareStatusLabel->setText("No hardware wallet xpub stored.");
                }
            }
        }
    }
}

void QtSettingsUI::onEnable2FAClicked() {
    const std::string currentUser = getCurrentUsername();
    if (currentUser.empty()) {
        QMessageBox::warning(this, "Not Signed In", "Please sign in to manage 2FA settings.");
        return;
    }

    // Step 1: Password confirmation dialog
    QtPasswordConfirmDialog passwordDialog(QString::fromStdString(currentUser),
                                           "Enable Two-Factor Authentication",
                                           "Please enter your password to enable 2FA:", this);

    if (passwordDialog.exec() != QDialog::Accepted || !passwordDialog.isConfirmed()) {
        return;
    }

    // Step 2: Generate TOTP secret and get QR code URI, then wipe local password copies
    QString password = passwordDialog.getPassword();
    std::string passwordStd = password.toStdString();
    Auth::TwoFactorSetupData setupData = Auth::InitiateTwoFactorSetup(currentUser, passwordStd);
    password.fill(QChar('\0'));
    password.clear();
    std::fill(passwordStd.begin(), passwordStd.end(), '\0');
    passwordStd.clear();

    if (!setupData.success) {
        QMessageBox::warning(this, "Error",
                             QString("Failed to initialize 2FA: %1")
                                 .arg(QString::fromStdString(setupData.errorMessage)));
        return;
    }

    const QString bgColor = m_themeManager->backgroundColor().name();
    const QString surfaceColor = m_themeManager->surfaceColor().name();
    const QString textColor = m_themeManager->textColor().name();
    const QString subtitleColor = m_themeManager->subtitleColor().name();
    const QString secondaryColor = m_themeManager->secondaryColor().name();
    const QString accentColor = m_themeManager->accentColor().name();
    const QString errorColor = m_themeManager->errorColor().name();
    const QString successColor = m_themeManager->successColor().name();

    // Step 3: Show themed QR code + inline verification dialog
    QDialog setupDialog(this);
    setupDialog.setWindowTitle("Set Up Two-Factor Authentication");
    setupDialog.setModal(true);
    setupDialog.setMinimumWidth(440);
    setupDialog.setStyleSheet(
        QString("QDialog { background-color: %1; color: %2; }").arg(bgColor, textColor));

    QVBoxLayout* layout = new QVBoxLayout(&setupDialog);
    layout->setSpacing(14);
    layout->setContentsMargins(24, 24, 24, 24);

    QLabel* titleLabel = new QLabel("Set Up Authenticator App", &setupDialog);
    titleLabel->setAlignment(Qt::AlignCenter);
    titleLabel->setStyleSheet(
        QString("QLabel { color: %1; font-size: 18px; font-weight: 700; background: transparent; }")
            .arg(textColor));
    layout->addWidget(titleLabel);

    QLabel* instructionsLabel = new QLabel(
        "Scan this QR code with your authenticator app "
        "(Google Authenticator, Authy, Microsoft Authenticator, etc.).",
        &setupDialog);
    instructionsLabel->setAlignment(Qt::AlignCenter);
    instructionsLabel->setWordWrap(true);
    instructionsLabel->setStyleSheet(
        QString("QLabel { color: %1; font-size: 13px; background: transparent; }")
            .arg(subtitleColor));
    layout->addWidget(instructionsLabel);

    // QR Code inside a white framed container for high-contrast scanning on dark themes
    QFrame* qrFrame = new QFrame(&setupDialog);
    qrFrame->setStyleSheet(
        QString("QFrame { background-color: #ffffff; border: 1px solid %1; border-radius: 12px; }")
            .arg(secondaryColor));
    QVBoxLayout* qrFrameLayout = new QVBoxLayout(qrFrame);
    qrFrameLayout->setContentsMargins(10, 10, 10, 10);
    qrFrameLayout->setAlignment(Qt::AlignCenter);

    QLabel* qrLabel = new QLabel(qrFrame);
    qrLabel->setAlignment(Qt::AlignCenter);
    qrLabel->setStyleSheet("QLabel { background-color: transparent; color: #0f172a; }");

    QR::QRData qrData;
    QImage qrImage;
    if (QR::GenerateQRCode(setupData.otpauthUri, qrData)) {
        qrImage = renderQRCodeImage(qrData, 220);
    }
    if (!qrImage.isNull()) {
        qrLabel->setPixmap(QPixmap::fromImage(qrImage));
    } else {
        qrLabel->setMinimumSize(200, 120);
        qrLabel->setWordWrap(true);
        qrLabel->setText("QR code generation failed.\nUse the manual entry key below.");
    }
    qrFrameLayout->addWidget(qrLabel);

    QHBoxLayout* qrCenterLayout = new QHBoxLayout();
    qrCenterLayout->addStretch();
    qrCenterLayout->addWidget(qrFrame);
    qrCenterLayout->addStretch();
    layout->addLayout(qrCenterLayout);

    // Manual entry option
    QLabel* manualLabel = new QLabel("Or enter this setup key manually:", &setupDialog);
    manualLabel->setAlignment(Qt::AlignCenter);
    manualLabel->setStyleSheet(
        QString("QLabel { color: %1; font-size: 12px; background: transparent; }")
            .arg(subtitleColor));
    layout->addWidget(manualLabel);

    // Secret key display with copy button + auto-clear
    const QString secretText = QString::fromStdString(setupData.secretBase32);
    QHBoxLayout* secretLayout = new QHBoxLayout();
    secretLayout->setSpacing(8);

    QLineEdit* secretEdit = new QLineEdit(&setupDialog);
    secretEdit->setText(secretText);
    secretEdit->setReadOnly(true);
    secretEdit->setAlignment(Qt::AlignCenter);
    secretEdit->setFont(m_themeManager->monoFont());
    secretEdit->setStyleSheet(m_themeManager->getLineEditStyleSheet());
    secretLayout->addWidget(secretEdit, 1);

    QPushButton* copyButton = new QPushButton("Copy", &setupDialog);
    copyButton->setCursor(Qt::PointingHandCursor);
    copyButton->setMinimumWidth(84);
    copyButton->setStyleSheet(m_themeManager->getOutlinedButtonStyleSheet());
    connect(copyButton, &QPushButton::clicked, &setupDialog, [copyButton, secretText]() {
        QGuiApplication::clipboard()->setText(secretText);
        copyButton->setText("Copied!");
        copyButton->setEnabled(false);
        QTimer::singleShot(2000, copyButton, [copyButton]() {
            copyButton->setText("Copy");
            copyButton->setEnabled(true);
        });
        // Clear the clipboard after 60 seconds if it still contains this TOTP secret
        QTimer::singleShot(60000, QCoreApplication::instance(), [secretText]() {
            if (QClipboard* clipboard = QGuiApplication::clipboard()) {
                if (clipboard->text() == secretText) {
                    clipboard->clear();
                }
            }
        });
    });
    secretLayout->addWidget(copyButton);
    layout->addLayout(secretLayout);

    // Verification code entry
    layout->addSpacing(6);
    QLabel* verifyLabel =
        new QLabel("Enter the 6-digit code from your authenticator app:", &setupDialog);
    verifyLabel->setAlignment(Qt::AlignCenter);
    verifyLabel->setStyleSheet(
        QString("QLabel { color: %1; font-size: 13px; font-weight: 600; background: transparent; }")
            .arg(textColor));
    layout->addWidget(verifyLabel);

    QLineEdit* codeEdit = new QLineEdit(&setupDialog);
    codeEdit->setMaxLength(6);
    codeEdit->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("^\\d{0,6}$")), codeEdit));
    codeEdit->setAlignment(Qt::AlignCenter);
    codeEdit->setPlaceholderText("000000");
    QFont codeFont = m_themeManager->monoFont();
    codeFont.setPointSize(18);
    codeFont.setBold(true);
    codeEdit->setFont(codeFont);
    codeEdit->setStyleSheet(m_themeManager->getLineEditStyleSheet());
    layout->addWidget(codeEdit);

    // Inline error label so failed attempts keep the dialog open for retry
    QLabel* verifyErrorLabel = new QLabel(&setupDialog);
    verifyErrorLabel->setAlignment(Qt::AlignCenter);
    verifyErrorLabel->setWordWrap(true);
    verifyErrorLabel->setStyleSheet(
        QString("QLabel { color: %1; font-size: 12px; background: transparent; }").arg(errorColor));
    verifyErrorLabel->hide();
    layout->addWidget(verifyErrorLabel);

    // Action buttons
    QHBoxLayout* dialogButtonLayout = new QHBoxLayout();
    dialogButtonLayout->setSpacing(10);

    QPushButton* cancelBtn = new QPushButton("Cancel", &setupDialog);
    cancelBtn->setCursor(Qt::PointingHandCursor);
    cancelBtn->setMinimumWidth(110);
    cancelBtn->setStyleSheet(QString(R"(
        QPushButton {
            background-color: %1;
            color: %2;
            border: 1px solid %3;
            border-radius: 8px;
            padding: 10px 18px;
            font-weight: 500;
        }
        QPushButton:hover {
            border-color: %4;
        }
    )")
                                 .arg(surfaceColor, textColor, secondaryColor, accentColor));

    QPushButton* verifyBtn = new QPushButton("Verify & Enable", &setupDialog);
    verifyBtn->setCursor(Qt::PointingHandCursor);
    verifyBtn->setMinimumWidth(140);
    verifyBtn->setDefault(true);
    verifyBtn->setStyleSheet(QString(R"(
        QPushButton {
            background-color: %1;
            color: #ffffff;
            border: none;
            border-radius: 8px;
            padding: 10px 20px;
            font-weight: 600;
        }
        QPushButton:hover {
            background-color: %2;
        }
        QPushButton:pressed {
            background-color: %3;
        }
    )")
                                 .arg(accentColor,
                                      m_themeManager->accentColor().lighter(115).name(),
                                      m_themeManager->accentColor().darker(110).name()));

    dialogButtonLayout->addWidget(cancelBtn);
    dialogButtonLayout->addStretch();
    dialogButtonLayout->addWidget(verifyBtn);
    layout->addLayout(dialogButtonLayout);

    std::vector<std::string> backupCodes;
    bool setupConfirmed = false;

    auto attemptVerify = [&]() {
        const QString code = codeEdit->text().trimmed();
        if (code.length() != 6) {
            verifyErrorLabel->setText("Please enter a valid 6-digit verification code.");
            verifyErrorLabel->show();
            codeEdit->setFocus();
            codeEdit->selectAll();
            return;
        }

        backupCodes.clear();
        Auth::AuthResponse confirmResult =
            Auth::ConfirmTwoFactorSetup(currentUser, code.toStdString(), &backupCodes);

        if (confirmResult.success()) {
            setupConfirmed = true;
            setupDialog.accept();
        } else {
            verifyErrorLabel->setText(QString::fromStdString(confirmResult.message));
            verifyErrorLabel->show();
            codeEdit->clear();
            codeEdit->setFocus();
        }
    };

    connect(cancelBtn, &QPushButton::clicked, &setupDialog, &QDialog::reject);
    connect(verifyBtn, &QPushButton::clicked, &setupDialog, attemptVerify);
    connect(codeEdit, &QLineEdit::returnPressed, &setupDialog, attemptVerify);

    codeEdit->setFocus();
    setupDialog.exec();

    if (!setupConfirmed) {
        Auth::CancelTwoFactorSetup(currentUser);
        return;
    }

    update2FAStatus();

    // Step 4: Present one-time backup codes in a dedicated selectable/copyable dialog
    QDialog backupDialog(this);
    backupDialog.setWindowTitle("Save Your 2FA Backup Codes");
    backupDialog.setModal(true);
    backupDialog.setMinimumWidth(460);
    backupDialog.setStyleSheet(
        QString("QDialog { background-color: %1; color: %2; }").arg(bgColor, textColor));

    QVBoxLayout* backupLayout = new QVBoxLayout(&backupDialog);
    backupLayout->setSpacing(14);
    backupLayout->setContentsMargins(24, 24, 24, 24);

    QLabel* backupTitle = new QLabel("✓ Two-Factor Authentication Enabled", &backupDialog);
    backupTitle->setAlignment(Qt::AlignLeft);
    backupTitle->setStyleSheet(
        QString("QLabel { color: %1; font-size: 17px; font-weight: 700; background: transparent; }")
            .arg(successColor));
    backupLayout->addWidget(backupTitle);

    QLabel* backupWarning = new QLabel(
        "Save these one-time backup codes in a secure location. Each code can only be used once "
        "to recover access if you lose your authenticator app. These codes will not be shown "
        "again.",
        &backupDialog);
    backupWarning->setWordWrap(true);
    backupWarning->setStyleSheet(
        QString("QLabel { color: %1; font-size: 13px; background: transparent; }")
            .arg(subtitleColor));
    backupLayout->addWidget(backupWarning);

    QStringList formattedCodes;
    formattedCodes.reserve(static_cast<qsizetype>(backupCodes.size()));
    for (const auto& backupCode : backupCodes) {
        formattedCodes.append(QString::fromStdString(backupCode));
    }
    const QString allCodesText = formattedCodes.join("\n");

    QPlainTextEdit* codesView = new QPlainTextEdit(&backupDialog);
    codesView->setPlainText(allCodesText);
    codesView->setReadOnly(true);
    codesView->setFont(m_themeManager->monoFont());
    codesView->setMinimumHeight(185);
    codesView->setStyleSheet(QString(R"(
        QPlainTextEdit {
            background-color: %1;
            color: %2;
            border: 1px solid %3;
            border-radius: 8px;
            padding: 12px;
            selection-background-color: %4;
            selection-color: #ffffff;
        }
    )")
                                 .arg(surfaceColor, textColor, secondaryColor, accentColor));
    backupLayout->addWidget(codesView);

    QHBoxLayout* backupBtnLayout = new QHBoxLayout();
    backupBtnLayout->setSpacing(10);

    QPushButton* copyCodesBtn = new QPushButton("Copy All Codes", &backupDialog);
    copyCodesBtn->setCursor(Qt::PointingHandCursor);
    copyCodesBtn->setStyleSheet(m_themeManager->getOutlinedButtonStyleSheet());
    connect(copyCodesBtn, &QPushButton::clicked, &backupDialog, [copyCodesBtn, allCodesText]() {
        QGuiApplication::clipboard()->setText(allCodesText);
        copyCodesBtn->setText("Copied!");
        copyCodesBtn->setEnabled(false);
        QTimer::singleShot(2000, copyCodesBtn, [copyCodesBtn]() {
            copyCodesBtn->setText("Copy All Codes");
            copyCodesBtn->setEnabled(true);
        });
    });

    QPushButton* doneBtn = new QPushButton("I've Saved My Codes", &backupDialog);
    doneBtn->setCursor(Qt::PointingHandCursor);
    doneBtn->setDefault(true);
    doneBtn->setStyleSheet(QString(R"(
        QPushButton {
            background-color: %1;
            color: #ffffff;
            border: none;
            border-radius: 8px;
            padding: 10px 20px;
            font-weight: 600;
        }
        QPushButton:hover {
            background-color: %2;
        }
        QPushButton:pressed {
            background-color: %3;
        }
    )")
                               .arg(accentColor, m_themeManager->accentColor().lighter(115).name(),
                                    m_themeManager->accentColor().darker(110).name()));
    connect(doneBtn, &QPushButton::clicked, &backupDialog, &QDialog::accept);

    backupBtnLayout->addWidget(copyCodesBtn);
    backupBtnLayout->addStretch();
    backupBtnLayout->addWidget(doneBtn);
    backupLayout->addLayout(backupBtnLayout);

    backupDialog.exec();
}

void QtSettingsUI::onDisable2FAClicked() {
    const std::string currentUser = getCurrentUsername();
    if (currentUser.empty()) {
        QMessageBox::warning(this, "Not Signed In", "Please sign in to manage 2FA settings.");
        return;
    }

    // Confirm with user
    int ret =
        QMessageBox::question(this, "Disable 2FA",
                              "Are you sure you want to disable two-factor authentication?\n\n"
                              "This will reduce the security of your account. You can re-enable it "
                              "later through the settings.",
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);

    if (ret == QMessageBox::Yes) {
        // Create dialog for password and TOTP code
        QDialog disableDialog(this);
        disableDialog.setWindowTitle("Disable Two-Factor Authentication");
        disableDialog.setModal(true);
        disableDialog.setMinimumWidth(350);

        QVBoxLayout* layout = new QVBoxLayout(&disableDialog);
        layout->setSpacing(12);
        layout->setContentsMargins(20, 20, 20, 20);

        QLabel* instructionLabel = new QLabel(
            "Enter your password and current authenticator code\nto disable 2FA:", &disableDialog);
        instructionLabel->setAlignment(Qt::AlignCenter);
        layout->addWidget(instructionLabel);

        // Password field
        QLabel* passwordLabel = new QLabel("Password:", &disableDialog);
        layout->addWidget(passwordLabel);
        QLineEdit* passwordEdit = new QLineEdit(&disableDialog);
        passwordEdit->setEchoMode(QLineEdit::Password);
        layout->addWidget(passwordEdit);

        // TOTP code field
        QLabel* codeLabel = new QLabel("Authenticator Code:", &disableDialog);
        layout->addWidget(codeLabel);
        QLineEdit* codeEdit = new QLineEdit(&disableDialog);
        codeEdit->setMaxLength(6);
        codeEdit->setPlaceholderText("000000");
        layout->addWidget(codeEdit);

        // Backup code option
        QLabel* backupLabel = new QLabel(
            "<small>Lost your authenticator? <a href='backup'>Use a "
            "backup code</a></small>",
            &disableDialog);
        backupLabel->setTextFormat(Qt::RichText);
        backupLabel->setAlignment(Qt::AlignCenter);
        layout->addWidget(backupLabel);

        // Buttons
        QDialogButtonBox* buttonBox =
            new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &disableDialog);
        buttonBox->button(QDialogButtonBox::Ok)->setText("Disable 2FA");
        layout->addWidget(buttonBox);

        bool useBackupCode = false;
        connect(backupLabel, &QLabel::linkActivated, [&useBackupCode, codeLabel, codeEdit]() {
            useBackupCode = true;
            codeLabel->setText("Backup Code:");
            codeEdit->setMaxLength(32);
            codeEdit->setPlaceholderText("32-character backup code");
            codeEdit->clear();
        });

        connect(buttonBox, &QDialogButtonBox::accepted, &disableDialog, &QDialog::accept);
        connect(buttonBox, &QDialogButtonBox::rejected, &disableDialog, &QDialog::reject);

        if (disableDialog.exec() == QDialog::Accepted) {
            QString password = passwordEdit->text();
            QString code = codeEdit->text().trimmed();

            if (password.isEmpty()) {
                QMessageBox::warning(this, "Error", "Please enter your password.");
                return;
            }

            if (code.isEmpty()) {
                QMessageBox::warning(this, "Error", "Please enter your authenticator code.");
                return;
            }

            Auth::AuthResponse response;
            if (useBackupCode) {
                response =
                    Auth::UseBackupCode(currentUser, password.toStdString(), code.toStdString());
            } else {
                response =
                    Auth::DisableTwoFactor(currentUser, password.toStdString(), code.toStdString());
            }

            if (response.success()) {
                QMessageBox::information(
                    this, "2FA Disabled",
                    "Two-factor authentication has been disabled successfully.");
                update2FAStatus();
            } else {
                QMessageBox::warning(this, "Error",
                                     QString("Failed to disable 2FA: %1")
                                         .arg(QString::fromStdString(response.message)));
                update2FAStatus();
            }
        }
    }
}
