#pragma once

#include <QTimer>
#include <QColor>
#include <QHideEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>
#include <QPropertyAnimation>
#include <QShowEvent>
#include <QString>
#include <QWidget>
#include <functional>

class LoadingOverlay : public QWidget {
    Q_OBJECT
    Q_PROPERTY(qreal overlayOpacity READ overlayOpacity WRITE setOverlayOpacity)

  public:
    explicit LoadingOverlay(QWidget* parent);
    ~LoadingOverlay() override;

    qreal overlayOpacity() const {
        return m_overlayOpacity;
    }
    void setOverlayOpacity(qreal opacity);

    void setMessage(const QString& message);
    void setAccentColor(const QColor& color);

    bool isTransitioning() const {
        return m_transitioning;
    }

    /**
     * Runs a smooth, input-blocking animated transition:
     *   1. Immediately blocks all mouse & keyboard input on parentWidget() and fades in.
     *   2. Executes `work()` at peak opacity so UI updates happen cleanly behind the overlay.
     *   3. Smoothly fades out to reveal the updated UI, then releases input and calls `onFinished`.
     */
    void runTransition(const QString& message, std::function<void()> work,
                       std::function<void()> onFinished = nullptr);

  protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* obj, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

  private:
    void installInputBlocker();
    void removeInputBlocker();
    void startFade(qreal startValue, qreal endValue, int durationMs, QEasingCurve::Type easing,
                   std::function<void()> onDone);

    QTimer* m_timer;
    QPropertyAnimation* m_fadeAnimation;
    QString m_message;
    QColor m_accentColor;
    qreal m_overlayOpacity = 1.0;
    int m_angle = 0;
    bool m_inputBlocked = false;
    bool m_transitioning = false;
    std::function<void()> m_fadeFinishedCallback;
};
