#include "QtSidebar.h"
#include "QtThemeManager.h"

#include <QtGlobal>
#include <QHBoxLayout>
#include <QPainter>
#include <QPixmap>
#include <QStyle>
#include <QSvgRenderer>

QtSidebar::QtSidebar(QtThemeManager* themeManager, QWidget* parent)
    : QWidget(parent),
      m_themeManager(themeManager),
      m_sidebarContent(nullptr),
      m_mainLayout(nullptr),
      m_navLayout(nullptr),
      m_menuButton(nullptr),
      m_menuIconLabel(nullptr),
      m_widthAnimation(nullptr),
      m_hoverFadeAnimation(nullptr),
      m_hoverLabel(nullptr),
      m_isExpanded(false),
      m_selectedPage(Page::None) {
    setupUI();
    applyTheme();

    // Set default selected page
    setSelectedPage(Page::Wallet);

    // Register for visibility-aware theme updates
    if (m_themeManager) {
        m_themeManager->registerThemedWidget(this, [this]() {
            applyTheme();
        });
    }
}

QtSidebar::~QtSidebar() {
    if (m_hoverLabel && m_hoverLabel->parentWidget() != this) {
        delete m_hoverLabel;
    }
}

void QtSidebar::setupUI() {
    setFixedWidth(COLLAPSED_WIDTH);

    // Main layout
    m_mainLayout = new QVBoxLayout(this);
    m_mainLayout->setContentsMargins(0, 0, 0, 0);
    m_mainLayout->setSpacing(0);

    // Sidebar content widget
    m_sidebarContent = new QWidget(this);
    m_navLayout = new QVBoxLayout(m_sidebarContent);
    m_navLayout->setContentsMargins(14, 24, 14, 24);
    m_navLayout->setSpacing(18);

    // Hamburger menu button at the top.
    // Left margin = 15px matches every nav button so the icon stays pinned at the exact
    // same horizontal column (x = 15px) in both collapsed and expanded states.
    m_menuButton = new QPushButton(m_sidebarContent);
    m_menuButton->setProperty("class", "sidebar-menu-button");
    m_menuButton->setCursor(Qt::PointingHandCursor);
    m_menuButton->setFixedHeight(BUTTON_HEIGHT);
    updateToggleTooltip();

    auto* menuLayout = new QHBoxLayout(m_menuButton);
    menuLayout->setContentsMargins(15, 0, 15, 0);
    menuLayout->setSpacing(0);
    menuLayout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_menuIconLabel = new QLabel(m_menuButton);
    m_menuIconLabel->setObjectName("menuIcon");
    m_menuIconLabel->setAlignment(Qt::AlignCenter);
    m_menuIconLabel->setFixedSize(ICON_SIZE, ICON_SIZE);
    menuLayout->addWidget(m_menuIconLabel, 0, Qt::AlignLeft | Qt::AlignVCenter);

    m_navLayout->addWidget(m_menuButton);
    connect(m_menuButton, &QPushButton::clicked, this, &QtSidebar::toggleSidebar);

    createNavigationButtons();

    // Push Sign Out to the bottom
    m_navLayout->addStretch();

    // Sign Out button
    m_signOutItem = createNavButton("Sign Out", "signOutIcon", "signOutText",
                                    "sidebar-nav-button signout-button", /*isSignOut=*/true);
    m_navLayout->addWidget(m_signOutItem.button);
    connect(m_signOutItem.button, &QPushButton::clicked, this, [this]() {
        emit signOutRequested();
    });

    m_mainLayout->addWidget(m_sidebarContent);

    // Floating hover tooltip for collapsed mode.
    // Parented to parentWidget() (not `this`) so it isn't clipped by QtSidebar's right edge.
    QWidget* hoverParent = parentWidget() ? parentWidget() : this;
    m_hoverLabel = new QLabel(hoverParent);
    m_hoverLabel->setObjectName("hoverLabel");
    m_hoverLabel->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    m_hoverLabel->hide();

    // Smooth decelerating width animation (OutCubic — crisp, no overshoot/squish below 90px)
    m_widthAnimation = new QPropertyAnimation(this, "sidebarWidth", this);
    m_widthAnimation->setDuration(ANIMATION_DURATION_MS);
    m_widthAnimation->setEasingCurve(QEasingCurve::OutCubic);

    connect(m_widthAnimation, &QPropertyAnimation::finished, this, [this]() {
        syncLabelsToWidth(width());
    });

    // Hover label fade animation
    m_hoverFadeAnimation = new QPropertyAnimation(this);
    m_hoverFadeAnimation->setDuration(120);
    m_hoverFadeAnimation->setEasingCurve(QEasingCurve::OutQuad);

    // Install event filters on nav buttons for collapsed hover labels
    m_walletItem.button->installEventFilter(this);
    m_topCryptosItem.button->installEventFilter(this);
    m_settingsItem.button->installEventFilter(this);
    m_signOutItem.button->installEventFilter(this);
}

QtSidebar::NavItem QtSidebar::createNavButton(const QString& labelText,
                                              const QString& iconObjectName,
                                              const QString& textObjectName,
                                              const QString& cssClass, bool isSignOut) {
    NavItem item;
    item.labelText = labelText;
    item.isSignOut = isSignOut;

    item.button = new QPushButton(m_sidebarContent);
    item.button->setProperty("class", cssClass);
    item.button->setCursor(Qt::PointingHandCursor);
    item.button->setToolTip(labelText);
    item.button->setFixedHeight(BUTTON_HEIGHT);

    // Center icon in collapsed mode: button width = 90 - 14*2 = 62 -> (62 - 32) / 2 = 15px.
    // AlignLeft keeps the icon anchored at x = 15px at every intermediate width.
    auto* layout = new QHBoxLayout(item.button);
    layout->setContentsMargins(15, 0, 15, 0);
    layout->setSpacing(16);
    layout->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    item.iconLabel = new QLabel(item.button);
    item.iconLabel->setObjectName(iconObjectName);
    item.iconLabel->setAlignment(Qt::AlignCenter);
    item.iconLabel->setFixedSize(ICON_SIZE, ICON_SIZE);
    layout->addWidget(item.iconLabel, 0, Qt::AlignLeft | Qt::AlignVCenter);

    item.textLabel = new QLabel(labelText, item.button);
    item.textLabel->setObjectName(textObjectName);
    item.textLabel->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    // Ignored horizontal policy + 0 min width prevents the label from inflating the button's
    // minimumSizeHint and fighting setFixedWidth() while the sidebar animates.
    item.textLabel->setMinimumWidth(0);
    item.textLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    item.textLabel->setVisible(false);

    item.textOpacity = new QGraphicsOpacityEffect(item.textLabel);
    item.textOpacity->setOpacity(0.0);
    item.textLabel->setGraphicsEffect(item.textOpacity);

    layout->addWidget(item.textLabel, 1);

    return item;
}

void QtSidebar::createNavigationButtons() {
    m_walletItem = createNavButton("Wallet", "walletIcon", "walletText", "sidebar-nav-button");
    m_navLayout->addWidget(m_walletItem.button);
    connect(m_walletItem.button, &QPushButton::clicked, this, [this]() {
        setSelectedPage(Page::Wallet);
        emit navigateToWallet();
    });

    m_topCryptosItem =
        createNavButton("Markets", "topCryptosIcon", "topCryptosText", "sidebar-nav-button");
    m_navLayout->addWidget(m_topCryptosItem.button);
    connect(m_topCryptosItem.button, &QPushButton::clicked, this, [this]() {
        setSelectedPage(Page::TopCryptos);
        emit navigateToTopCryptos();
    });

    m_settingsItem =
        createNavButton("Settings", "settingsIcon", "settingsText", "sidebar-nav-button");
    m_navLayout->addWidget(m_settingsItem.button);
    connect(m_settingsItem.button, &QPushButton::clicked, this, [this]() {
        setSelectedPage(Page::Settings);
        emit navigateToSettings();
    });
}

void QtSidebar::setSelectedPage(Page page) {
    m_selectedPage = page;
    m_walletItem.button->setProperty("selected", page == Page::Wallet);
    m_topCryptosItem.button->setProperty("selected", page == Page::TopCryptos);
    m_settingsItem.button->setProperty("selected", page == Page::Settings);

    auto repolish = [](QPushButton* btn) {
        btn->style()->unpolish(btn);
        btn->style()->polish(btn);
    };
    repolish(m_walletItem.button);
    repolish(m_topCryptosItem.button);
    repolish(m_settingsItem.button);

    auto updateItem = [this](NavItem& item, bool selected, Page pageType) {
        const QColor color = selected ? Qt::white : m_themeManager->textColor();
        if (item.iconLabel && m_iconCache.contains(pageType)) {
            const auto& icons = m_iconCache[pageType];
            item.iconLabel->setPixmap(selected ? icons.active : icons.inactive);
        }
        if (item.textLabel) {
            QtThemeManager::applyStyleSheetIfChanged(
                item.textLabel, QStringLiteral("color: %1;").arg(color.name()));
        }
    };

    updateItem(m_walletItem, page == Page::Wallet, Page::Wallet);
    updateItem(m_topCryptosItem, page == Page::TopCryptos, Page::TopCryptos);
    updateItem(m_settingsItem, page == Page::Settings, Page::Settings);

    update();
}

void QtSidebar::toggleSidebar() {
    setExpanded(!m_isExpanded, /*animated=*/true);
}

void QtSidebar::setExpanded(bool expanded, bool animated) {
    const int targetWidth = expanded ? EXPANDED_WIDTH : COLLAPSED_WIDTH;

    if (m_isExpanded == expanded && width() == targetWidth &&
        (!m_widthAnimation || m_widthAnimation->state() != QAbstractAnimation::Running)) {
        return;
    }

    m_isExpanded = expanded;
    updateToggleTooltip();
    hideHoverLabel(/*immediate=*/true);

    if (animated) {
        animateSidebar(expanded);
    } else {
        if (m_widthAnimation && m_widthAnimation->state() == QAbstractAnimation::Running) {
            m_widthAnimation->stop();
        }
        setSidebarWidth(targetWidth);
    }

    emit expandedChanged(m_isExpanded);
}

void QtSidebar::updateToggleTooltip() {
    if (m_menuButton) {
        m_menuButton->setToolTip(m_isExpanded ? QStringLiteral("Collapse Menu")
                                              : QStringLiteral("Expand Menu"));
    }
}

void QtSidebar::animateSidebar(bool expand) {
    const int targetWidth = expand ? EXPANDED_WIDTH : COLLAPSED_WIDTH;
    const int startWidth = width();
    const int totalDistance = EXPANDED_WIDTH - COLLAPSED_WIDTH;

    if (m_widthAnimation->state() == QAbstractAnimation::Running) {
        m_widthAnimation->stop();
    }

    if (startWidth == targetWidth) {
        syncLabelsToWidth(targetWidth);
        return;
    }

    // Scale duration proportionally to remaining distance so mid-flight reversals
    // keep a natural, consistent velocity without feeling sluggish.
    const qreal remainingFraction =
        qBound(0.0, static_cast<qreal>(qAbs(targetWidth - startWidth)) / totalDistance, 1.0);
    const int adjustedDuration =
        qBound(MIN_ANIMATION_DURATION_MS,
               static_cast<int>(ANIMATION_DURATION_MS * remainingFraction), ANIMATION_DURATION_MS);

    m_widthAnimation->setDuration(adjustedDuration);
    m_widthAnimation->setStartValue(startWidth);
    m_widthAnimation->setEndValue(targetWidth);
    m_widthAnimation->start();
}

void QtSidebar::syncLabelsToWidth(int currentWidth) {
    const qreal progress = qBound(
        0.0,
        static_cast<qreal>(currentWidth - COLLAPSED_WIDTH) / (EXPANDED_WIDTH - COLLAPSED_WIDTH),
        1.0);
    const bool showLabels = progress > LABEL_SHOW_THRESHOLD;

    const std::array<NavItem*, 4> items = {&m_walletItem, &m_topCryptosItem, &m_settingsItem,
                                           &m_signOutItem};

    for (size_t i = 0; i < items.size(); ++i) {
        NavItem* item = items[i];
        if (!item || !item->textLabel || !item->textOpacity) {
            continue;
        }

        // Subtle per-row stagger derived purely from current width progress:
        // 100% deterministic, zero timers, and smoothly reversible on mid-flight clicks.
        const qreal start = 0.22 + static_cast<qreal>(i) * 0.05;
        const qreal end = start + 0.50;
        const qreal t = qBound(0.0, (progress - start) / (end - start), 1.0);
        const qreal smoothOpacity = t * t * (3.0 - 2.0 * t);  // smoothstep easing

        item->textOpacity->setOpacity(smoothOpacity);
        if (item->textLabel->isVisible() != showLabels) {
            item->textLabel->setVisible(showLabels);
        }
    }
}

void QtSidebar::setSidebarWidth(int w) {
    const int clamped = qBound(COLLAPSED_WIDTH, w, EXPANDED_WIDTH);
    const bool changed = (width() != clamped);
    setFixedWidth(clamped);
    syncLabelsToWidth(clamped);
    if (changed) {
        emit sidebarWidthChanged(clamped);
    }
}

bool QtSidebar::eventFilter(QObject* obj, QEvent* event) {
    // Ignore hover tooltips while animating or expanded
    if (m_isExpanded ||
        (m_widthAnimation && m_widthAnimation->state() == QAbstractAnimation::Running)) {
        return QWidget::eventFilter(obj, event);
    }

    const std::array<const NavItem*, 4> items = {&m_walletItem, &m_topCryptosItem, &m_settingsItem,
                                                 &m_signOutItem};
    for (const NavItem* item : items) {
        if (obj == item->button) {
            if (event->type() == QEvent::Enter) {
                showHoverLabel(item->labelText, item->button, item->isSignOut);
            } else if (event->type() == QEvent::Leave) {
                hideHoverLabel(/*immediate=*/false);
            }
            break;
        }
    }

    return QWidget::eventFilter(obj, event);
}

QIcon QtSidebar::createColoredIcon(const QString& svgPath, const QColor& color) {
    QSvgRenderer renderer(svgPath);
    QPixmap pixmap(ICON_SIZE, ICON_SIZE);
    pixmap.fill(Qt::transparent);

    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);

    renderer.render(&painter);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixmap.rect(), color);
    painter.end();

    return QIcon(pixmap);
}

void QtSidebar::applyTheme() {
    if (!m_themeManager) {
        return;
    }

    const QString sidebarBg = m_themeManager->secondaryColor().name();
    const QString borderColor = m_themeManager->accentColor().name();
    const QString textColor = m_themeManager->textColor().name();
    const QColor accentColor = m_themeManager->accentColor();

    const QString hoverColor = m_themeManager->lightInfo().name();
    const QString pressedColor = accentColor.darker(110).name();
    const QString signOutColor = m_themeManager->negativeColor().name();
    const QString accentColorName = accentColor.name();

    const QString sidebarStyle = QStringLiteral(R"(
        QtSidebar {
            background-color: %1;
            border-right: 3px solid %2;
        }
        QPushButton[class="sidebar-menu-button"] {
            background-color: %1;
            border: none;
            border-radius: 12px;
            padding: 0px;
            text-align: center;
        }
        QPushButton[class="sidebar-menu-button"]:hover {
            background-color: %7;
        }
        QPushButton[class="sidebar-menu-button"]:pressed {
            background-color: %4;
        }
        QPushButton[class="sidebar-nav-button"] {
            background-color: transparent;
            color: %5;
            border: none;
            border-radius: 12px;
            padding: 0px;
            text-align: left;
        }
        QPushButton[class="sidebar-nav-button"]:hover {
            background-color: %7;
        }
        QPushButton[class="sidebar-nav-button"]:pressed {
            background-color: %4;
        }
        QPushButton[class="sidebar-nav-button"][selected="true"] {
            background-color: %3;
            color: white;
        }
        QPushButton[class~="signout-button"] {
            background-color: %3;
            color: white;
            border: none;
            border-radius: 12px;
        }
        QPushButton[class~="signout-button"]:hover {
            background-color: %7;
            color: %6;
        }
        QLabel {
            background-color: transparent;
            color: %5;
        }
        QLabel#signOutText {
            color: inherit;
        }
    )")
                                     .arg(sidebarBg, borderColor, accentColorName, pressedColor,
                                          textColor, signOutColor, hoverColor);

    QtThemeManager::applyStyleSheetIfChanged(this, sidebarStyle);

    cacheIcons();

    const QIcon menuIcon = createColoredIcon(":/icons/icons/menu.svg", QColor(textColor));
    const QIcon signOutIcon = createColoredIcon(":/icons/icons/logout.svg", QColor(signOutColor));

    if (m_menuIconLabel) {
        m_menuIconLabel->setPixmap(menuIcon.pixmap(ICON_SIZE, ICON_SIZE));
    }
    if (m_signOutItem.iconLabel) {
        m_signOutItem.iconLabel->setPixmap(signOutIcon.pixmap(ICON_SIZE, ICON_SIZE));
    }

    QFont textFont = m_themeManager->buttonFont();
    textFont.setPointSize(14);
    textFont.setWeight(QFont::Medium);

    const std::array<NavItem*, 4> items = {&m_walletItem, &m_topCryptosItem, &m_settingsItem,
                                           &m_signOutItem};
    for (NavItem* item : items) {
        if (item->textLabel) {
            item->textLabel->setFont(textFont);
        }
    }

    if (m_selectedPage != Page::None) {
        setSelectedPage(m_selectedPage);
    } else {
        update();
    }
}

void QtSidebar::showHoverLabel(const QString& text, QPushButton* anchorButton, bool isSignOut) {
    if (!m_hoverLabel || !anchorButton || !m_themeManager) {
        return;
    }

    m_hoverLabel->setText(text);

    if (isSignOut) {
        const QString accentColor = m_themeManager->accentColor().name();
        QtThemeManager::applyStyleSheetIfChanged(
            m_hoverLabel, QStringLiteral("background-color: %1; color: white; padding: 6px 12px; "
                                         "border-radius: 6px; border: 1px solid %1;")
                              .arg(accentColor));
    } else {
        QtThemeManager::applyStyleSheetIfChanged(
            m_hoverLabel,
            QStringLiteral("background-color: %1; color: %2; padding: 6px 12px; "
                           "border-radius: 6px; border: 1px solid %3;")
                .arg(m_themeManager->secondaryColor().name(), m_themeManager->textColor().name(),
                     m_themeManager->accentColor().name()));
    }

    m_hoverLabel->adjustSize();

    // Map anchor button center into the hover label's parent coordinates so the tooltip
    // floats cleanly to the right of the collapsed sidebar without getting clipped.
    QWidget* hoverParent = m_hoverLabel->parentWidget();
    const QPoint sidebarTopRight =
        hoverParent ? mapTo(hoverParent, QPoint(width() + 8, 0)) : QPoint(width() + 8, 0);
    const QPoint btnCenter =
        hoverParent ? anchorButton->mapTo(hoverParent, QPoint(0, anchorButton->height() / 2))
                    : QPoint(0, anchorButton->y() + anchorButton->height() / 2);

    m_hoverLabel->move(sidebarTopRight.x(), btnCenter.y() - m_hoverLabel->height() / 2);
    m_hoverLabel->raise();

    animateHoverLabelOpacity(1.0);
}

void QtSidebar::animateHoverLabelOpacity(qreal targetOpacity) {
    if (!m_hoverLabel) {
        return;
    }

    auto* opacityEffect = qobject_cast<QGraphicsOpacityEffect*>(m_hoverLabel->graphicsEffect());
    if (!opacityEffect) {
        opacityEffect = new QGraphicsOpacityEffect(m_hoverLabel);
        m_hoverLabel->setGraphicsEffect(opacityEffect);
    }

    if (targetOpacity > 0.0 && !m_hoverLabel->isVisible()) {
        opacityEffect->setOpacity(0.0);
        m_hoverLabel->show();
    }

    if (m_hoverFadeAnimation->state() == QAbstractAnimation::Running) {
        m_hoverFadeAnimation->stop();
    }

    if (m_hoverFadeFinishedConn) {
        disconnect(m_hoverFadeFinishedConn);
    }

    m_hoverFadeAnimation->setTargetObject(opacityEffect);
    m_hoverFadeAnimation->setPropertyName("opacity");
    m_hoverFadeAnimation->setStartValue(opacityEffect->opacity());
    m_hoverFadeAnimation->setEndValue(targetOpacity);
    m_hoverFadeAnimation->start();

    if (qFuzzyIsNull(targetOpacity)) {
        m_hoverFadeFinishedConn =
            connect(m_hoverFadeAnimation, &QPropertyAnimation::finished, this, [this]() {
                if (m_hoverLabel) {
                    m_hoverLabel->hide();
                }
            });
    }
}

void QtSidebar::hideHoverLabel(bool immediate) {
    if (!m_hoverLabel) {
        return;
    }

    if (immediate) {
        if (m_hoverFadeAnimation && m_hoverFadeAnimation->state() == QAbstractAnimation::Running) {
            m_hoverFadeAnimation->stop();
        }
        if (m_hoverFadeFinishedConn) {
            disconnect(m_hoverFadeFinishedConn);
        }
        m_hoverLabel->hide();
    } else if (m_hoverLabel->isVisible()) {
        animateHoverLabelOpacity(0.0);
    }
}

void QtSidebar::cacheIcons() {
    const QColor activeColor = Qt::white;
    const QColor inactiveColor = m_themeManager->textColor();

    auto cacheForPage = [&](Page page, const QString& path) {
        m_iconCache[page] = {createColoredIcon(path, activeColor).pixmap(ICON_SIZE, ICON_SIZE),
                             createColoredIcon(path, inactiveColor).pixmap(ICON_SIZE, ICON_SIZE)};
    };

    cacheForPage(Page::Wallet, ":/icons/icons/wallet.svg");
    cacheForPage(Page::TopCryptos, ":/icons/icons/chart.svg");
    cacheForPage(Page::Settings, ":/icons/icons/settings.svg");
}
