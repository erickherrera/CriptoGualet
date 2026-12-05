// QtLoginUI.cpp
#include "QtLoginUI.h"
#include "../../backend/core/include/Auth.h"
#include "../../backend/core/include/AuthManager.h"
#include "../../backend/core/include/Crypto.h"
#include "QtSeedDisplayDialog.h"
#include "QtThemeManager.h"

#include <QTabBar>
#include <QTimer>
#include <QApplication>
#include <QColor>
#include <QComboBox>
#include <QCryptographicHash>
#include <QEvent>
#include <QFont>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPaintEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSpacerItem>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <QCheckBox>
#include <QClipboard>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QGuiApplication>
#include <QIntValidator>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>
#include <functional>
#include <memory>
#include <optional>

namespace {
// QStackedWidget normally reports the size hint of its largest page. That
// leaves a large empty gap below the shorter Sign In form. Report only the
// current page so the login card can hug the visible form.
class CurrentPageStackedWidget : public QStackedWidget {
  public:
    using QStackedWidget::QStackedWidget;

    QSize sizeHint() const override {
        if (const QWidget* page = currentWidget()) {
            return page->sizeHint();
        }
        return QStackedWidget::sizeHint();
    }

    QSize minimumSizeHint() const override {
        if (const QWidget* page = currentWidget()) {
            return page->minimumSizeHint();
        }
        return QStackedWidget::minimumSizeHint();
    }
};
}  // namespace

QtLoginUI::QtLoginUI(QWidget* parent)
    : QWidget(parent), m_themeManager(&QtThemeManager::instance()), m_loadingOverlay(nullptr) {
    // Initialize message timer
    m_messageTimer = new QTimer(this);
    m_messageTimer->setSingleShot(true);
    connect(m_messageTimer, &QTimer::timeout, this, &QtLoginUI::clearMessage);

    setupUI();
    applyTheme();

    if (m_themeManager) {
        m_themeManager->registerThemedWidget(this, [this]() {
            onThemeChanged();
        });
    }
}

void QtLoginUI::setupUI() {
    // Root layout
    m_mainLayout = new QVBoxLayout(this);
    m_mainLayout->setContentsMargins(
        m_themeManager->standardMargin(), m_themeManager->generousMargin(),
        m_themeManager->standardMargin(), m_themeManager->generousMargin());
    m_mainLayout->setSpacing(m_themeManager->compactSpacing());

    // m_headerTopSpacer is inserted only for vertical/portrait layouts, where
    // it centers the header + card block vertically.

    // ------ Header (Title + Subtitle) OUTSIDE the card ------
    {
        QWidget* header = new QWidget(this);
        header->setObjectName("loginHeader");
        QVBoxLayout* headerLayout = new QVBoxLayout(header);
        headerLayout->setContentsMargins(0, 0, 0, 0);
        headerLayout->setSpacing(6);

        m_titleLabel = new QLabel("CriptoGualet", header);
        m_titleLabel->setProperty("class", "title");
        m_titleLabel->setAlignment(Qt::AlignHCenter);

        m_subtitleLabel = new QLabel("Hold Full Custody Of Your Keys", header);
        m_subtitleLabel->setProperty("class", "subtitle");
        m_subtitleLabel->setAlignment(Qt::AlignHCenter);

        m_titleLabel->setFrameStyle(QFrame::NoFrame);
        m_subtitleLabel->setFrameStyle(QFrame::NoFrame);
        m_titleLabel->setAutoFillBackground(false);
        m_subtitleLabel->setAutoFillBackground(false);
        m_titleLabel->setAttribute(Qt::WA_TranslucentBackground);
        m_subtitleLabel->setAttribute(Qt::WA_TranslucentBackground);

        headerLayout->addWidget(m_titleLabel);
        headerLayout->addWidget(m_subtitleLabel);
        headerLayout->addSpacing(8);

        m_mainLayout->addWidget(header, 0, Qt::AlignHCenter);
    }

    // Gap between the header and the card. In landscape it expands to preserve
    // the original spacing; in portrait it stays compact so the title/subtitle
    // sit close to the input fields.
    m_headerGapSpacer = new QSpacerItem(20, 12, QSizePolicy::Minimum, QSizePolicy::Expanding);
    m_mainLayout->addItem(m_headerGapSpacer);

    createLoginCard();

    m_mainLayout->addItem(new QSpacerItem(20, 12, QSizePolicy::Minimum, QSizePolicy::Expanding));

    updateResponsiveLayout();
}

void QtLoginUI::updateResponsiveLayout() {
    if (!m_mainLayout || !m_headerGapSpacer)
        return;

    // Treat taller-than-wide windows as vertical/portrait screens.
    const bool isVertical = height() > width();

    // In portrait, let the card hug the active tab's content so there is no
    // oversized gap below the input fields. Landscape keeps its original
    // minimum height and can grow with the window.
    if (m_loginCard) {
        m_loginCard->setMinimumHeight(isVertical ? 0 : 420);
        m_loginCard->setSizePolicy(QSizePolicy::Preferred,
                                   isVertical ? QSizePolicy::Maximum : QSizePolicy::Preferred);
    }

    int topSpacerIndex = -1;
    if (m_headerTopSpacer) {
        for (int i = 0; i < m_mainLayout->count(); ++i) {
            if (m_mainLayout->itemAt(i) == m_headerTopSpacer) {
                topSpacerIndex = i;
                break;
            }
        }
    }

    if (isVertical) {
        // Center the header + card group as a whole and keep the header tight
        // against the card so it reads as part of the form.
        if (!m_headerTopSpacer) {
            m_headerTopSpacer =
                new QSpacerItem(20, 12, QSizePolicy::Minimum, QSizePolicy::Expanding);
        }
        if (topSpacerIndex == -1) {
            m_mainLayout->insertItem(0, m_headerTopSpacer);
        }
        m_headerGapSpacer->changeSize(20, 8, QSizePolicy::Minimum, QSizePolicy::Fixed);
    } else {
        // Landscape: header at the top, card centered in the remaining space.
        // Remove the top spacer so the original landscape layout is preserved.
        if (topSpacerIndex != -1) {
            delete m_mainLayout->takeAt(topSpacerIndex);
            m_headerTopSpacer = nullptr;
        }
        m_headerGapSpacer->changeSize(20, 12, QSizePolicy::Minimum, QSizePolicy::Expanding);
    }

    m_mainLayout->invalidate();
}

void QtLoginUI::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateResponsiveLayout();
}

void QtLoginUI::createLoginCard() {
    m_loginCard = new QFrame(this);
    m_loginCard->setProperty("class", "card");
    m_loginCard->setMinimumSize(380, 420);
    m_loginCard->setMaximumSize(520, 500);
    m_loginCard->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);

    m_cardLayout = new QVBoxLayout(m_loginCard);
    m_cardLayout->setContentsMargins(20, 20, 20, 16);
    m_cardLayout->setSpacing(0);  // No spacing for unified look

    // Create custom tab system with centered tab bar
    // Tab bar
    m_tabBar = new QTabBar(m_loginCard);
    m_tabBar->setExpanding(false);
    m_tabBar->setUsesScrollButtons(false);
    m_tabBar->setDrawBase(false);
    m_tabBar->setDocumentMode(true);

    // Create centered tab bar container
    QWidget* tabBarContainer = new QWidget(m_loginCard);
    QHBoxLayout* tabBarLayout = new QHBoxLayout(tabBarContainer);
    tabBarLayout->setContentsMargins(0, 0, 0, 25);
    tabBarLayout->setSpacing(0);
    tabBarLayout->addStretch();
    tabBarLayout->addWidget(m_tabBar);
    tabBarLayout->addStretch();

    m_cardLayout->addWidget(tabBarContainer);

    // Stacked widget for tab content - no margins for unified look
    m_stackedWidget = new CurrentPageStackedWidget(m_loginCard);
    m_stackedWidget->setContentsMargins(0, 0, 0, 0);
    m_cardLayout->addWidget(m_stackedWidget,
                            1);  // Stretch to fill available space

    // Connect tab bar to stacked widget
    connect(m_tabBar, &QTabBar::currentChanged, m_stackedWidget, &QStackedWidget::setCurrentIndex);

    // ===== Sign In Tab =====
    QWidget* signInTab = new QWidget(m_stackedWidget);
    QVBoxLayout* signInLayout = new QVBoxLayout(signInTab);
    signInLayout->setContentsMargins(24, 4, 24,
                                     20);  // Reduced top margin for unified look
    signInLayout->setSpacing(10);
    signInLayout->setAlignment(Qt::AlignCenter);

    m_loginUsernameEdit = new QLineEdit(signInTab);
    m_loginUsernameEdit->setPlaceholderText("Username");
    m_loginUsernameEdit->setMinimumHeight(44);
    m_loginUsernameEdit->setMaxLength(50);  // SECURITY: Match backend username limit

    m_loginPasswordEdit = new QLineEdit(signInTab);
    m_loginPasswordEdit->setPlaceholderText("Password");
    m_loginPasswordEdit->setEchoMode(QLineEdit::Password);
    m_loginPasswordEdit->setMinimumHeight(44);
    m_loginPasswordEdit->setMaxLength(128);  // SECURITY: Match backend password limit

    // Create password toggle button for login
    m_loginPasswordToggleButton = new QPushButton("Show", m_loginPasswordEdit);
    m_loginPasswordToggleButton->setMinimumSize(50, 30);
    m_loginPasswordToggleButton->setMaximumSize(50, 30);
    m_loginPasswordToggleButton->setCursor(Qt::PointingHandCursor);
    m_loginPasswordToggleButton->setFlat(true);

    // Position the button inside the password field on the right side
    auto positionLoginToggle = [this]() {
        if (!m_loginPasswordToggleButton || !m_loginPasswordEdit)
            return;
        const int buttonWidth = m_loginPasswordToggleButton->width();
        const int padding = 8;
        m_loginPasswordEdit->setTextMargins(0, 0, buttonWidth + padding, 0);
        const int x = m_loginPasswordEdit->width() - buttonWidth - padding;
        const int y = (m_loginPasswordEdit->height() - m_loginPasswordToggleButton->height()) / 2;
        m_loginPasswordToggleButton->move(x, y);
    };

    connect(m_loginPasswordEdit, &QLineEdit::textChanged, this, positionLoginToggle);
    m_loginPasswordEdit->installEventFilter(this);
    QTimer::singleShot(0, this, positionLoginToggle);

    m_loginButton = new QPushButton("Sign In", signInTab);
    m_loginButton->setMinimumHeight(44);

    signInLayout->addWidget(m_loginUsernameEdit);
    signInLayout->addWidget(m_loginPasswordEdit);
    signInLayout->addSpacing(8);
    signInLayout->addWidget(m_loginButton);
    signInLayout->addStretch();

    m_tabBar->addTab("Sign In");
    m_stackedWidget->addWidget(signInTab);

    // ===== Register Tab =====
    QWidget* registerTab = new QWidget(m_stackedWidget);
    QVBoxLayout* registerLayout = new QVBoxLayout(registerTab);
    registerLayout->setContentsMargins(24, 4, 24,
                                       20);  // Reduced top margin for unified look
    registerLayout->setSpacing(10);
    registerLayout->setAlignment(Qt::AlignCenter);

    m_usernameEdit = new QLineEdit(registerTab);
    m_usernameEdit->setPlaceholderText("Username");
    m_usernameEdit->setMinimumHeight(44);
    m_usernameEdit->setMaxLength(50);  // SECURITY: Match backend username limit

    m_passwordEdit = new QLineEdit(registerTab);
    m_passwordEdit->setPlaceholderText("Password");
    m_passwordEdit->setEchoMode(QLineEdit::Password);
    m_passwordEdit->setMinimumHeight(44);
    m_passwordEdit->setMaxLength(128);  // SECURITY: Match backend password limit
    m_passwordEdit->setToolTip(
        "Password must contain:\n• At least 12 characters\n• At least one "
        "uppercase letter\n• At least one lowercase letter\n• At least one "
        "number\n• At least one special character");

    m_confirmPasswordEdit = new QLineEdit(registerTab);
    m_confirmPasswordEdit->setPlaceholderText("Confirm Password");
    m_confirmPasswordEdit->setEchoMode(QLineEdit::Password);
    m_confirmPasswordEdit->setMinimumHeight(44);
    m_confirmPasswordEdit->setMaxLength(128);  // SECURITY: Match backend password limit

    // Create password toggle button for register
    m_passwordToggleButton = new QPushButton("Show", m_passwordEdit);
    m_passwordToggleButton->setMinimumSize(50, 30);
    m_passwordToggleButton->setMaximumSize(50, 30);
    m_passwordToggleButton->setCursor(Qt::PointingHandCursor);
    m_passwordToggleButton->setFlat(true);

    // Position the button inside the password field on the right side
    auto positionRegisterToggle = [this]() {
        if (!m_passwordToggleButton || !m_passwordEdit)
            return;
        const int buttonWidth = m_passwordToggleButton->width();
        const int padding = 8;
        m_passwordEdit->setTextMargins(0, 0, buttonWidth + padding, 0);
        const int x = m_passwordEdit->width() - buttonWidth - padding;
        const int y = (m_passwordEdit->height() - m_passwordToggleButton->height()) / 2;
        m_passwordToggleButton->move(x, y);
    };

    connect(m_passwordEdit, &QLineEdit::textChanged, this, positionRegisterToggle);
    m_passwordEdit->installEventFilter(this);
    QTimer::singleShot(0, this, positionRegisterToggle);

    m_registerButton = new QPushButton("Register", registerTab);
    m_registerButton->setMinimumHeight(44);
    m_registerButton->setEnabled(false);  // Disabled until all fields are filled

    registerLayout->addWidget(m_usernameEdit);
    registerLayout->addWidget(m_passwordEdit);
    registerLayout->addWidget(m_confirmPasswordEdit);
    registerLayout->addSpacing(8);
    registerLayout->addWidget(m_registerButton);
    registerLayout->addStretch();

    m_tabBar->addTab("Register");
    m_stackedWidget->addWidget(registerTab);

    m_cardLayout->addSpacing(8);  // Small space between tabs and message

    // Loading indicator overlay (parented to card to cover it)
    m_loadingOverlay = new LoadingOverlay(m_loginCard);

    // Message label (shared between tabs)
    m_messageLabel = new QLabel(m_loginCard);
    m_messageLabel->setAlignment(Qt::AlignCenter);
    m_messageLabel->setWordWrap(true);
    m_messageLabel->setMinimumHeight(30);
    m_messageLabel->setStyleSheet(m_themeManager->getMessageStyleSheet());
    m_messageLabel->hide();
    m_cardLayout->addWidget(m_messageLabel);

    m_cardLayout->addSpacing(8);  // Small space between message and secondary buttons

    // ------ Secondary actions (Reveal / Restore) ------
    QHBoxLayout* secondary = new QHBoxLayout();
    secondary->setSpacing(8);

    m_revealSeedButton = new QPushButton("Reveal Seed (re-auth)", m_loginCard);
    m_revealSeedButton->setMinimumHeight(36);
    m_restoreSeedButton = new QPushButton("Restore from Seed", m_loginCard);
    m_restoreSeedButton->setMinimumHeight(36);

    secondary->addWidget(m_revealSeedButton);
    secondary->addWidget(m_restoreSeedButton);
    m_cardLayout->addLayout(secondary);

    // Center card horizontally
    QHBoxLayout* cardCenterLayout = new QHBoxLayout();
    cardCenterLayout->addItem(
        new QSpacerItem(40, 20, QSizePolicy::Expanding, QSizePolicy::Minimum));
    cardCenterLayout->addWidget(m_loginCard);
    cardCenterLayout->addItem(
        new QSpacerItem(40, 20, QSizePolicy::Expanding, QSizePolicy::Minimum));

    m_mainLayout->addLayout(cardCenterLayout);

    // Signals - Sign In tab
    connect(m_loginButton, &QPushButton::clicked, this, &QtLoginUI::onLoginClicked);
    connect(m_loginUsernameEdit, &QLineEdit::returnPressed, this, &QtLoginUI::onLoginClicked);
    connect(m_loginPasswordEdit, &QLineEdit::returnPressed, this, &QtLoginUI::onLoginClicked);
    connect(m_loginPasswordToggleButton, &QPushButton::clicked, this, [this]() {
        if (m_loginPasswordEdit->echoMode() == QLineEdit::Password) {
            m_loginPasswordEdit->setEchoMode(QLineEdit::Normal);
            m_loginPasswordToggleButton->setText("Hide");
        } else {
            m_loginPasswordEdit->setEchoMode(QLineEdit::Password);
            m_loginPasswordToggleButton->setText("Show");
        }
    });

    // Signals - Register tab
    connect(m_registerButton, &QPushButton::clicked, this, &QtLoginUI::onRegisterClicked);
    connect(m_usernameEdit, &QLineEdit::textChanged, this, &QtLoginUI::validateRegisterForm);
    connect(m_passwordEdit, &QLineEdit::textChanged, this, &QtLoginUI::validateRegisterForm);
    connect(m_confirmPasswordEdit, &QLineEdit::textChanged, this, &QtLoginUI::validateRegisterForm);
    connect(m_usernameEdit, &QLineEdit::returnPressed, this, &QtLoginUI::onRegisterClicked);
    connect(m_passwordEdit, &QLineEdit::returnPressed, this, &QtLoginUI::onRegisterClicked);
    connect(m_passwordToggleButton, &QPushButton::clicked, this,
            &QtLoginUI::onPasswordVisibilityToggled);

    // Tab changed signal - clear messages when switching tabs and let the card
    // resize to the active form so portrait layouts do not keep extra empty
    // space below the fields.
    connect(m_tabBar, &QTabBar::currentChanged, this, [this]() {
        clearMessage();
        if (m_stackedWidget) {
            m_stackedWidget->updateGeometry();
        }
        if (m_loginCard) {
            m_loginCard->updateGeometry();
        }
        updateResponsiveLayout();
    });

    // Secondary actions
    connect(m_revealSeedButton, &QPushButton::clicked, this, &QtLoginUI::onRevealSeedClicked);
    connect(m_restoreSeedButton, &QPushButton::clicked, this, &QtLoginUI::onRestoreSeedClicked);
}

void QtLoginUI::onLoginClicked() {
    const QString username = m_loginUsernameEdit->text().trimmed();
    const QString password = m_loginPasswordEdit->text();

    clearMessage();

    if (username.isEmpty() || password.isEmpty()) {
        showMessage("Please enter both username and password", true);
        return;
    }

    showMessage("Signing in...", false);
    setAuthInProgress(true);
    emit loginRequested(username, password);
}

void QtLoginUI::onRegisterClicked() {
    const QString username = m_usernameEdit->text().trimmed();
    const QString password = m_passwordEdit->text();
    const QString confirmPassword = m_confirmPasswordEdit->text();

    clearMessage();

    if (password != confirmPassword) {
        showMessage("Passwords do not match.", true);
        return;
    }

    if (username.isEmpty() || password.isEmpty()) {
        showMessage("Please enter username and password", true);
        return;
    }
    if (username.length() < 3) {
        showMessage("Username must be at least 3 characters long", true);
        return;
    }
    // SECURITY: Client-side validation must match backend Auth::IsValidPassword()
    // Backend requires: 12-128 chars, 1 uppercase, 1 lowercase, 1 digit, 1
    // special
    if (password.length() < 12) {
        showMessage("Password must be at least 12 characters long", true);
        return;
    }
    if (password.length() > 128) {
        showMessage("Password must be at most 128 characters long", true);
        return;
    }
    {
        bool hasUpper = false, hasLower = false, hasDigit = false, hasSpecial = false;
        for (QChar c : password) {
            if (c.isUpper())
                hasUpper = true;
            else if (c.isLower())
                hasLower = true;
            else if (c.isDigit())
                hasDigit = true;
            else
                hasSpecial = true;
        }
        if (!hasUpper || !hasLower || !hasDigit || !hasSpecial) {
            showMessage(
                "Password must include uppercase, lowercase, digit, and "
                "special character",
                true);
            return;
        }
    }

    showMessage("Creating account... generating your seed phrase securely.", false);

    setAuthInProgress(true);

    emit registerRequested(username, password);
}

void QtLoginUI::onRegisterModeToggled(bool registerMode) {
    if (registerMode) {
        m_registerButton->setText("Register");
        m_loginButton->setText("Back to Login");
        clearMessage();
    } else {
        m_registerButton->setText("Create Account");
        m_loginButton->setText("Sign In");
        clearMessage();
    }

    // Reconnect login button based on mode
    disconnect(m_loginButton, &QPushButton::clicked, nullptr, nullptr);
    if (registerMode) {
        connect(m_loginButton, &QPushButton::clicked, this, [this]() {
            m_registerButton->setChecked(false);
        });
    } else {
        connect(m_loginButton, &QPushButton::clicked, this, &QtLoginUI::onLoginClicked);
    }
}

void QtLoginUI::onLoginResult(bool success, const QString& message, const QString& preAuthToken) {
    setAuthInProgress(false);
    if (success) {
        emit loginSuccessful(message);
    } else {
        // Check if login requires TOTP (2FA is enabled)
        if (!preAuthToken.isEmpty() && message.startsWith("TOTP_REQUIRED:", Qt::CaseSensitive)) {
            // User exists and password is correct, but 2FA is enabled
            const QString username = m_loginUsernameEdit->text().trimmed();
            const QString password = m_loginPasswordEdit->text();

            // Show TOTP input dialog
            QDialog totpDialog(this);
            totpDialog.setWindowTitle("Two-Factor Authentication");
            QVBoxLayout* layout = new QVBoxLayout(&totpDialog);
            QLabel* label = new QLabel("Enter your 6-digit TOTP code from your authenticator app:",
                                       &totpDialog);
            QLineEdit* codeEdit = new QLineEdit(&totpDialog);
            codeEdit->setPlaceholderText("000000");
            codeEdit->setMaxLength(6);
            QDialogButtonBox* box = new QDialogButtonBox(
                QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &totpDialog);
            layout->addWidget(label);
            layout->addWidget(codeEdit);
            layout->addWidget(box);
            connect(box, &QDialogButtonBox::accepted, &totpDialog, &QDialog::accept);
            connect(box, &QDialogButtonBox::rejected, &totpDialog, &QDialog::reject);

            if (totpDialog.exec() == QDialog::Accepted) {
                QString totpCode = codeEdit->text();
                showMessage("Verifying TOTP code...", false);
                emit totpVerificationRequired(username, password, totpCode, preAuthToken);
            } else {
                showMessage("Login cancelled.", true);
            }
        } else {
            // Normal login result - show the message as-is
            showMessage(message, !success);
        }

        if (!success) {
            m_loginPasswordEdit->clear();
        }
    }
}

void QtLoginUI::onRegisterResult(bool success, const QString& message) {
    setAuthInProgress(false);
    if (success) {
        const QString username = m_usernameEdit->text().trimmed();

        // Clear registration fields
        m_usernameEdit->clear();
        m_passwordEdit->clear();
        m_confirmPasswordEdit->clear();

        // Switch to Sign In tab
        m_tabBar->setCurrentIndex(0);
        // Pre-fill username in login form for convenience
        m_loginUsernameEdit->setText(username);
    } else {
        showMessage(message, true);
        // Registration failed - clear password but keep username for retry
        m_passwordEdit->clear();
        m_confirmPasswordEdit->clear();
    }
}

void QtLoginUI::onRevealSeedClicked() {
    const QString loginUsername = m_loginUsernameEdit->text().trimmed();
    const QString registerUsername = m_usernameEdit->text().trimmed();
    const bool loginTabActive = m_tabBar && m_tabBar->currentIndex() == 0;
    QString username = loginTabActive ? loginUsername : registerUsername;
    if (username.isEmpty()) {
        username = loginTabActive ? registerUsername : loginUsername;
    }
    if (username.isEmpty()) {
        showMessage("Enter your username first.", true);
        return;
    }

    // Re-auth dialog (password prompt)
    QDialog authDlg(this);
    authDlg.setWindowTitle("Re-authenticate");
    authDlg.setModal(true);

    QGridLayout* grid = new QGridLayout(&authDlg);
    grid->setContentsMargins(16, 16, 16, 16);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(8);

    QLabel* lbl = new QLabel("Enter your password to reveal your seed:", &authDlg);
    QLineEdit* pwd = new QLineEdit(&authDlg);
    pwd->setEchoMode(QLineEdit::Password);
    pwd->setPlaceholderText("Account password");

    QDialogButtonBox* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel,
                                                 Qt::Horizontal, &authDlg);

    int row = 0;
    grid->addWidget(lbl, row++, 0, 1, 2);
    grid->addWidget(pwd, row++, 0, 1, 2);
    grid->addWidget(box, row++, 0, 1, 2);

    QObject::connect(box, &QDialogButtonBox::accepted, &authDlg, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &authDlg, &QDialog::reject);

    if (authDlg.exec() != QDialog::Accepted)
        return;

    // Call Auth to verify & pull seed (Qt-free core: std::optional<std::string>)
    std::string seedHex;
    std::optional<std::string> mnemonic;
    std::string password = pwd->text().toStdString();
    Crypto::SecureWipeGuard passwordGuard(password.empty() ? nullptr : password.data(),
                                          password.size());
    pwd->clear();
    auto resp =
        Auth::AuthManager::getInstance().RevealSeed(username.toStdString(), password, seedHex,
                                                    /*outMnemonic*/ mnemonic);

    // If 2FA is enabled, require the current authenticator code before touching
    // the seed.
    if (resp.result == Auth::AuthResult::TWO_FACTOR_REQUIRED) {
        QDialog totpDialog(this);
        totpDialog.setWindowTitle("Two-Factor Authentication");
        QVBoxLayout* totpLayout = new QVBoxLayout(&totpDialog);
        QLabel* totpLabel =
            new QLabel("Enter your 6-digit authenticator code to reveal your seed:", &totpDialog);
        QLineEdit* totpEdit = new QLineEdit(&totpDialog);
        totpEdit->setPlaceholderText("000000");
        totpEdit->setMaxLength(6);
        QDialogButtonBox* totpButtons = new QDialogButtonBox(
            QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &totpDialog);
        totpLayout->addWidget(totpLabel);
        totpLayout->addWidget(totpEdit);
        totpLayout->addWidget(totpButtons);
        connect(totpButtons, &QDialogButtonBox::accepted, &totpDialog, &QDialog::accept);
        connect(totpButtons, &QDialogButtonBox::rejected, &totpDialog, &QDialog::reject);

        if (totpDialog.exec() != QDialog::Accepted) {
            showMessage("Seed reveal cancelled.", true);
            return;
        }

        std::string totpCode = totpEdit->text().trimmed().toStdString();
        Crypto::SecureWipeGuard totpGuard(totpCode.empty() ? nullptr : totpCode.data(),
                                          totpCode.size());
        totpEdit->clear();
        resp = Auth::AuthManager::getInstance().RevealSeed(
            username.toStdString(), password, seedHex, /*outMnemonic*/ mnemonic, totpCode);
    }

    Crypto::SecureWipeGuard seedHexGuard(seedHex.empty() ? nullptr : seedHex.data(),
                                         seedHex.size());
    Crypto::SecureWipeGuard mnemonicGuard(
        mnemonic.has_value() && !mnemonic->empty() ? mnemonic->data() : nullptr,
        mnemonic.has_value() ? mnemonic->size() : 0);

    if (resp.result != Auth::AuthResult::SUCCESS) {
        showMessage(QString::fromStdString(resp.message), true);
        return;
    }

    // Show seed (and mnemonic if available) with consent gating + copy guards
    QDialog reveal(this);
    reveal.setWindowTitle("Your Seed");
    reveal.setModal(true);

    QGridLayout* lay = new QGridLayout(&reveal);
    lay->setContentsMargins(16, 16, 16, 16);
    lay->setHorizontalSpacing(8);
    lay->setVerticalSpacing(10);

    QLabel* warn = new QLabel(
        "<b>Anyone with this can access your wallet.</b><br/>"
        "Do not share or screenshot this screen.",
        &reveal);
    warn->setWordWrap(true);

    // Seed section (disabled until user consents)
    QCheckBox* showSeed = new QCheckBox("I understand the risks. Show my seed now.", &reveal);
    QLabel* seedLbl = new QLabel("BIP-39 Seed (64 bytes, hex):", &reveal);
    const QString seedText = QString::fromStdString(seedHex);
    QPlainTextEdit* seedBox = new QPlainTextEdit(&reveal);
    seedBox->setReadOnly(true);
    seedBox->setMaximumHeight(80);
    seedBox->setPlaceholderText("Hidden");
    seedBox->setPlainText("");
    seedLbl->setEnabled(false);
    seedBox->setEnabled(false);

    QPushButton* copySeed = new QPushButton("Copy Seed (auto-clears in 30s)", &reveal);
    copySeed->setEnabled(false);

    // Mnemonic section (only if one-time file still exists)
    QCheckBox* showWords = nullptr;
    QLabel* mnemoLbl = nullptr;
    QPlainTextEdit* mnemoBox = nullptr;
    QPushButton* copyMnemonic = nullptr;
    QString mnemonicText;

    if (mnemonic.has_value()) {
        mnemonicText = QString::fromStdString(*mnemonic);
        showWords =
            new QCheckBox("Also show my 12/24 words from the one-time backup file.", &reveal);
        mnemoLbl = new QLabel("Mnemonic:", &reveal);
        mnemoBox = new QPlainTextEdit(&reveal);
        mnemoBox->setReadOnly(true);
        mnemoBox->setMaximumHeight(80);
        mnemoBox->setPlaceholderText("Hidden");
        mnemoBox->setPlainText("");
        mnemoLbl->setEnabled(false);
        mnemoBox->setEnabled(false);
        copyMnemonic = new QPushButton("Copy Words (auto-clears in 30s)", &reveal);
        copyMnemonic->setEnabled(false);
    }

    QDialogButtonBox* box2 = new QDialogButtonBox(QDialogButtonBox::Close, Qt::Horizontal, &reveal);

    int r = 0;
    lay->addWidget(warn, r++, 0, 1, 2);
    lay->addWidget(showSeed, r++, 0, 1, 2);
    lay->addWidget(seedLbl, r++, 0, 1, 2);
    lay->addWidget(seedBox, r++, 0, 1, 2);
    lay->addWidget(copySeed, r++, 0, 1, 2);

    if (showWords) {
        lay->addWidget(showWords, r++, 0, 1, 2);
        lay->addWidget(mnemoLbl, r++, 0, 1, 2);
        lay->addWidget(mnemoBox, r++, 0, 1, 2);
        lay->addWidget(copyMnemonic, r++, 0, 1, 2);
    }

    lay->addWidget(box2, r++, 0, 1, 2);

    auto copyWithAutoClear = [&](const QString& text) {
        QClipboard* cb = QGuiApplication::clipboard();
        cb->setText(text);
        const QByteArray expectedHash =
            QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256);
        QTimer::singleShot(30000, this, [cb, expectedHash]() {
            // Never erase text the user copied after this seed was copied. Keep only
            // a hash for the delayed comparison, not another copy of the secret.
            const QByteArray currentHash =
                QCryptographicHash::hash(cb->text().toUtf8(), QCryptographicHash::Sha256);
            if (currentHash == expectedHash) {
                cb->clear();
            }
        });
        QMessageBox::information(
            this, "Copied", "Copied to clipboard. It will be cleared in 30 seconds if unchanged.");
    };

    // Enable/disable sections based on user consent
    QObject::connect(showSeed, &QCheckBox::toggled, this, [&](bool on) {
        seedLbl->setEnabled(on);
        seedBox->setEnabled(on);
        copySeed->setEnabled(on);
        if (on) {
            seedBox->setPlainText(seedText);
        } else {
            seedBox->clear();
            // Extra precaution: clear clipboard if it contains this text
            QClipboard* cb = QGuiApplication::clipboard();
            if (cb->text() == seedText)
                cb->clear();
        }
    });
    if (showWords) {
        QObject::connect(showWords, &QCheckBox::toggled, this, [&](bool on) {
            mnemoLbl->setEnabled(on);
            mnemoBox->setEnabled(on);
            copyMnemonic->setEnabled(on);
            if (on) {
                mnemoBox->setPlainText(mnemonicText);
            } else {
                mnemoBox->clear();
                QClipboard* cb = QGuiApplication::clipboard();
                if (cb->text() == mnemonicText)
                    cb->clear();
            }
        });
    }

    QObject::connect(copySeed, &QPushButton::clicked, this, [&, seedBox]() {
        copyWithAutoClear(seedBox->toPlainText());
    });
    if (copyMnemonic) {
        QObject::connect(copyMnemonic, &QPushButton::clicked, this, [&, mnemoBox]() {
            copyWithAutoClear(mnemoBox->toPlainText());
        });
    }
    QObject::connect(box2, &QDialogButtonBox::rejected, &reveal, &QDialog::reject);
    QObject::connect(box2, &QDialogButtonBox::accepted, &reveal, &QDialog::accept);

    // Clear clipboard on close if it still contains our sensitive text
    QObject::connect(&reveal, &QDialog::finished, this,
                     [&, seedBox, mnemoBox, seedText, mnemonicText]() {
                         QClipboard* cb = QGuiApplication::clipboard();
                         const QString t = cb->text();
                         if (t == seedText || (!mnemonicText.isEmpty() && t == mnemonicText)) {
                             cb->clear();
                         }
                         seedBox->clear();
                         if (mnemoBox) {
                             mnemoBox->clear();
                         }
                     });

    reveal.exec();
}

void QtLoginUI::onRestoreSeedClicked() {
    const QString loginUsername = m_loginUsernameEdit->text().trimmed();
    const QString registerUsername = m_usernameEdit->text().trimmed();
    const bool loginTabActive = m_tabBar && m_tabBar->currentIndex() == 0;
    QString username = loginTabActive ? loginUsername : registerUsername;
    if (username.isEmpty()) {
        username = loginTabActive ? registerUsername : loginUsername;
    }
    if (username.isEmpty()) {
        showMessage("Enter your username first.", true);
        return;
    }

    // Require password to prevent unauthorized overwrite
    QDialog dlg(this);
    dlg.setWindowTitle("Restore from Seed");
    dlg.setModal(true);

    QGridLayout* grid = new QGridLayout(&dlg);
    grid->setContentsMargins(16, 16, 16, 16);
    grid->setHorizontalSpacing(8);
    grid->setVerticalSpacing(8);

    QLabel* info = new QLabel(
        "Paste your 12 or 24 BIP-39 words (single line or "
        "spaced). Optional: BIP39 passphrase. If 2FA is enabled, "
        "enter your authenticator code.",
        &dlg);
    info->setWordWrap(true);

    QLabel* pwdLbl = new QLabel("Confirm your account password:", &dlg);
    QLineEdit* pwd = new QLineEdit(&dlg);
    pwd->setEchoMode(QLineEdit::Password);

    QLabel* mnemoLbl = new QLabel("Mnemonic words:", &dlg);
    QPlainTextEdit* mnemo = new QPlainTextEdit(&dlg);
    mnemo->setPlaceholderText("example: ladder merry ... (12 or 24 words)");

    QLabel* passLbl = new QLabel("BIP39 passphrase (optional):", &dlg);
    QLineEdit* passphrase = new QLineEdit(&dlg);
    passphrase->setEchoMode(QLineEdit::Password);

    QLabel* totpLbl = new QLabel("Authenticator code (if 2FA enabled):", &dlg);
    QLineEdit* totp = new QLineEdit(&dlg);
    totp->setPlaceholderText("000000");
    totp->setMaxLength(6);

    QDialogButtonBox* box =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, Qt::Horizontal, &dlg);

    int row = 0;
    grid->addWidget(info, row++, 0, 1, 2);
    grid->addWidget(pwdLbl, row++, 0, 1, 2);
    grid->addWidget(pwd, row++, 0, 1, 2);
    grid->addWidget(mnemoLbl, row++, 0, 1, 2);
    grid->addWidget(mnemo, row++, 0, 1, 2);
    grid->addWidget(passLbl, row++, 0, 1, 2);
    grid->addWidget(passphrase, row++, 0, 1, 2);
    grid->addWidget(totpLbl, row++, 0, 1, 2);
    grid->addWidget(totp, row++, 0, 1, 2);
    grid->addWidget(box, row++, 0, 1, 2);

    QObject::connect(box, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(box, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    if (dlg.exec() != QDialog::Accepted)
        return;

    QString mnemonicText = mnemo->toPlainText().trimmed();
    if (mnemonicText.isEmpty()) {
        pwd->clear();
        passphrase->clear();
        totp->clear();
        mnemo->clear();
        showMessage("Enter your seed words first.", true);
        return;
    }

    std::string mnemonicStd = mnemonicText.toStdString();
    std::string passphraseStd = passphrase->text().toStdString();
    std::string passwordStd = pwd->text().toStdString();
    std::string totpStd = totp->text().trimmed().toStdString();
    Crypto::SecureWipeGuard mnemonicGuard(mnemonicStd.empty() ? nullptr : mnemonicStd.data(),
                                          mnemonicStd.size());
    Crypto::SecureWipeGuard passphraseGuard(passphraseStd.empty() ? nullptr : passphraseStd.data(),
                                            passphraseStd.size());
    Crypto::SecureWipeGuard passwordGuard(passwordStd.empty() ? nullptr : passwordStd.data(),
                                          passwordStd.size());
    Crypto::SecureWipeGuard totpGuard(totpStd.empty() ? nullptr : totpStd.data(), totpStd.size());

    mnemonicText.fill(QChar(0));
    mnemo->clear();
    passphrase->clear();
    pwd->clear();
    totp->clear();

    // Call Auth: verify password, then restore
    const auto resp = Auth::AuthManager::getInstance().RestoreFromSeed(
        username.toStdString(), mnemonicStd, passphraseStd, passwordStd, totpStd);

    if (resp.result == Auth::AuthResult::SUCCESS) {
        QMessageBox::information(this, "Seed Restored",
                                 "Your seed has been restored and stored securely.");
    } else {
        showMessage(QString::fromStdString(resp.message), true);
    }
}

void QtLoginUI::onThemeChanged() {
    applyTheme();
}
void QtLoginUI::applyTheme() {
    updateStyles();
}

void QtLoginUI::updateStyles() {
    QString appBg = m_themeManager->backgroundColor().name();  // Use background for main window
    QString cardBg = m_themeManager->surfaceColor().name();    // Use surface color for cards
    QString textHex = m_themeManager->textColor().name();
    QString accentHex = m_themeManager->accentColor().name();

    QColor win = m_themeManager->backgroundColor();

    QColor subtitleColor = m_themeManager->subtitleColor();
    QString subtitleHex = subtitleColor.name();

    QString borderColor = m_themeManager->secondaryColor().name();

    // Set main widget background explicitly - be specific to avoid overriding
    // children
    QString rootCss = QString(R"(
        QtLoginUI {
            background-color: %1;
        }
        QWidget#loginHeader, QWidget#loginHeader * {
            border: none !important;
            outline: none !important;
            background: transparent;
        }
        QLabel[class="title"] {
            font-size: 40px;
            font-weight: 700;
            letter-spacing: 0.2px;
            background: transparent;
            color: %3;
        }
        QLabel[class="subtitle"] {
            color: %2;
            font-size: 20px;
            font-weight: 400;
            margin-top: 4px;
            background: transparent;
        }
    )")
                          .arg(appBg, subtitleHex, textHex);

    setStyleSheet(rootCss);

    // Set widget palette to ensure background color is applied
    QPalette pal = palette();
    pal.setColor(QPalette::Window, m_themeManager->backgroundColor());
    pal.setColor(QPalette::Base, m_themeManager->surfaceColor());
    pal.setColor(QPalette::WindowText, m_themeManager->textColor());
    setPalette(pal);
    setAutoFillBackground(true);

    // Enhanced card styling with proper background
    // IMPORTANT: All children must be transparent so card background shows
    // through
    const QString cardCss = QString(R"(
        QFrame[class="card"] {
            background-color: %1;
            border: 2px solid %2;
            border-radius: 12px;
        }
        QFrame[class="card"] > QWidget {
            background-color: transparent;
        }
        QFrame[class="card"] QStackedWidget {
            background-color: transparent;
        }
        QFrame[class="card"] QStackedWidget > QWidget {
            background-color: transparent;
        }
    )")
                                .arg(cardBg, borderColor);
    m_loginCard->setStyleSheet(cardCss);

    // Tab Bar Styling - Unified with content below, no gap
    // Both tabs are fully readable, bottom border indicates selection
    QString inactiveTabColor = m_themeManager->dimmedTextColor().name();  // Theme-aware dimmed text
    QString selectedTabColor =
        m_themeManager->textColor().name();  // Always use theme text color for selected tab

    QString tabBarStyle = QString(R"(
        QTabBar {
            background: transparent;
            border: none;
            border-bottom: 1px solid %1;
        }
        QTabBar::tab {
            background: transparent;
            color: %3;
            padding: 10px 24px;
            margin-left: 4px;
            margin-right: 4px;
            margin-bottom: 0px;
            margin-top: 0px;
            border: none;
            border-bottom: 2px solid transparent;
            font-size: 14px;
            font-weight: 500;
        }
        QTabBar::tab:selected {
            background: transparent;
            color: %4;
            border-bottom: 2px solid %2;
            font-weight: 600;
        }
        QTabBar::tab:selected:hover {
            background: transparent;
            color: %4;
            border-bottom: 2px solid %2;
            font-weight: 600;
        }
        QTabBar::tab:hover:!selected {
            background: transparent;
            color: %2;
            border-bottom: 2px solid transparent;
        }
    )")
                              .arg(borderColor)
                              .arg(accentHex)
                              .arg(inactiveTabColor)
                              .arg(selectedTabColor);
    m_tabBar->setStyleSheet(tabBarStyle);

    // Enhanced LineEdit styling with proper backgrounds and contrast
    // Input fields should be darker than card background in dark mode, lighter in
    // light mode
    QString inputBg = m_themeManager->surfaceColor().name();  // Theme-aware input background

    QString lineEditStyle = QString(R"(
        QLineEdit {
            background-color: %1;
            color: %2;
            border: 1px solid %3;
            border-radius: 8px;
            min-height: 44px;
            padding: 0 10px;
            font-size: 14px;
            selection-background-color: %4;
        }
        QLineEdit::placeholder {
            color: %8;
        }
        QLineEdit:focus {
            border: 2px solid %4;
            background-color: %1;
        }
        QLineEdit:hover {
            border: 1px solid %5;
        }
        QLineEdit:disabled {
            background-color: %6;
            color: %7;
        }
    )")
                                .arg(inputBg, textHex, borderColor, accentHex,
                                     m_themeManager->focusBorderColor().name(),  // hover border
                                     m_themeManager->backgroundColor().name(),   // disabled bg
                                     m_themeManager->subtitleColor().name(),     // disabled text
                                     m_themeManager->subtitleColor().name());    // placeholder

    m_loginUsernameEdit->setStyleSheet(lineEditStyle);
    m_loginPasswordEdit->setStyleSheet(lineEditStyle);
    // Apply to Register tab fields
    m_usernameEdit->setStyleSheet(lineEditStyle);
    m_passwordEdit->setStyleSheet(lineEditStyle);
    m_confirmPasswordEdit->setStyleSheet(lineEditStyle);

    // Enhanced button styling with proper contrast
    QString whiteText = QColor(Qt::white).name();
    QString buttonStyle = QString(R"(
        QPushButton {
            background-color: %1;
            color: %6;
            border: none;
            border-radius: 8px;
            font-size: 14px;
            font-weight: 600;
            padding: 0 18px;
            min-height: 44px;
        }
        QPushButton:hover {
            background-color: %2;
            color: %6;
        }
        QPushButton:pressed {
            background-color: %3;
            color: %6;
        }
        QPushButton:disabled {
            background-color: %4;
            color: %5;
        }
    )")
                              .arg(accentHex, m_themeManager->accentColor().lighter(110).name(),
                                   m_themeManager->accentColor().darker(110).name(),
                                   m_themeManager->secondaryColor().name(),  // disabled bg
                                   m_themeManager->subtitleColor().name(),   // disabled text
                                   whiteText);                               // button text color

    m_loginButton->setStyleSheet(buttonStyle);
    m_registerButton->setStyleSheet(buttonStyle);

    // Secondary buttons (Reveal/Restore) - outlined style with proper contrast
    QString secondaryButtonStyle =
        QString(R"(
        QPushButton {
            background-color: transparent;
            color: %1;
            border: 2px solid %1;
            border-radius: 8px;
            font-size: 13px;
            font-weight: 500;
            padding: 0 16px;
            min-height: 36px;
        }
        QPushButton:hover {
            background-color: %2;
            border-color: %3;
            color: %1;
        }
        QPushButton:pressed {
            background-color: %4;
            color: %1;
        }
    )")
            .arg(accentHex,
                 m_themeManager->accentColor().lighter(180).name(),   // hover bg (very light)
                 m_themeManager->accentColor().lighter(120).name(),   // hover border
                 m_themeManager->accentColor().lighter(160).name());  // pressed bg

    m_revealSeedButton->setStyleSheet(secondaryButtonStyle);
    m_restoreSeedButton->setStyleSheet(secondaryButtonStyle);

    // Password toggle buttons with proper hover text color transition
    QString toggleButtonStyle =
        QString(R"(
        QPushButton {
            font-size: 12px;
            border: none;
            border-radius: 4px;
            background-color: transparent;
            color: %1;
            font-weight: 500;
            padding: 4px 8px;
        }
        QPushButton:hover {
            color: %2;
            background-color: %3;
        }
        QPushButton:pressed {
            color: %2;
            background-color: %4;
        }
    )")
            .arg(textHex, accentHex,
                 m_themeManager->secondaryColor().name(),               // hover bg
                 m_themeManager->secondaryColor().darker(110).name());  // pressed bg

    m_loginPasswordToggleButton->setStyleSheet(toggleButtonStyle);
    m_passwordToggleButton->setStyleSheet(toggleButtonStyle);

    // Position the toggle buttons inside their respective password fields
    QTimer::singleShot(0, this, [this]() {
        // Position login password toggle button
        if (m_loginPasswordEdit && m_loginPasswordToggleButton) {
            const int buttonWidth = m_loginPasswordToggleButton->width();
            const int padding = 8;
            m_loginPasswordEdit->setTextMargins(0, 0, buttonWidth + padding, 0);
            const int x = m_loginPasswordEdit->width() - buttonWidth - padding;
            const int y =
                (m_loginPasswordEdit->height() - m_loginPasswordToggleButton->height()) / 2;
            m_loginPasswordToggleButton->move(x, y);
        }
        // Position register password toggle button
        if (m_passwordEdit && m_passwordToggleButton) {
            const int buttonWidth = m_passwordToggleButton->width();
            const int padding = 8;
            m_passwordEdit->setTextMargins(0, 0, buttonWidth + padding, 0);
            const int x = m_passwordEdit->width() - buttonWidth - padding;
            const int y = (m_passwordEdit->height() - m_passwordToggleButton->height()) / 2;
            m_passwordToggleButton->move(x, y);
        }
    });

    // Apply fonts
    QFont titleF = m_themeManager->titleFont();
    titleF.setPointSizeF(titleF.pointSizeF() + 6);
    m_titleLabel->setFont(titleF);
    QFont subtitleF = m_themeManager->textFont();
    subtitleF.setPointSizeF(subtitleF.pointSizeF() + 2);
    m_subtitleLabel->setFont(subtitleF);
    m_loginButton->setFont(m_themeManager->buttonFont());
    m_registerButton->setFont(m_themeManager->buttonFont());
    m_revealSeedButton->setFont(m_themeManager->buttonFont());
    m_restoreSeedButton->setFont(m_themeManager->buttonFont());
    // Apply fonts to Sign In tab fields
    m_loginUsernameEdit->setFont(m_themeManager->textFont());
    m_loginPasswordEdit->setFont(m_themeManager->textFont());
    // Apply fonts to Register tab fields
    m_usernameEdit->setFont(m_themeManager->textFont());
    m_passwordEdit->setFont(m_themeManager->textFont());
}

void QtLoginUI::showMessage(const QString& message, bool isError) {
    if (m_messageLabel) {
        m_messageLabel->setText(message);
        m_messageLabel->setProperty("isError", isError);
        m_messageLabel->setStyleSheet(isError ? m_themeManager->getErrorMessageStyleSheet()
                                              : m_themeManager->getSuccessMessageStyleSheet());
        m_messageLabel->show();
        m_messageTimer->start(5000);
    }
}

void QtLoginUI::clearMessage() {
    if (m_messageLabel) {
        m_messageLabel->clear();
        m_messageLabel->hide();
    }
}

void QtLoginUI::onPasswordVisibilityToggled() {
    if (m_passwordEdit->echoMode() == QLineEdit::Password) {
        m_passwordEdit->setEchoMode(QLineEdit::Normal);
        m_passwordToggleButton->setText("Hide");
    } else {
        m_passwordEdit->setEchoMode(QLineEdit::Password);
        m_passwordToggleButton->setText("Show");
    }
}

void QtLoginUI::validateRegisterForm() {
    const bool usernameFilled = !m_usernameEdit->text().trimmed().isEmpty();
    const bool passwordsFilled =
        !m_passwordEdit->text().isEmpty() && !m_confirmPasswordEdit->text().isEmpty();
    const bool passwordsMatch = m_passwordEdit->text() == m_confirmPasswordEdit->text();

    m_registerButton->setEnabled(usernameFilled && passwordsFilled && passwordsMatch);
}

void QtLoginUI::clearLoginFields() {
    m_loginUsernameEdit->clear();
    m_loginPasswordEdit->clear();
    m_usernameEdit->clear();
    m_passwordEdit->clear();
    m_confirmPasswordEdit->clear();
    clearMessage();
}

void QtLoginUI::setAuthInProgress(bool inProgress) {
    const bool enabled = !inProgress;

    if (m_loadingOverlay) {
        inProgress ? m_loadingOverlay->show() : m_loadingOverlay->hide();
        if (inProgress)
            m_loadingOverlay->raise();  // Ensure it's on top
    }

    if (m_loginButton) {
        m_loginButton->setEnabled(enabled);
    }
    if (m_registerButton) {
        m_registerButton->setEnabled(enabled);
    }
    if (m_loginUsernameEdit) {
        m_loginUsernameEdit->setEnabled(enabled);
    }
    if (m_loginPasswordEdit) {
        m_loginPasswordEdit->setEnabled(enabled);
    }
    if (m_usernameEdit) {
        m_usernameEdit->setEnabled(enabled);
    }
    if (m_passwordEdit) {
        m_passwordEdit->setEnabled(enabled);
    }
    if (m_confirmPasswordEdit) {
        m_confirmPasswordEdit->setEnabled(enabled);
    }
    if (m_tabBar) {
        m_tabBar->setEnabled(enabled);
    }
}

bool QtLoginUI::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::Resize) {
        // Reposition password toggle buttons on resize
        if (watched == m_loginPasswordEdit && m_loginPasswordToggleButton) {
            QTimer::singleShot(0, this, [this]() {
                if (!m_loginPasswordToggleButton || !m_loginPasswordEdit)
                    return;
                const int buttonWidth = m_loginPasswordToggleButton->width();
                const int padding = 8;
                m_loginPasswordEdit->setTextMargins(0, 0, buttonWidth + padding, 0);
                const int x = m_loginPasswordEdit->width() - buttonWidth - padding;
                const int y =
                    (m_loginPasswordEdit->height() - m_loginPasswordToggleButton->height()) / 2;
                m_loginPasswordToggleButton->move(x, y);
            });
        } else if (watched == m_passwordEdit && m_passwordToggleButton) {
            QTimer::singleShot(0, this, [this]() {
                if (!m_passwordToggleButton || !m_passwordEdit)
                    return;
                const int buttonWidth = m_passwordToggleButton->width();
                const int padding = 8;
                m_passwordEdit->setTextMargins(0, 0, buttonWidth + padding, 0);
                const int x = m_passwordEdit->width() - buttonWidth - padding;
                const int y = (m_passwordEdit->height() - m_passwordToggleButton->height()) / 2;
                m_passwordToggleButton->move(x, y);
            });
        }
    }
    return QWidget::eventFilter(watched, event);
}
