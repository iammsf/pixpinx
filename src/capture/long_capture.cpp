#include "capture/long_capture.h"
#include <QDebug>

#include <QCursor>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QRegion>
#include <QScreen>
#include <QScrollBar>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>

#include "core/clipboard.h"
#include "x11/x11_helper.h"
#include "core/platform.h"

#ifdef FANPIN_USE_LAYERSHELLQT
#include <LayerShellQt/Window>
#endif

namespace fanpin {

namespace {
constexpr double kAutoScrollCursorDeadzonePx = 12.0;

QScreen* targetScreenForRegion(const QRect& region) {
    QScreen* scr = QGuiApplication::screenAt(region.center());
    if (!scr) scr = QGuiApplication::primaryScreen();
    return scr;
}

QRect targetScreenGeometry(const QRect& region) {
    if (QScreen* scr = targetScreenForRegion(region)) {
        return scr->geometry();
    }
    return getVirtualDesktopGeometry();
}

void applyWaylandOverlayLayer(QWidget* w, QScreen* scr, bool acceptKeyboard, const QString& scope) {
#ifdef FANPIN_USE_LAYERSHELLQT
    if (!w || !isWaylandRuntime()) return;
    w->winId();
    if (QWindow* win = w->windowHandle()) {
        if (scr) win->setScreen(scr);
        if (auto* lsw = LayerShellQt::Window::get(win)) {
            lsw->setLayer(LayerShellQt::Window::LayerOverlay);
            lsw->setAnchors(LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorTop) |
                            LayerShellQt::Window::AnchorBottom |
                            LayerShellQt::Window::AnchorLeft |
                            LayerShellQt::Window::AnchorRight);
            lsw->setExclusiveZone(-1);
            lsw->setKeyboardInteractivity(acceptKeyboard
                ? LayerShellQt::Window::KeyboardInteractivityOnDemand
                : LayerShellQt::Window::KeyboardInteractivityNone);
            lsw->setScope(scope);
            lsw->setScreenConfiguration(LayerShellQt::Window::ScreenFromQWindow);
        }
    }
#else
    Q_UNUSED(w);
    Q_UNUSED(scr);
    Q_UNUSED(acceptKeyboard);
    Q_UNUSED(scope);
#endif
}
} // namespace

LongCaptureBorderFrame::LongCaptureBorderFrame(const QRect& region, const ThemeTokens& theme)
    : QWidget(nullptr), region_(region), theme_(theme) {
    // On Wayland, drop Qt::Tool so KWin doesn't hide/lower the dashed border when the user
    // clicks inside region_ to focus the underlying scrollable app (e.g. Chrome).
    Qt::WindowFlags flags = isWaylandRuntime()
        ? (Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint |
           Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus)
        : (Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
           Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus |
           Qt::BypassWindowManagerHint);
    setWindowFlags(flags);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    if (isWaylandRuntime()) {
        // Anchor to the single screen containing region_.center() (not virtual desktop spanning)
        // because KWin Wayland binds showFullScreen() to one output on multi-monitor setups.
        // Mask is applied after show()/resizeEvent() so KWin receives the input region on a realized surface.
        if (QScreen* scr = targetScreenForRegion(region_)) {
            setScreen(scr);
        }
        setGeometry(targetScreenGeometry(region_));
        applyWaylandOverlayLayer(this, targetScreenForRegion(region_), false, QStringLiteral("fanpin-long-border"));
    } else {
        setGeometry(region_.adjusted(-5, -5, 5, 5));
    }
}

void LongCaptureBorderFrame::updateBorderMask() {
    if (!isWaylandRuntime()) return;
    const QRect local = region_.translated(-geometry().topLeft()).adjusted(-5, -5, 5, 5);
    constexpr int kStrip = 3;
    QRegion r;
    r += QRect(local.left(), local.top(), local.width(), kStrip);
    r += QRect(local.left(), local.bottom() - kStrip + 1, local.width(), kStrip);
    r += QRect(local.left(), local.top(), kStrip, local.height());
    r += QRect(local.right() - kStrip + 1, local.top(), kStrip, local.height());
    setMask(r.intersected(rect()));
}

void LongCaptureBorderFrame::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateBorderMask();
}

void LongCaptureBorderFrame::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    updateBorderMask();
}

void LongCaptureBorderFrame::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setPen(QPen(QColor(theme_.accent), 2, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    if (isWaylandRuntime()) {
        // Draw strictly >= 3px outside region_ so dashed strokes never bleed into KWin ScreenShot2 pixels at 1.3x scale
        const QRect local = region_.translated(-geometry().topLeft()).adjusted(-4, -4, 4, 4);
        p.drawRect(local);
    } else {
        p.drawRect(1, 1, width() - 3, height() - 3);
    }
    p.end();
}

ScrollFocusTarget::ScrollFocusTarget(const QRect& bounds, const ThemeTokens& theme)
    : QWidget(nullptr), bounds_(bounds), theme_(theme) {
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFixedSize(40, 40);
    setCursor(Qt::OpenHandCursor);
    setToolTip("拖动此焦点图标到需要自动滚动的内容区域（XComposite 分层抓图，不会入镜）");
    QPoint c = bounds_.center();
    move(c.x() - width() / 2, c.y() - height() / 2);
}

QPoint ScrollFocusTarget::targetGlobalPos() const {
    return QPoint(x() + width() / 2, y() + height() / 2);
}

void ScrollFocusTarget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    QColor accent(theme_.accent);
    QColor bg(theme_.bgSurface);
    bg.setAlpha(218);

    p.setPen(QPen(accent, 2.2));
    p.setBrush(bg);
    p.drawEllipse(QRectF(3.0, 3.0, width() - 6.0, height() - 6.0));

    const qreal cx = width() / 2.0;
    const qreal cy = height() / 2.0;
    p.setPen(QPen(accent, 1.8, Qt::SolidLine, Qt::RoundCap));
    p.drawLine(QPointF(cx, 6.0), QPointF(cx, 11.5));
    p.drawLine(QPointF(cx, height() - 11.5), QPointF(cx, height() - 6.0));
    p.drawLine(QPointF(6.0, cy), QPointF(11.5, cy));
    p.drawLine(QPointF(width() - 11.5, cy), QPointF(width() - 6.0, cy));

    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawEllipse(QPointF(cx, cy), 3.2, 3.2);
    p.end();
}

void ScrollFocusTarget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void ScrollFocusTarget::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_) {
        QPoint next = event->globalPosition().toPoint() - dragOffset_;
        int minX = bounds_.left() + 4;
        int maxX = std::max(minX, bounds_.right() - width() - 4);
        int minY = bounds_.top() + 4;
        int maxY = std::max(minY, bounds_.bottom() - height() - 4);
        move(std::clamp(next.x(), minX, maxX), std::clamp(next.y(), minY, maxY));
        event->accept();
        return;
    }
    QWidget::mouseMoveEvent(event);
}

void ScrollFocusTarget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && dragging_) {
        dragging_ = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    QWidget::mouseReleaseEvent(event);
}

LongCaptureSession::LongCaptureSession(const QRect& region,
                                       const AppConfig& config,
                                       const ThemeTokens& theme,
                                       bool vertical,
                                       QWidget* parent)
    : QFrame(parent),
      region_(region),
      config_(config),
      theme_(theme),
      stitcher_(vertical) {
    if (isWaylandRuntime() && !parent) {
        // KWin Wayland ignores move() on top-level QWidgets and drops them inside region_,
        // causing recursive hall-of-mirrors self-capture. Host the panel inside a transparent
        // showFullScreen() container anchored to the single screen containing region_.center()
        // and masked strictly to the panel's own geometry after show()/resizeEvent().
        // On Wayland, drop Qt::Tool so KWin doesn't hide/lower the control panel when the user
        // clicks inside region_ to focus the underlying scrollable app (e.g. Chrome).
        waylandHost_ = new QWidget(nullptr);
        waylandHost_->setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
        waylandHost_->setAttribute(Qt::WA_TranslucentBackground, true);
        waylandHost_->setAttribute(Qt::WA_ShowWithoutActivating, true);
        waylandHost_->setAttribute(Qt::WA_DeleteOnClose, true);
        if (QScreen* scr = targetScreenForRegion(region)) {
            waylandHost_->setScreen(scr);
        }
        waylandHost_->setGeometry(targetScreenGeometry(region));
        applyWaylandOverlayLayer(waylandHost_, targetScreenForRegion(region), true, QStringLiteral("fanpin-long-panel"));
        setParent(waylandHost_);
    } else {
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
        setAttribute(Qt::WA_DeleteOnClose, true);
    }
    setObjectName("LongCapturePanel");
    setStyleSheet(QString(R"(
        QFrame#LongCapturePanel {
            background-color: %1;
            border: 1px solid %2;
            border-radius: 11px;
        }
    )")
                      .arg(theme.bgSurface, theme.borderStrong));

    border_ = new LongCaptureBorderFrame(region, theme);
    if (isWaylandRuntime()) {
#ifdef FANPIN_USE_LAYERSHELLQT
        border_->show();
#else
        border_->showFullScreen();
#endif
    } else {
        border_->show();
    }

    // On X11, XComposite excludes FanPin windows natively so ScrollFocusTarget never leaks into frames.
    // On Wayland, QCursor::setPos is forbidden and silent captures include overlapping FanPin widgets,
    // so keep ScrollFocusTarget hidden on Wayland to avoid polluting stitches with a center reticle.
    focusTarget_ = new ScrollFocusTarget(region, theme);
    if (!isWaylandRuntime()) {
        focusTarget_->show();
    }

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    setFixedWidth(284);
    statusLbl_ = new QLabel(
        isWaylandRuntime()
            ? (isWaylandScrollAvailable()
                   ? "鼠标停留在蓝框内，手动慢滚或按 A 自动滚动"
                   : "鼠标停留在蓝框内手动慢滚 (未检测到 ydotoold)")
            : "拖动靶心对准滚动区，手动慢滚或按 A 自动滚动",
        this);
    statusLbl_->setWordWrap(true);
    statusLbl_->setStyleSheet(QString("color: %1; font-size: 12px;").arg(theme.textSecondary));
    root->addWidget(statusLbl_);

    scrollArea_ = new QScrollArea(this);
    scrollArea_->setWidgetResizable(true);
    scrollArea_->setFixedSize(260, 380);
    scrollArea_->setStyleSheet(QString("background-color: %1; border: 1px solid %2; border-radius: 7px;")
                                   .arg(theme.bgInput, theme.border));
    previewLbl_ = new QLabel(scrollArea_);
    previewLbl_->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
    scrollArea_->setWidget(previewLbl_);
    root->addWidget(scrollArea_);

    auto* bar = new QHBoxLayout();
    bar->setSpacing(3);

    btnAuto_ = new IconToolButton("auto_scroll", "自动滚动 (A，按靶心位置滚动；挪动鼠标或按 Esc 立即停止)", theme, true, {}, 30, 16, this);
    connect(btnAuto_, &QToolButton::clicked, this, [this](bool on) {
        if (on) {
            if (isWaylandRuntime() && !isWaylandScrollAvailable()) {
                btnAuto_->blockSignals(true);
                btnAuto_->setChecked(false);
                btnAuto_->blockSignals(false);
                const QString msg = "Wayland 自动滚动需要运行中的 ydotoold 服务，请手动慢滚";
                statusLbl_->setText(msg);
                UnifiedToast::showMessage(msg, theme_, "warning", 3000);
                return;
            }
            consecutiveFailures_ = 0;
            consecutiveStatic_ = 0;
            autoStepCount_ = 0;
            lastAutoScrollOk_ = false;
            lastAutoScrollDelta_ = 0;
            const bool immediate = autoStartImmediate_;
            autoStartImmediate_ = false;
            autoCursorBaselineReady_ = false;
            autoButtonsReleased_ = false;
            pollTimer_->stop();
            // Hide focus target only while auto-scrolling so wheel events hit the underlying pane directly
            if (focusTarget_) focusTarget_->hide();

            // Place cursor ONCE at the user-positioned focus target on X11.
            // On Wayland, QCursor::setPos() is forbidden and QCursor::pos() freezes over other apps,
            // so NEVER poll QCursor::pos() to wait for entry into region_ or abort auto-scroll.
            // Clicking the Auto button gives a 1.5s countdown to move the pointer into region_;
            // pressing keyboard A starts immediately (0s wait).
            autoScrolling_ = true;
            if (isWaylandRuntime()) {
                const int delayMs = immediate ? 0 : 1500;
                statusLbl_->setText(
                    immediate
                        ? "自动滚动中… (Esc 停止)"
                        : "1.5s 后开始滚动，移入蓝框");
                qInfo().noquote() << QString("[scroll] auto-scroll started wayland=yes immediate=%1 delay_ms=%2 vertical=%3 region=%4x%5+%6+%7 placed_outside=%8 panel_hidden=%9")
                                         .arg(immediate ? "yes" : "no")
                                         .arg(delayMs)
                                         .arg(stitcher_.isVertical() ? "yes" : "no")
                                         .arg(region_.width()).arg(region_.height())
                                         .arg(region_.x()).arg(region_.y())
                                         .arg(placedOutside_ ? "yes" : "no")
                                         .arg(!placedOutside_ ? "yes" : "no");
                QTimer::singleShot(delayMs, this, [this]() {
                    if (!capturing_ || !autoScrolling_) return;
                    if (!placedOutside_) {
                        hidePanel();
                    }
                    if (stitcher_.frameCount() <= 1) {
                        QImage cleanFrame = captureSettledWaylandFrame(4, 80);
                        if (!cleanFrame.isNull()) {
                            const uint64_t newHash = LongScreenshotStitcher::frameHash(cleanFrame);
                            stitcher_.reset();
                            auto [ok, msg] = stitcher_.appendFrame(cleanFrame);
                            seedFrameHash_ = newHash;
                            lastIdleHash_ = newHash;
                            idleHashStableCount_ = 0;
                            if (ok) refreshPreview();
                            qInfo().noquote() << QString("[scroll] re-seeded frame=1 before step 1 hash=%1 ok=%2 msg='%3' frame_count=%4")
                                                     .arg(QString::number(newHash, 16))
                                                     .arg(ok ? "yes" : "no").arg(msg).arg(stitcher_.frameCount());
                        }
                    }
                    statusLbl_->setText("自动滚动中… (Esc 停止)");
                    autoWatchTimer_->start();
                    scheduleNextAutoStep();
                });
                return;
            }

            QPoint target = focusTarget_ ? focusTarget_->targetGlobalPos() : region_.center();
            QCursor::setPos(target);
            statusLbl_->setText("自动滚动中...（挪动鼠标或按 Esc 立即停止）");
            qInfo().noquote() << QString("[scroll] auto-scroll started wayland=no vertical=%1 region=%2x%3+%4+%5")
                                     .arg(stitcher_.isVertical() ? "yes" : "no")
                                     .arg(region_.width()).arg(region_.height())
                                     .arg(region_.x()).arg(region_.y());

            QTimer::singleShot(120, this, [this]() {
                if (!capturing_ || !autoScrolling_) return;
                if (QGuiApplication::mouseButtons() == Qt::NoButton) {
                    autoButtonsReleased_ = true;
                }
                lastAutoCursorPos_ = QCursor::pos();
                autoCursorBaselineReady_ = true;
                autoWatchTimer_->start();
                scheduleNextAutoStep();
            });
        } else {
            stopAutoScroll("已暂停自动滚动");
        }
    });
    bar->addWidget(btnAuto_);

    auto* btnTop = new IconToolButton("crop_top", "裁剪当前之前 (J)", theme, false, {}, 30, 16, this);
    connect(btnTop, &QToolButton::clicked, this, [this]() {
        if (stitcher_.cropBeforeCurrent()) { refreshPreview(); statusLbl_->setText("已裁剪前半部分"); }
    });
    bar->addWidget(btnTop);

    auto* btnBot = new IconToolButton("crop_bottom", "裁剪当前之后 (K)", theme, false, {}, 30, 16, this);
    connect(btnBot, &QToolButton::clicked, this, [this]() {
        if (stitcher_.cropAfterCurrent()) { refreshPreview(); statusLbl_->setText("已裁剪后半部分"); }
    });
    bar->addWidget(btnBot);

    bar->addStretch(1);

    auto* btnOcr = new IconToolButton("ocr", "文字识别", theme, false, {}, 30, 16, this);
    connect(btnOcr, &QToolButton::clicked, this, [this]() {
        stopAutoScroll({});
        if (!stitcher_.resultImage().isNull()) emit finishedOcr(stitcher_.resultImage());
        close();
    });
    bar->addWidget(btnOcr);

    auto* btnPin = new IconToolButton("pin", "贴图 (Ctrl+T)", theme, false, theme.accent, 30, 16, this);
    connect(btnPin, &QToolButton::clicked, this, [this]() {
        stopAutoScroll({});
        if (!stitcher_.resultImage().isNull()) emit finishedPin(stitcher_.resultImage());
        close();
    });
    bar->addWidget(btnPin);

    auto* btnSave = new IconToolButton("save", "保存 (Ctrl+S)", theme, false, {}, 30, 16, this);
    connect(btnSave, &QToolButton::clicked, this, &LongCaptureSession::finishSave);
    bar->addWidget(btnSave);

    auto* btnCopy = new IconToolButton("check", "复制并完成 (Enter)", theme, false, theme.success, 30, 17, this);
    connect(btnCopy, &QToolButton::clicked, this, &LongCaptureSession::finishCopy);
    bar->addWidget(btnCopy);

    auto* btnClose = new IconToolButton("close", "取消 (Esc)", theme, false, {}, 30, 15, this);
    connect(btnClose, &QToolButton::clicked, this, &QWidget::close);
    bar->addWidget(btnClose);

    root->addLayout(bar);
    adjustSize();
    placedOutside_ = placeStrictlyOutside(region);
    if (!placedOutside_) {
        scrollArea_->hide();
        adjustSize();
        placedOutside_ = placeStrictlyOutside(region);
        if (!placedOutside_) {
            // Near-fullscreen region: no margin outside — dock to top-right visually only when idle,
            // and never bake it into ScreenShot2 frames while auto-scrolling.
            QScreen* scr = QGuiApplication::screenAt(region.center());
            if (!scr) scr = QGuiApplication::primaryScreen();
            QRect avail = scr ? scr->availableGeometry() : getVirtualDesktopGeometry();
            const QPoint hostOrigin = waylandHost_ ? waylandHost_->geometry().topLeft() : QPoint(0, 0);
            move(std::max(avail.left() + 14, avail.right() - width() - 14) - hostOrigin.x(),
                 avail.top() + 14 - hostOrigin.y());
        }
    }
    // Defer setMask() until showEvent()/resizeEvent() once the surface is realized.

    pollTimer_ = new QTimer(this);
    // On Wayland, keep manual poll cadence responsive (250ms) so fast wheel bursts
    // retain plenty of overlap; idle backoff stretches to 750ms/1500ms when stationary.
    pollTimer_->setInterval((isWaylandRuntime() || isWaylandSession()) ? 250 : 180);
    connect(pollTimer_, &QTimer::timeout, this, &LongCaptureSession::onTick);

    autoWatchTimer_ = new QTimer(this);
    autoWatchTimer_->setInterval(30);
    connect(autoWatchTimer_, &QTimer::timeout, this, &LongCaptureSession::onAutoWatchTick);

    // On Wayland, wait 350ms after ScreenshotOverlay closes and settle-poll for two matching
    // frame hashes so we never lock a mid-transition frame as frame=1.
    const int initialCaptureDelayMs = isWaylandRuntime() ? 350 : 120;
    QTimer::singleShot(initialCaptureDelayMs, this, [this]() {
        if (!capturing_) return;
        grabAndStitch();
        if (!autoScrolling_) pollTimer_->start();
    });
}

void LongCaptureSession::syncHostMask() {
    if (!waylandHost_) return;
    if (isVisible() && waylandHost_->isVisible()) {
        waylandHost_->setMask(QRegion(geometry()));
    }
}

void LongCaptureSession::resizeEvent(QResizeEvent* event) {
    QFrame::resizeEvent(event);
    syncHostMask();
}

void LongCaptureSession::showEvent(QShowEvent* event) {
    QFrame::showEvent(event);
    syncHostMask();
}

void LongCaptureSession::showPanel() {
    if (waylandHost_) {
        show();
#ifdef FANPIN_USE_LAYERSHELLQT
        waylandHost_->show();
#else
        waylandHost_->showFullScreen();
#endif
        waylandHost_->raise();
        syncHostMask();
    } else {
        show();
        raise();
    }
}

void LongCaptureSession::hidePanel() {
    if (waylandHost_) {
        waylandHost_->hide();
    } else {
        hide();
    }
}

LongCaptureSession::~LongCaptureSession() {
    if (focusTarget_) {
        focusTarget_->close();
        delete focusTarget_;
        focusTarget_ = nullptr;
    }
    if (border_) {
        border_->close();
        delete border_;
        border_ = nullptr;
    }
    if (waylandHost_) {
        QWidget* h = waylandHost_;
        waylandHost_ = nullptr;
        h->hide();
        h->deleteLater();
    }
}

void LongCaptureSession::stopAutoScroll(const QString& reason) {
    const bool wasAuto = autoScrolling_;
    autoScrolling_ = false;
    autoStartImmediate_ = false;
    autoCursorBaselineReady_ = false;
    autoButtonsReleased_ = false;
    consecutiveFailures_ = 0;
    consecutiveStatic_ = 0;
    if (autoWatchTimer_) autoWatchTimer_->stop();
    if (btnAuto_ && btnAuto_->isChecked()) {
        btnAuto_->blockSignals(true);
        btnAuto_->setChecked(false);
        btnAuto_->blockSignals(false);
    }
    if (capturing_ && isWaylandRuntime() && (waylandHost_ ? !waylandHost_->isVisible() : !isVisible())) {
        showPanel();
        refreshPreview();
    }
    if (capturing_ && focusTarget_ && !isWaylandRuntime()) {
        focusTarget_->show();
    }
    if (!reason.isEmpty() && statusLbl_) {
        statusLbl_->setText(reason);
    }
    if (wasAuto && !reason.isEmpty()) {
        qInfo().noquote() << QString("[scroll] auto-scroll stopped steps=%1 frames=%2 reason='%3'")
                                 .arg(autoStepCount_)
                                 .arg(stitcher_.frameCount())
                                 .arg(reason);
    }
    if (capturing_ && pollTimer_ && !pollTimer_->isActive()) {
        pollTimer_->start();
    }
}

bool LongCaptureSession::hasAutoScrollCursorMoved(const QPoint& cur) {
    // On Wayland, QCursor::pos() freezes once the pointer leaves FanPin surfaces, so
    // pointer-based auto-stop is disabled (use Esc, Auto button toggle, static frames, or max steps).
    if (isWaylandRuntime()) {
        return false;
    }
    if (!autoCursorBaselineReady_) {
        lastAutoCursorPos_ = cur;
        autoCursorBaselineReady_ = true;
        return false;
    }
    const double dx = static_cast<double>(cur.x() - lastAutoCursorPos_.x());
    const double dy = static_cast<double>(cur.y() - lastAutoCursorPos_.y());
    if (std::hypot(dx, dy) > kAutoScrollCursorDeadzonePx) {
        return true;
    }
    if (!region_.contains(cur)) {
        return true;
    }
    return false;
}

void LongCaptureSession::onAutoWatchTick() {
    if (!capturing_ || !autoScrolling_) {
        autoWatchTimer_->stop();
        return;
    }
    if (isX11EscapePressed()) {
        stopAutoScroll("已按 Esc 停止自动滚动");
        return;
    }
    if (isWaylandRuntime()) {
        return;
    }
    if (!autoButtonsReleased_) {
        if (QGuiApplication::mouseButtons() == Qt::NoButton) {
            autoButtonsReleased_ = true;
        }
    } else if (QGuiApplication::mouseButtons() != Qt::NoButton) {
        stopAutoScroll("检测到鼠标操作，已立即停止自动滚动");
        return;
    }
    if (hasAutoScrollCursorMoved(QCursor::pos())) {
        stopAutoScroll("检测到鼠标移动，已立即停止自动滚动");
    }
}

void LongCaptureSession::scheduleNextAutoStep() {
    if (!capturing_ || !autoScrolling_) return;

    if (!isWaylandRuntime()) {
        const QPoint cur = QCursor::pos();
        if (autoStepCount_ == 0) {
            lastAutoCursorPos_ = cur;
            autoCursorBaselineReady_ = true;
        } else if (hasAutoScrollCursorMoved(cur)) {
            stopAutoScroll("检测到鼠标移动，已立即停止自动滚动");
            return;
        }
    }

    // On Wayland/Chrome, each evdev wheel notch scrolls ~100px logical. Keep step small relative
    // to region_.height() so consecutive frames always retain ~70-85% overlap for reliable NCC.
    const int steps = isWaylandRuntime()
        ? std::clamp(region_.height() / 360, 1, 2)
        : std::clamp(config_.capture.longScrollSteps, 1, 2);
    ++autoStepCount_;
    lastAutoScrollDelta_ = -steps;
    lastAutoScrollOk_ = sendX11Scroll(stitcher_.isVertical(), steps);
    if (!lastAutoScrollOk_) {
        stopAutoScroll("无法发送滚轮事件，请检查 ydotool 或手动慢滚");
        return;
    }
    if (isWaylandRuntime() && autoStepCount_ >= 80) {
        stopAutoScroll(QString("已达到自动滚动上限，共拼接 %1 帧").arg(stitcher_.frameCount()));
        return;
    }
    QTimer::singleShot(isWaylandRuntime() ? 260 : 240, this, &LongCaptureSession::grabAndStitch);
}

bool LongCaptureSession::placeStrictlyOutside(const QRect& reg) {
    QScreen* scr = QGuiApplication::screenAt(reg.center());
    if (!scr) scr = QGuiApplication::primaryScreen();
    QRect avail = scr ? scr->availableGeometry() : getVirtualDesktopGeometry();
    const QPoint hostOrigin = waylandHost_ ? waylandHost_->geometry().topLeft() : QPoint(0, 0);

    const QSize hint = sizeHint();
    const int pw = std::max(width(), hint.width());
    const int ph = std::max(height(), hint.height());
    constexpr int gap = 14;
    constexpr int pad = 8;

    auto tryPlace = [&](const QRect& cand) -> bool {
        if (avail.contains(cand) && !cand.intersects(reg)) {
            move(cand.topLeft() - hostOrigin);
            return true;
        }
        return false;
    };

    const int clampedY = std::clamp(reg.top(), avail.top() + pad, std::max(avail.top() + pad, avail.bottom() - ph - pad));
    const QRect right(reg.right() + gap, clampedY, pw, ph);
    const QRect left(reg.left() - pw - gap, clampedY, pw, ph);

    // Prefer whichever horizontal side has MORE room so the panel never squeezes/clips near an edge
    const int rightRoom = avail.right() - reg.right() - gap;
    const int leftRoom = reg.left() - avail.left() - gap;
    if (leftRoom > rightRoom) {
        if (tryPlace(left)) return true;
        if (tryPlace(right)) return true;
    } else {
        if (tryPlace(right)) return true;
        if (tryPlace(left)) return true;
    }

    const int clampedX = std::clamp(reg.left(), avail.left() + pad, std::max(avail.left() + pad, avail.right() - pw - pad));
    const QRect below(clampedX, reg.bottom() + gap, pw, ph);
    if (tryPlace(below)) return true;

    const QRect above(clampedX, reg.top() - ph - gap, pw, ph);
    if (tryPlace(above)) return true;

    return false;
}

void LongCaptureSession::onTick() {
    if (!capturing_ || autoScrolling_) return;
    grabAndStitch();
}

QImage LongCaptureSession::captureSettledWaylandFrame(int maxExtraSamples, int intervalMs) {
    QImage frame = captureScreenRegionExcludingSelf(region_);
    if (!isWaylandRuntime() || frame.isNull()) {
        return frame;
    }
    uint64_t prevHash = LongScreenshotStitcher::frameHash(frame);
    for (int attempt = 0; attempt < maxExtraSamples && capturing_; ++attempt) {
        QEventLoop waitLoop;
        QTimer::singleShot(intervalMs, &waitLoop, &QEventLoop::quit);
        waitLoop.exec();
        if (!capturing_) break;
        QImage nextFrame = captureScreenRegionExcludingSelf(region_);
        if (nextFrame.isNull()) break;
        const uint64_t nextHash = LongScreenshotStitcher::frameHash(nextFrame);
        frame = nextFrame;
        if (nextHash == prevHash) {
            qInfo().noquote() << QString("[scroll] settled after %1 extra sample(s) hash=%2")
                                     .arg(attempt + 1)
                                     .arg(QString::number(nextHash, 16));
            break;
        }
        prevHash = nextHash;
    }
    return frame;
}

void LongCaptureSession::grabAndStitch() {
    if (!capturing_ || grabInFlight_) return;

    grabInFlight_ = true;
    // Never hide/show the border frame or floating toolbar on every poll tick on Wayland:
    // doing so triggers compositor fade/flash animations and strobes the screen.
    // On X11, XComposite skips all FanPin windows natively with zero flicker.
    // On Wayland, KWin ScreenShot2 (when authorized) captures silently with zero portal flash.
    QImage frame;
    if (isWaylandRuntime() && stitcher_.frameCount() == 0) {
        // Initial frame=1 settle poll (~400ms cap) so we never lock a closing-overlay transition frame.
        frame = captureSettledWaylandFrame(4, 90);
    } else if (isWaylandRuntime() && autoScrolling_) {
        // Wait for Chrome smooth-scroll animation to settle: poll up to 3 samples (~70ms apart)
        // until 2 consecutive frame hashes match (capped ~210ms extra on top of 260ms initial delay).
        frame = captureSettledWaylandFrame(3, 70);
    } else {
        frame = captureScreenRegionExcludingSelf(region_);
    }
    grabInFlight_ = false;
    processCapturedFrame(frame);
}

void LongCaptureSession::processCapturedFrame(const QImage& frame) {
    if (!capturing_) return;

    const bool onWayland = isWaylandRuntime() || isWaylandSession();
    const uint64_t frameH = onWayland ? LongScreenshotStitcher::frameHash(frame) : 0;
    auto [ok, msg] = stitcher_.appendFrame(frame);
    if (autoScrolling_) {
        qInfo().noquote() << QString("[scroll] step=%1 scroll_ok=%2 delta=%3 stitch_result='%4' unchanged_count=%5 frame_count=%6")
                                 .arg(autoStepCount_)
                                 .arg(lastAutoScrollOk_ ? "yes" : "no")
                                 .arg(lastAutoScrollDelta_)
                                 .arg(msg)
                                 .arg(msg == "画面未变化" ? consecutiveStatic_ + 1 : 0)
                                 .arg(stitcher_.frameCount());
    }
    if (ok) {
        consecutiveFailures_ = 0;
        consecutiveStatic_ = 0;
        waylandIdleStatic_ = 0;
        if (onWayland) {
            seedFrameHash_ = frameH;
            lastIdleHash_ = frameH;
            idleHashStableCount_ = 0;
        }
        if (onWayland && pollTimer_ && pollTimer_->interval() != 250) {
            pollTimer_->setInterval(250);
        }
        statusLbl_->setText(msg);
        refreshPreview();
    } else if (msg == "已在当前长图范围内") {
        consecutiveFailures_ = 0;
        waylandIdleStatic_ = 0;
        if (onWayland && pollTimer_ && pollTimer_->interval() != 250) {
            pollTimer_->setInterval(250);
        }
        statusLbl_->setText(msg);
    } else if (msg == "画面未变化") {
        if (onWayland) {
            lastIdleHash_ = frameH;
            idleHashStableCount_ = 0;
        }
        if (autoScrolling_) {
            ++consecutiveStatic_;
            if (consecutiveStatic_ >= 3) {
                if (stitcher_.frameCount() <= 1 && onWayland) {
                    stopAutoScroll("画面未变化：请将鼠标指针停在蓝框滚动区内再按 A 自动滚动");
                } else {
                    stopAutoScroll(QString("已滚动到底部，共拼接 %1 帧").arg(stitcher_.frameCount()));
                }
                return;
            }
        } else if (onWayland && pollTimer_) {
            // Back off idle Wayland polling so we don't spam screenshot D-Bus calls when stationary
            ++waylandIdleStatic_;
            if (waylandIdleStatic_ >= 8 && pollTimer_->interval() < 1500) {
                pollTimer_->setInterval(1500);
            } else if (waylandIdleStatic_ >= 4 && pollTimer_->interval() < 750) {
                pollTimer_->setInterval(750);
            }
        }
    } else if (msg.startsWith("匹配度不足")) {
        if (onWayland && !autoScrolling_ && stitcher_.frameCount() == 1 && frameH != 0 && frameH != seedFrameHash_) {
            if (frameH == lastIdleHash_) {
                ++idleHashStableCount_;
            } else {
                lastIdleHash_ = frameH;
                idleHashStableCount_ = 1;
            }
            if (idleHashStableCount_ >= 2) {
                stitcher_.reset();
                auto [rok, rmsg] = stitcher_.appendFrame(frame);
                seedFrameHash_ = frameH;
                lastIdleHash_ = frameH;
                idleHashStableCount_ = 0;
                waylandIdleStatic_ = 0;
                if (rok) {
                    statusLbl_->setText("已重新锁定基准帧，请开始滚动");
                    refreshPreview();
                }
                qInfo().noquote() << QString("[scroll] re-seeded stale frame=1 (stationary hash=%1) ok=%2 msg='%3'")
                                         .arg(QString::number(frameH, 16))
                                         .arg(rok ? "yes" : "no").arg(rmsg);
                return;
            }
        }
        ++consecutiveFailures_;
        if (autoScrolling_) {
            statusLbl_->setText(msg);
            const int maxFail = onWayland ? 6 : 3;
            if (consecutiveFailures_ >= maxFail) {
                stopAutoScroll("连续匹配失败，已自动停止，请手动慢滚或点完成");
                return;
            }
        } else if (consecutiveFailures_ >= 3) {
            // Avoid flashing failure messages during brief mid-scroll blurs on manual Wayland polling
            statusLbl_->setText(msg);
        } else {
            statusLbl_->setText("等待滚动稳定...");
        }
    }

    if (autoScrolling_ && capturing_) {
        QTimer::singleShot(140, this, &LongCaptureSession::scheduleNextAutoStep);
    }
}

void LongCaptureSession::refreshPreview() {
    if (!scrollArea_->isVisible()) return;
    QImage img = stitcher_.resultImage();
    if (img.isNull()) return;
    previewLbl_->setPixmap(QPixmap::fromImage(img).scaledToWidth(242, Qt::SmoothTransformation));
    if (auto* sb = scrollArea_->verticalScrollBar()) sb->setValue(sb->maximum());
}

void LongCaptureSession::finishCopy() {
    stopAutoScroll({});
    QImage img = stitcher_.resultImage();
    if (!img.isNull()) {
        copyImageToClipboard(img);
        UnifiedToast::showMessage("长截图已复制到剪贴板", theme_, "success");
    }
    close();
}

void LongCaptureSession::finishSave() {
    capturing_ = false;
    stopAutoScroll({});
    QImage img = stitcher_.resultImage();
    if (!img.isNull()) {
        QDir().mkpath(config_.capture.saveDir);
        QString defPath = config_.capture.saveDir + "/FanPin_Long_" +
                          QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss") + ".png";
        QString path = QFileDialog::getSaveFileName(this, "保存长截图", defPath, "PNG (*.png);;JPEG (*.jpg)");
        if (!path.isEmpty()) {
            img.save(path);
            UnifiedToast::showMessage("长截图已保存至 " + QFileInfo(path).fileName(), theme_, "success");
        }
    }
    close();
}

void LongCaptureSession::keyPressEvent(QKeyEvent* event) {
    int k = event->key();
    auto mods = event->modifiers();
    if (k == Qt::Key_Escape) close();
    else if (k == Qt::Key_Return || k == Qt::Key_Enter) finishCopy();
    else if (k == Qt::Key_Space) {
        waylandIdleStatic_ = 0;
        if (pollTimer_ && (isWaylandRuntime() || isWaylandSession())) pollTimer_->setInterval(250);
        grabAndStitch();
    }
    else if (k == Qt::Key_A) {
        autoStartImmediate_ = true;
        btnAuto_->click();
    }
    else if (k == Qt::Key_J) { if (stitcher_.cropBeforeCurrent()) refreshPreview(); }
    else if (k == Qt::Key_K) { if (stitcher_.cropAfterCurrent()) refreshPreview(); }
    else if (k == Qt::Key_T && mods.testFlag(Qt::ControlModifier)) {
        stopAutoScroll({});
        if (!stitcher_.resultImage().isNull()) emit finishedPin(stitcher_.resultImage());
        close();
    } else if (k == Qt::Key_S && mods.testFlag(Qt::ControlModifier)) {
        finishSave();
    } else {
        QFrame::keyPressEvent(event);
    }
}

void LongCaptureSession::closeEvent(QCloseEvent* event) {
    capturing_ = false;
    autoScrolling_ = false;
    if (pollTimer_) pollTimer_->stop();
    if (autoWatchTimer_) autoWatchTimer_->stop();
    if (focusTarget_) focusTarget_->close();
    if (border_) border_->close();
    if (waylandHost_) {
        waylandHost_->hide();
        waylandHost_->deleteLater();
        waylandHost_ = nullptr;
    }
    emit sessionClosed();
    QFrame::closeEvent(event);
}

} // namespace fanpin
