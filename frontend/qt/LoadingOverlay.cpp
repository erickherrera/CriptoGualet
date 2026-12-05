#include "LoadingOverlay.h"
#include <QApplication>
#include <QCoreApplication>
#include <QFontMetrics>
#include <QPainterPath>
#include <QPointer>
#include <utility>

LoadingOverlay::LoadingOverlay(QWidget* parent)
    : QWidget(parent),
      m_timer(new QTimer(this)),
      m_fadeAnimation(new QPropertyAnimation(this, "overlayOpacity", this)),
      m_accentColor(168, 85, 247) {
    if (parent) {
        resize(parent->size());
        parent->installEventFilter(this);
    }

    setAttribute(Qt::WA_TransparentForMouseEvents, false);
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::WaitCursor);

    // 60fps smooth spinner rotation (~360 deg/sec)
    connect(m_timer, &QTimer::timeout, this, [this]() {
        m_angle = (m_angle + 6) % 360;
        update();
    });

    connect(m_fadeAnimation, &QPropertyAnimation::finished, this, [this]() {
        auto cb = std::move(m_fadeFinishedCallback);
        m_fadeFinishedCallback = nullptr;
        if (cb) {
            cb();
        }
    });

    hide();
}

LoadingOverlay::~LoadingOverlay() {
    removeInputBlocker();
}

void LoadingOverlay::setOverlayOpacity(qreal opacity) {
    const qreal clamped = qBound(0.0, opacity, 1.0);
    if (!qFuzzyCompare(m_overlayOpacity, clamped)) {
        m_overlayOpacity = clamped;
        update();
    }
}

void LoadingOverlay::setMessage(const QString& message) {
    if (m_message != message) {
        m_message = message;
        update();
    }
}

void LoadingOverlay::setAccentColor(const QColor& color) {
    if (color.isValid() && m_accentColor != color) {
        m_accentColor = color;
        update();
    }
}

void LoadingOverlay::runTransition(const QString& message, std::function<void()> work,
                                   std::function<void()> onFinished) {
    m_fadeAnimation->stop();
    m_fadeFinishedCallback = nullptr;

    m_transitioning = true;
    m_message = message;
    m_overlayOpacity = 0.0;

    if (parentWidget()) {
        resize(parentWidget()->size());
    }
    show();
    raise();
    setFocus(Qt::OtherFocusReason);
    installInputBlocker();

    QPointer<LoadingOverlay> self(this);
    startFade(0.0, 1.0, 90, QEasingCurve::OutCubic,
              [self, work = std::move(work), onFinished = std::move(onFinished)]() mutable {
                  if (!self) {
                      return;
                  }

                  // Execute the work (e.g. atomic theme switch) while fully covered by the overlay.
                  if (work) {
                      work();
                  }

                  // Hold briefly at peak opacity so the newly painted frame settles and the spinner
                  // visibly registers before dissolving cleanly back to the app.
                  QTimer::singleShot(
                      70, self.data(), [self, onFinished = std::move(onFinished)]() mutable {
                          if (!self) {
                              return;
                          }
                          self->startFade(1.0, 0.0, 150, QEasingCurve::InOutCubic,
                                          [self, onFinished = std::move(onFinished)]() mutable {
                                              if (!self) {
                                                  return;
                                              }
                                              self->m_transitioning = false;
                                              self->m_message.clear();
                                              self->hide();
                                              if (onFinished) {
                                                  onFinished();
                                              }
                                          });
                      });
              });
}

void LoadingOverlay::startFade(qreal startValue, qreal endValue, int durationMs,
                               QEasingCurve::Type easing, std::function<void()> onDone) {
    m_fadeAnimation->stop();
    m_fadeFinishedCallback = std::move(onDone);
    m_fadeAnimation->setDuration(durationMs);
    m_fadeAnimation->setStartValue(startValue);
    m_fadeAnimation->setEndValue(endValue);
    m_fadeAnimation->setEasingCurve(easing);
    m_fadeAnimation->start();
}

void LoadingOverlay::installInputBlocker() {
    if (!m_inputBlocked) {
        if (auto* app = QCoreApplication::instance()) {
            app->installEventFilter(this);
            m_inputBlocked = true;
        }
    }
}

void LoadingOverlay::removeInputBlocker() {
    if (m_inputBlocked) {
        if (auto* app = QCoreApplication::instance()) {
            app->removeEventFilter(this);
        }
        m_inputBlocked = false;
    }
}

void LoadingOverlay::showEvent(QShowEvent* event) {
    if (parentWidget()) {
        resize(parentWidget()->size());
    }
    if (!m_transitioning) {
        m_overlayOpacity = 1.0;
    }
    m_angle = 0;
    installInputBlocker();
    if (m_timer) {
        m_timer->start(16);  // ~60fps
    }
    QWidget::showEvent(event);
}

void LoadingOverlay::hideEvent(QHideEvent* event) {
    if (m_timer) {
        m_timer->stop();
    }
    removeInputBlocker();
    QWidget::hideEvent(event);
}

bool LoadingOverlay::eventFilter(QObject* obj, QEvent* event) {
    if (obj == parentWidget() && event->type() == QEvent::Resize) {
        if (auto* widget = qobject_cast<QWidget*>(obj)) {
            resize(widget->size());
        }
        return false;
    }

    // While visible, block all mouse, wheel, keyboard, and shortcut events targeting
    // our parent window or any of its descendants so the user cannot interact mid-load.
    if (m_inputBlocked && isVisible() && parentWidget()) {
        switch (event->type()) {
            case QEvent::MouseButtonPress:
            case QEvent::MouseButtonRelease:
            case QEvent::MouseButtonDblClick:
            case QEvent::Wheel:
            case QEvent::KeyPress:
            case QEvent::KeyRelease:
            case QEvent::Shortcut:
            case QEvent::ShortcutOverride:
            case QEvent::ContextMenu: {
                if (auto* targetWidget = qobject_cast<QWidget*>(obj)) {
                    if (targetWidget != this && !this->isAncestorOf(targetWidget) &&
                        (targetWidget == parentWidget() ||
                         parentWidget()->isAncestorOf(targetWidget))) {
                        return true;  // Consume input event
                    }
                }
                break;
            }
            default:
                break;
        }
    }

    return QWidget::eventFilter(obj, event);
}

void LoadingOverlay::paintEvent(QPaintEvent*) {
    if (m_overlayOpacity <= 0.001) {
        return;
    }

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setOpacity(m_overlayOpacity);

    // Dimmed backdrop covering the parent window
    p.fillRect(rect(), QColor(9, 9, 11, 140));

    const int cx = width() / 2;
    const int cy = height() / 2;
    const bool hasMessage = !m_message.isEmpty();

    if (hasMessage) {
        // Elevated translucent pill card for clear status feedback
        QFont font = p.font();
        font.setPointSize(10);
        font.setWeight(QFont::Medium);
        p.setFont(font);

        const QFontMetrics fm(font);
        const int textWidth = fm.horizontalAdvance(m_message);
        const int cardWidth = qMax(180, textWidth + 64);
        const int cardHeight = 112;
        const QRectF cardRect(cx - cardWidth / 2.0, cy - cardHeight / 2.0, cardWidth, cardHeight);

        QPainterPath cardPath;
        cardPath.addRoundedRect(cardRect, 14.0, 14.0);
        p.fillPath(cardPath, QColor(24, 24, 27, 238));

        QPen borderPen(QColor(255, 255, 255, 36), 1.0);
        p.setPen(borderPen);
        p.drawPath(cardPath);

        // Status label below spinner
        p.setPen(QColor(244, 244, 245, 235));
        const QRectF textRect(cardRect.left() + 16, cardRect.bottom() - 36, cardRect.width() - 32,
                              24);
        p.drawText(textRect, Qt::AlignCenter, m_message);
    }

    // Centered crisp dual-arc spinner
    p.save();
    p.translate(cx, hasMessage ? (cy - 14) : cy);

    const int r = 20;
    const QRectF arcRect(-r, -r, 2 * r, 2 * r);

    // Subtle full track ring
    QPen trackPen(QColor(255, 255, 255, 38), 3.5);
    trackPen.setCapStyle(Qt::RoundCap);
    p.setPen(trackPen);
    p.drawEllipse(arcRect);

    // Rotating accent arc + soft secondary trail
    p.rotate(m_angle);

    QColor primaryArc = m_accentColor;
    primaryArc.setAlpha(245);
    QPen primaryPen(primaryArc, 3.5);
    primaryPen.setCapStyle(Qt::RoundCap);
    p.setPen(primaryPen);
    p.drawArc(arcRect, 0, 115 * 16);

    QColor trailArc = m_accentColor.lighter(135);
    trailArc.setAlpha(130);
    QPen trailPen(trailArc, 3.5);
    trailPen.setCapStyle(Qt::RoundCap);
    p.setPen(trailPen);
    p.drawArc(arcRect, 145 * 16, 65 * 16);

    p.restore();
}
