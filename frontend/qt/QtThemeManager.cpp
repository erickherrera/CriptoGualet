#include "QtThemeManager.h"
#include <QApplication>
#include <QCoreApplication>
#include <QStyle>
#include <QVector>
#include <utility>

namespace {

struct ThemeTokens {
    QColor primary;
    QColor secondary;
    QColor background;
    QColor surface;
    QColor text;
    QColor accent;
    QColor error;
    QColor success;
    QColor warning;
    QColor info;
    QColor dimmedText;
    QColor disabledText;
    QColor defaultBorder;
    QColor subtitle;
    int titlePointSize;
    int buttonPointSize;
    const char* monoFontFamily;
};

const std::array<ThemeTokens, 4>& themeTable() {
    static const std::array<ThemeTokens, 4> kThemes = {{
        // ThemeType::DARK (index 0)
        {
            QColor(51, 65, 85),     // primary (Slate-700)
            QColor(100, 116, 139),  // secondary (Slate-500)
            QColor(15, 23, 42),     // background (Slate-900)
            QColor(30, 41, 59),     // surface (Slate-800)
            QColor(248, 250, 252),  // text (Slate-50)
            QColor(59, 130, 246),   // accent (Blue-500)
            QColor(239, 68, 68),    // error (Red-500)
            QColor(34, 197, 94),    // success (Green-500)
            QColor(245, 158, 11),   // warning (Amber-500)
            QColor(59, 130, 246),   // info (Blue-500)
            QColor(148, 163, 184),  // dimmedText (Slate-400)
            QColor(71, 85, 105),    // disabledText (Slate-600)
            QColor(100, 116, 139),  // defaultBorder (Slate-500)
            QColor(148, 163, 184),  // subtitle (Slate-400)
            16,                     // titlePointSize
            10,                     // buttonPointSize
            "Consolas"              // monoFontFamily
        },
        // ThemeType::LIGHT (index 1)
        {
            QColor(255, 255, 255),  // primary (White)
            QColor(148, 163, 184),  // secondary (Slate-400)
            QColor(255, 255, 255),  // background (White)
            QColor(255, 255, 255),  // surface (White)
            QColor(15, 23, 42),     // text (Slate-900)
            QColor(59, 130, 246),   // accent (Blue-500)
            QColor(239, 68, 68),    // error (Red-500)
            QColor(34, 197, 94),    // success (Green-500)
            QColor(245, 158, 11),   // warning (Amber-500)
            QColor(59, 130, 246),   // info (Blue-500)
            QColor(100, 116, 139),  // dimmedText (Slate-500)
            QColor(148, 163, 184),  // disabledText (Slate-400)
            QColor(148, 163, 184),  // defaultBorder (Slate-400)
            QColor(100, 116, 139),  // subtitle (Slate-500)
            16,                     // titlePointSize
            10,                     // buttonPointSize
            "Consolas"              // monoFontFamily
        },
        // ThemeType::CRYPTO_DARK (index 2)
        {
            QColor(24, 24, 27),     // primary (Zinc-900)
            QColor(63, 63, 70),     // secondary (Zinc-700)
            QColor(9, 9, 11),       // background (Zinc-950)
            QColor(24, 24, 27),     // surface (Zinc-900)
            QColor(250, 250, 250),  // text (Zinc-50)
            QColor(168, 85, 247),   // accent (Purple-500)
            QColor(239, 68, 68),    // error (Red-500)
            QColor(34, 197, 94),    // success (Green-500)
            QColor(245, 158, 11),   // warning (Amber-500)
            QColor(168, 85, 247),   // info (Purple-500)
            QColor(161, 161, 170),  // dimmedText (Zinc-400)
            QColor(63, 63, 70),     // disabledText (Zinc-700)
            QColor(63, 63, 70),     // defaultBorder (Zinc-700)
            QColor(161, 161, 170),  // subtitle (Zinc-400)
            18,                     // titlePointSize
            11,                     // buttonPointSize
            "JetBrains Mono"        // monoFontFamily
        },
        // ThemeType::CRYPTO_LIGHT (index 3)
        {
            QColor(255, 255, 255),  // primary (White)
            QColor(161, 161, 170),  // secondary (Zinc-400)
            QColor(255, 255, 255),  // background (White)
            QColor(255, 255, 255),  // surface (White)
            QColor(9, 9, 11),       // text (Zinc-950)
            QColor(168, 85, 247),   // accent (Purple-500)
            QColor(239, 68, 68),    // error (Red-500)
            QColor(34, 197, 94),    // success (Green-500)
            QColor(245, 158, 11),   // warning (Amber-500)
            QColor(168, 85, 247),   // info (Purple-500)
            QColor(113, 113, 122),  // dimmedText (Zinc-500)
            QColor(161, 161, 170),  // disabledText (Zinc-400)
            QColor(161, 161, 170),  // defaultBorder (Zinc-400)
            QColor(113, 113, 122),  // subtitle (Zinc-500)
            18,                     // titlePointSize
            11,                     // buttonPointSize
            "JetBrains Mono"        // monoFontFamily
        },
    }};
    return kThemes;
}

QColor withAlpha15(const QColor& base) {
    return QColor(base.red(), base.green(), base.blue(), 38);
}

QFont makeUiFont(int pointSize, QFont::Weight weight) {
    QFont font(QStringLiteral("Segoe UI"), pointSize, weight);
    font.setFamilies({QStringLiteral("Segoe UI"), QStringLiteral("Inter"),
                      QStringLiteral("SF Pro Text"), QStringLiteral("Sans-Serif")});
    return font;
}

QFont makeMonoFont(const char* primaryFamily, int pointSize) {
    QFont font(QString::fromLatin1(primaryFamily), pointSize);
    font.setFamilies({QString::fromLatin1(primaryFamily), QStringLiteral("Consolas"),
                      QStringLiteral("Menlo"), QStringLiteral("Monospace")});
    return font;
}

/**
 * RAII repaint freeze across all visible top-level windows.
 *
 * Suppresses intermediate repaints while QPalette, QApplication::setStyleSheet,
 * and all widget theme callbacks execute, then triggers a single coalesced
 * repaint per window on scope exit for an atomic, flicker-free transition.
 */
class ScopedRepaintFreeze {
  public:
    ScopedRepaintFreeze() {
        if (!qobject_cast<QApplication*>(QCoreApplication::instance())) {
            return;
        }
        const QWidgetList topLevels = QApplication::topLevelWidgets();
        m_frozenWindows.reserve(topLevels.size());
        for (QWidget* window : topLevels) {
            if (window && window->isVisible() && window->updatesEnabled()) {
                window->setUpdatesEnabled(false);
                m_frozenWindows.append(window);
            }
        }
    }

    ~ScopedRepaintFreeze() {
        for (const QPointer<QWidget>& window : m_frozenWindows) {
            if (window) {
                window->setUpdatesEnabled(true);
                window->update();
            }
        }
    }

    ScopedRepaintFreeze(const ScopedRepaintFreeze&) = delete;
    ScopedRepaintFreeze& operator=(const ScopedRepaintFreeze&) = delete;

  private:
    QVector<QPointer<QWidget>> m_frozenWindows;
};

}  // namespace

QtThemeManager& QtThemeManager::instance() {
    static QtThemeManager instance;
    return instance;
}

QtThemeManager::QtThemeManager(QObject* parent) : QObject(parent) {
    loadThemeTokens(m_currentTheme);
}

size_t QtThemeManager::themeIndex(ThemeType theme) {
    const auto idx = static_cast<size_t>(theme);
    return idx < kThemeCount ? idx : static_cast<size_t>(ThemeType::CRYPTO_DARK);
}

int QtThemeManager::spacing(int scale) const {
    switch (scale) {
        case 0:
            return 0;
        case 1:
            return 4;
        case 2:
            return 8;
        case 3:
            return 12;
        case 4:
            return 16;
        case 5:
            return 20;
        case 6:
            return 24;
        case 8:
            return 32;
        case 10:
            return 40;
        case 12:
            return 48;
        case 16:
            return 64;
        case 20:
            return 80;
        case 24:
            return 96;
        default:
            return 16;
    }
}

void QtThemeManager::loadThemeTokens(ThemeType theme) {
    const ThemeTokens& t = themeTable()[themeIndex(theme)];

    m_primaryColor = t.primary;
    m_secondaryColor = t.secondary;
    m_backgroundColor = t.background;
    m_surfaceColor = t.surface;
    m_textColor = t.text;
    m_accentColor = t.accent;
    m_errorColor = t.error;
    m_successColor = t.success;
    m_warningColor = t.warning;

    // Semantic colors
    m_positiveColor = t.success;
    m_negativeColor = t.error;
    m_infoColor = t.info;

    // Tinted backgrounds (15% opacity)
    m_lightPositiveColor = withAlpha15(t.success);
    m_lightNegativeColor = withAlpha15(t.error);
    m_lightWarningColor = withAlpha15(t.warning);
    m_lightErrorColor = withAlpha15(t.error);
    m_lightInfoColor = withAlpha15(t.info);

    // Dimmed text variants
    m_dimmedTextColor = t.dimmedText;
    m_disabledTextColor = t.disabledText;

    // Border colors
    m_defaultBorderColor = t.defaultBorder;
    m_errorBorderColor = t.error;
    m_successBorderColor = t.success;

    // Typography
    m_titleFont = makeUiFont(t.titlePointSize, QFont::Bold);
    m_buttonFont = makeUiFont(t.buttonPointSize, QFont::Medium);
    m_textFont = makeUiFont(10, QFont::Normal);
    m_monoFont = makeMonoFont(t.monoFontFamily, 10);

    // Subtitle and focus accents
    m_subtitleColor = t.subtitle;
    m_focusBorderColor = m_accentColor;
}

void QtThemeManager::ensureApplicationStyleApplied() {
    if (!m_applicationStyled) {
        updateApplicationStyle();
    }
}

void QtThemeManager::applyTheme(ThemeType theme) {
    if (m_applicationStyled && theme == m_currentTheme) {
        return;
    }

    ScopedRepaintFreeze freeze;

    m_currentTheme = theme;
    ++m_themeRevision;
    loadThemeTokens(theme);

    updateApplicationStyle();
    applyThemeToVisibleWidgets();
    emit themeChanged(theme);
}

void QtThemeManager::applyTheme(const QString& themeName) {
    const QString normalized = themeName.trimmed().toLower();
    if (normalized == QLatin1String("dark")) {
        applyTheme(ThemeType::DARK);
    } else if (normalized == QLatin1String("light")) {
        applyTheme(ThemeType::LIGHT);
    } else if (normalized == QLatin1String("crypto-dark")) {
        applyTheme(ThemeType::CRYPTO_DARK);
    } else if (normalized == QLatin1String("crypto-light")) {
        applyTheme(ThemeType::CRYPTO_LIGHT);
    }
}

void QtThemeManager::registerThemedWidget(QWidget* widget, std::function<void()> applyCallback,
                                          bool alreadyApplied) {
    if (!widget || !applyCallback) {
        return;
    }

    const bool isNew = !m_themedWidgets.contains(widget);
    ThemedWidgetEntry& entry = m_themedWidgets[widget];
    entry.widget = widget;
    entry.callback = std::move(applyCallback);
    entry.appliedRevision = alreadyApplied ? m_themeRevision : 0;

    if (isNew) {
        widget->installEventFilter(this);
        connect(widget, &QObject::destroyed, this,
                [this, widget]() { m_themedWidgets.remove(widget); });
    }

    if (!alreadyApplied && widget->isVisible()) {
        entry.appliedRevision = m_themeRevision;
        auto cb = entry.callback;
        cb();
    }
}

void QtThemeManager::applyStyleSheetIfChanged(QWidget* widget, const QString& styleSheet) {
    if (!widget) {
        return;
    }
    if (widget->styleSheet() != styleSheet) {
        widget->setStyleSheet(styleSheet);
    }
}

bool QtThemeManager::eventFilter(QObject* watched, QEvent* event) {
    if (event && event->type() == QEvent::Show) {
        if (auto* widget = qobject_cast<QWidget*>(watched)) {
            auto it = m_themedWidgets.find(widget);
            if (it != m_themedWidgets.end() && it->appliedRevision != m_themeRevision) {
                it->appliedRevision = m_themeRevision;
                auto cb = it->callback;
                if (cb) {
                    const bool wasEnabled = widget->updatesEnabled();
                    if (wasEnabled) {
                        widget->setUpdatesEnabled(false);
                    }
                    cb();
                    if (wasEnabled) {
                        widget->setUpdatesEnabled(true);
                    }
                }
            }
        }
    }
    return QObject::eventFilter(watched, event);
}

void QtThemeManager::applyThemeToVisibleWidgets() {
    // Snapshot registered widgets first so callbacks that create/destroy
    // child widgets cannot invalidate iteration over m_themedWidgets.
    QVector<QPointer<QWidget>> snapshot;
    snapshot.reserve(m_themedWidgets.size());
    for (auto it = m_themedWidgets.cbegin(); it != m_themedWidgets.cend(); ++it) {
        if (it->widget && it->widget->isVisible()) {
            snapshot.append(it->widget);
        }
    }

    for (const QPointer<QWidget>& widget : snapshot) {
        if (!widget) {
            continue;
        }
        auto it = m_themedWidgets.find(widget.data());
        if (it == m_themedWidgets.end() || it->appliedRevision == m_themeRevision) {
            continue;
        }
        it->appliedRevision = m_themeRevision;
        auto cb = it->callback;
        if (cb) {
            cb();
        }
    }
}

QPalette QtThemeManager::buildPalette() const {
    QPalette pal;

    pal.setColor(QPalette::Window, m_backgroundColor);
    pal.setColor(QPalette::WindowText, m_textColor);
    pal.setColor(QPalette::Base, m_surfaceColor);
    pal.setColor(QPalette::AlternateBase, m_primaryColor);
    pal.setColor(QPalette::ToolTipBase, m_surfaceColor);
    pal.setColor(QPalette::ToolTipText, m_textColor);
    pal.setColor(QPalette::PlaceholderText, m_dimmedTextColor);
    pal.setColor(QPalette::Text, m_textColor);
    pal.setColor(QPalette::Button, m_surfaceColor);
    pal.setColor(QPalette::ButtonText, m_textColor);
    pal.setColor(QPalette::BrightText, Qt::white);
    pal.setColor(QPalette::Highlight, m_accentColor);
    pal.setColor(QPalette::HighlightedText, Qt::white);
    pal.setColor(QPalette::Link, m_accentColor);
    pal.setColor(QPalette::LinkVisited, m_accentColor.darker(120));
    pal.setColor(QPalette::Mid, m_secondaryColor);
    pal.setColor(QPalette::Dark, m_secondaryColor.darker(120));
    pal.setColor(QPalette::Shadow, m_backgroundColor.darker(140));

    // Disabled state colors
    pal.setColor(QPalette::Disabled, QPalette::WindowText, m_disabledTextColor);
    pal.setColor(QPalette::Disabled, QPalette::Text, m_disabledTextColor);
    pal.setColor(QPalette::Disabled, QPalette::ButtonText, m_disabledTextColor);
    pal.setColor(QPalette::Disabled, QPalette::Highlight, m_secondaryColor);
    pal.setColor(QPalette::Disabled, QPalette::HighlightedText, m_disabledTextColor);

    return pal;
}

const QtThemeManager::ThemeCache& QtThemeManager::ensureThemeCache(ThemeType theme) const {
    ThemeCache& cache = m_themeCaches[themeIndex(theme)];
    if (cache.populated) {
        return cache;
    }

    const QString bgHex = m_backgroundColor.name();
    const QString surfaceHex = m_surfaceColor.name();
    const QString textHex = m_textColor.name();
    const QString accentHex = m_accentColor.name();
    const QString accentLight110 = m_accentColor.lighter(110).name();
    const QString accentLight120 = m_accentColor.lighter(120).name();
    const QString accentLight130 = m_accentColor.lighter(130).name();
    const QString accentLight150 = m_accentColor.lighter(150).name();
    const QString accentDark110 = m_accentColor.darker(110).name();
    const QString accentDark120 = m_accentColor.darker(120).name();
    const QString accentDark200 = m_accentColor.darker(200).name();
    const QString secondaryHex = m_secondaryColor.name();
    const QString subtitleHex = m_subtitleColor.name();
    const QString focusBorderHex = m_focusBorderColor.name();
    const QString lightInfoHex = m_lightInfoColor.name();
    const QString disabledTextHex = m_disabledTextColor.name();
    const QString errorHex = m_errorColor.name();
    const QString successHex = m_successColor.name();

    const QString titleFamily = m_titleFont.family();
    const QString buttonFamily = m_buttonFont.family();
    const QString textFamily = m_textFont.family();
    const QString monoFamily = m_monoFont.family();
    const int titlePt = m_titleFont.pointSize();
    const int buttonPt = m_buttonFont.pointSize();
    const int textPt = m_textFont.pointSize();

    cache.palette = buildPalette();

    cache.buttonStyleSheet = QStringLiteral(R"(
        QPushButton {
            background-color: %1;
            color: %2;
            border: 2px solid %3;
            border-radius: 8px;
            padding: 8px 16px;
            font-family: %4;
            font-size: %5px;
            font-weight: 600;
            min-height: 20px;
        }
        QPushButton:hover {
            background-color: %6;
            border-color: %7;
        }
        QPushButton:pressed {
            background-color: %8;
        }
        QPushButton:disabled {
            background-color: %9;
            color: %10;
            border-color: %11;
        }
    )")
                                 .arg(surfaceHex, textHex, accentHex, buttonFamily)
                                 .arg(buttonPt)
                                 .arg(accentLight120, accentLight130, accentDark120,
                                      m_surfaceColor.darker(150).name(),
                                      m_textColor.darker(200).name(), accentDark200);

    cache.outlinedButtonStyleSheet = QStringLiteral(R"(
        QPushButton {
            background-color: transparent;
            color: %1;
            border: 2px solid %2;
            border-radius: 8px;
            padding: 8px 16px;
            font-family: %3;
            font-size: %4px;
            font-weight: 600;
            min-height: 20px;
        }
        QPushButton:hover {
            background-color: %5;
            border-color: %6;
        }
        QPushButton:pressed {
            background-color: %7;
        }
        QPushButton:disabled {
            color: %8;
            border-color: %9;
        }
    )")
                                         .arg(textHex, accentHex, buttonFamily)
                                         .arg(buttonPt)
                                         .arg(lightInfoHex, accentLight110,
                                              m_lightInfoColor.darker(110).name(), disabledTextHex,
                                              secondaryHex);

    cache.lineEditStyleSheet = QStringLiteral(R"(
        QLineEdit {
            background-color: %1;
            color: %2;
            border: 2px solid %3;
            border-radius: 6px;
            padding: 8px 12px;
            font-family: %4;
            font-size: %5px;
            selection-background-color: %6;
        }
        QLineEdit:focus {
            border-color: %7;
            background-color: %1;
        }
        QLineEdit:disabled {
            background-color: %8;
            color: %9;
            border-color: %10;
        }
    )")
                                   .arg(surfaceHex, textHex, secondaryHex, textFamily)
                                   .arg(textPt)
                                   .arg(accentLight150, focusBorderHex,
                                        m_surfaceColor.darker(120).name(),
                                        m_textColor.darker(150).name(),
                                        m_secondaryColor.darker(150).name());

    cache.labelStyleSheet = QStringLiteral(R"(
        QLabel {
            color: %1;
            font-family: %2;
            font-size: %3px;
            background-color: transparent;
            border: none;
        }
        QLabel[class="title"] {
            font-family: %2;
            font-size: %4px;
            font-weight: 700;
            color: %1;
        }
        QLabel[class="subtitle"] {
            font-family: %2;
            font-size: %5px;
            color: %6;
        }
        QLabel[class="balance-title"] {
            font-family: %2;
            font-size: 14px;
            font-weight: 500;
            color: %1;
        }
        QLabel[class="wallet-balance"] {
            font-family: %2;
            font-size: %9px;
            color: %1;
        }
        QLabel[class="address"] {
            font-family: %7;
            font-size: %3px;
            color: %1;
            background-color: %8;
            padding: 4px 8px;
            border-radius: 4px;
        }
    )")
                                .arg(textHex, textFamily)
                                .arg(textPt)
                                .arg(titlePt)
                                .arg(textPt - 2)
                                .arg(subtitleHex, monoFamily, accentHex)
                                .arg(textPt + 4);

    // Unified application-level stylesheet (QMainWindow, QToolTip, QMenuBar, QMenu,
    // navbar, and shared card chrome) applied once on QApplication.
    cache.mainWindowStyleSheet = QStringLiteral(R"(
        QMainWindow {
            background-color: %1;
            color: %2;
        }
        QToolTip {
            background-color: %3;
            color: %2;
            border: 1px solid %4;
            border-radius: 4px;
            padding: 4px;
            font-family: %5;
            font-size: 12px;
        }
        QMenuBar {
            background-color: %1;
            color: %2;
            border: none;
            padding: 2px;
        }
        QMenuBar::item {
            background-color: transparent;
            color: %2;
            padding: 4px 10px;
            border-radius: 4px;
        }
        QMenuBar::item:selected {
            background-color: %4;
        }
        QMenuBar::item:pressed {
            background-color: %9;
        }
        QMenu {
            background-color: %3;
            color: %2;
            border: 1px solid %6;
            border-radius: 4px;
            padding: 4px;
        }
        QMenu::item {
            padding: 6px 20px;
            border-radius: 4px;
        }
        QMenu::item:selected {
            background-color: %4;
        }
        QMainWindow > QWidget#contentContainer {
            background-color: %1;
        }
        QFrame[class="card"] {
            background-color: %3;
            border: 1px solid %6;
            border-radius: 12px;
            padding: 10px;
        }
        QFrame[class="navbar"] {
            background-color: transparent;
            border: none;
        }
        QLabel[class="navbar-title"] {
            font-family: %7;
            font-size: 30px;
            font-weight: bold;
            color: %2;
        }
        QPushButton[class="navbar-button"] {
            background-color: %4;
            color: #ffffff;
            border: 1px solid %4;
            border-radius: 6px;
            padding: 8px 16px;
            font-weight: 500;
        }
        QPushButton[class="navbar-button"]:hover {
            background-color: %8;
            border-color: %4;
        }
    )")
                                     .arg(bgHex, textHex, surfaceHex, accentHex, textFamily,
                                          secondaryHex, titleFamily, accentLight120, accentDark110);

    cache.cardStyleSheet = QStringLiteral(R"(
        QFrame {
            background-color: %1;
            border: 2px solid %2;
            border-radius: 12px;
            padding: 20px;
        }
        QFrame:hover {
            border-color: %2;
        }
    )")
                               .arg(surfaceHex, accentHex);

    cache.messageStyleSheet = QStringLiteral(R"(
        QLabel {
            padding: 8px;
            border-radius: 6px;
            font-weight: 500;
            border: none;
            color: %1;
        }
    )")
                                  .arg(textHex);

    cache.errorMessageStyleSheet = cache.messageStyleSheet + QStringLiteral(R"(
        QLabel {
            color: #ffffff;
            background-color: %1;
        }
    )")
                                                                 .arg(errorHex);

    cache.successMessageStyleSheet = cache.messageStyleSheet + QStringLiteral(R"(
        QLabel {
            color: #ffffff;
            background-color: %1;
        }
    )")
                                                                   .arg(successHex);

    cache.populated = true;
    return cache;
}

void QtThemeManager::updateApplicationStyle() {
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    if (!app) {
        return;
    }

    const ThemeCache& cache = ensureThemeCache(m_currentTheme);
    app->setPalette(cache.palette);

    if (m_lastAppliedAppStyleSheet != cache.mainWindowStyleSheet) {
        m_lastAppliedAppStyleSheet = cache.mainWindowStyleSheet;
        app->setStyleSheet(cache.mainWindowStyleSheet);
    }

    m_applicationStyled = true;
}

QPalette QtThemeManager::currentPalette() const {
    return ensureThemeCache(m_currentTheme).palette;
}

QString QtThemeManager::getButtonStyleSheet() const {
    return ensureThemeCache(m_currentTheme).buttonStyleSheet;
}

QString QtThemeManager::getOutlinedButtonStyleSheet() const {
    return ensureThemeCache(m_currentTheme).outlinedButtonStyleSheet;
}

QString QtThemeManager::getLineEditStyleSheet() const {
    return ensureThemeCache(m_currentTheme).lineEditStyleSheet;
}

QString QtThemeManager::getLabelStyleSheet() const {
    return ensureThemeCache(m_currentTheme).labelStyleSheet;
}

QString QtThemeManager::getMainWindowStyleSheet() const {
    return ensureThemeCache(m_currentTheme).mainWindowStyleSheet;
}

QString QtThemeManager::getCardStyleSheet() const {
    return ensureThemeCache(m_currentTheme).cardStyleSheet;
}

QString QtThemeManager::getMessageStyleSheet() const {
    return ensureThemeCache(m_currentTheme).messageStyleSheet;
}

QString QtThemeManager::getErrorMessageStyleSheet() const {
    return ensureThemeCache(m_currentTheme).errorMessageStyleSheet;
}

QString QtThemeManager::getSuccessMessageStyleSheet() const {
    return ensureThemeCache(m_currentTheme).successMessageStyleSheet;
}
