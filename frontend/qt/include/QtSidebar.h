#pragma once

#include <QGraphicsOpacityEffect>
#include <QLabel>
#include <QMap>
#include <QPointer>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>
#include <array>

class QtThemeManager;

class QtSidebar : public QWidget {
    Q_OBJECT
    Q_PROPERTY(int sidebarWidth READ width WRITE setSidebarWidth)

  public:
    enum class Page { Wallet, TopCryptos, Settings, None };
    explicit QtSidebar(QtThemeManager* themeManager, QWidget* parent = nullptr);
    ~QtSidebar() override;

    void toggleSidebar();
    void setExpanded(bool expanded, bool animated = true);
    bool isExpanded() const {
        return m_isExpanded;
    }

    void applyTheme();
    void setSelectedPage(Page page);
    void setSidebarWidth(int width);

  signals:
    void navigateToWallet();
    void navigateToSettings();
    void navigateToTopCryptos();
    void signOutRequested();
    void sidebarWidthChanged(int width);
    void expandedChanged(bool expanded);

  protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

  private:
    struct NavItem {
        QPushButton* button = nullptr;
        QLabel* iconLabel = nullptr;
        QLabel* textLabel = nullptr;
        QGraphicsOpacityEffect* textOpacity = nullptr;
        QString labelText;
        bool isSignOut = false;
    };

    struct IconPair {
        QPixmap active;
        QPixmap inactive;
    };

    void setupUI();
    void animateSidebar(bool expand);
    void createNavigationButtons();
    NavItem createNavButton(const QString& labelText, const QString& iconObjectName,
                            const QString& textObjectName, const QString& cssClass,
                            bool isSignOut = false);
    void syncLabelsToWidth(int currentWidth);
    void updateToggleTooltip();

    QIcon createColoredIcon(const QString& svgPath, const QColor& color);
    void showHoverLabel(const QString& text, QPushButton* anchorButton, bool isSignOut = false);
    void hideHoverLabel(bool immediate = false);
    void animateHoverLabelOpacity(qreal targetOpacity);
    void cacheIcons();

    QMap<Page, IconPair> m_iconCache;

    QtThemeManager* m_themeManager;
    QWidget* m_sidebarContent;
    QVBoxLayout* m_mainLayout;
    QVBoxLayout* m_navLayout;

    QPushButton* m_menuButton;
    QLabel* m_menuIconLabel;

    NavItem m_walletItem;
    NavItem m_topCryptosItem;
    NavItem m_settingsItem;
    NavItem m_signOutItem;

    QPropertyAnimation* m_widthAnimation;
    QPropertyAnimation* m_hoverFadeAnimation;
    QMetaObject::Connection m_hoverFadeFinishedConn;

    QPointer<QLabel> m_hoverLabel;

    bool m_isExpanded;
    Page m_selectedPage;

    static constexpr int COLLAPSED_WIDTH = 90;
    static constexpr int EXPANDED_WIDTH = 310;
    static constexpr int ICON_SIZE = 32;
    static constexpr int BUTTON_HEIGHT = 60;
    static constexpr int ANIMATION_DURATION_MS = 240;
    static constexpr int MIN_ANIMATION_DURATION_MS = 80;
    static constexpr qreal LABEL_SHOW_THRESHOLD = 0.15;
};
