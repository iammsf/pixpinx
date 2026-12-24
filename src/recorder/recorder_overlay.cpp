#include "recorder/recorder_overlay.h"

#include <QFileInfo>
#include <atomic>
#include <memory>
#include <QDebug>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QRegion>
#include <QScreen>
#include <algorithm>
#include <cmath>

#include "core/clipboard.h"
#include "core/platform.h"
#include "x11/x11_helper.h"

namespace fanpin {

RecordingRegionFrame::RecordingRegionFrame(const QRect& logicalRegion, const ThemeTokens& theme)
    : QWidget(nullptr), logicalRegion_(logicalRegion), theme_(theme) {
    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool |
                            Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus;
    if (!isWaylandRuntime()) {
        flags |= Qt::BypassWindowManagerHint;
    }
    setWindowFlags(flags);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_ShowWithoutActivating, true);
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    if (isWaylandRuntime()) {
        // KWin Wayland ignores arbitrary global (x,y) setGeometry on top-level windows.
        // Use a full-screen click-through overlay and draw at logical coords so the dashed
        // red border aligns pixel-for-pixel with ScreenshotOverlay's selection box.
        // Also apply a hollow 4-strip QRegion mask so the interior and rest of the screen
        // never intercept pointer/wheel events even if KWin ignores WindowTransparentForInput.
        setGeometry(getVirtualDesktopGeometry());
        updateBorderMask();
    } else {
        // Expand 4px strictly outside the capture region; BypassWindowManagerHint prevents WM clamping inside capture area
        setGeometry(logicalRegion.adjusted(-4, -4, 4, 4));
    }
}

void RecordingRegionFrame::updateBorderMask() {
    if (!isWaylandRuntime()) return;
    const QRect local = logicalRegion_.translated(-geometry().topLeft()).adjusted(-5, -5, 5, 5);
    constexpr int kStrip = 3;
    QRegion r;
    r += QRect(local.left(), local.top(), local.width(), kStrip);
    r += QRect(local.left(), local.bottom() - kStrip + 1, local.width(), kStrip);
    r += QRect(local.left(), local.top(), kStrip, local.height());
    r += QRect(local.right() - kStrip + 1, local.top(), kStrip, local.height());
    setMask(r.intersected(rect()));
}

void RecordingRegionFrame::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    updateBorderMask();
}

void RecordingRegionFrame::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    updateBorderMask();
}

void RecordingRegionFrame::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setPen(QPen(QColor(theme_.danger), 2, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    if (isWaylandRuntime()) {
        // Draw strictly >= 3px outside logicalRegion_ so dashed strokes never bleed into recorded pixels
        const QRect local = logicalRegion_.translated(-geometry().topLeft()).adjusted(-4, -4, 4, 4);
        p.drawRect(local);
    } else {
        // Draw strictly in the 4px outer gutter, never inside the captured pixels
        p.drawRect(1, 1, width() - 3, height() - 3);
    }
    p.end();
}

RecordingSessionBar::RecordingSessionBar(const QRect& logicalRegion,
                                         const AppConfig& config,
                                         const ThemeTokens& theme,
                                         QWidget* parent)
    : QFrame(parent),
      logicalRegion_(logicalRegion),
      config_(config),
      theme_(theme),
      recorder_(std::make_unique<X11ScreenRecorder>(config.recorder)) {

    if (isWaylandRuntime() && !parent) {
        // Host RecordingSessionBar inside a transparent showFullScreen() container masked strictly
        // to the bar geometry so KWin Wayland honors exact outside-region placement and dragging.
        waylandHost_ = new QWidget(nullptr);
        waylandHost_->setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
        waylandHost_->setAttribute(Qt::WA_TranslucentBackground, true);
        waylandHost_->setAttribute(Qt::WA_ShowWithoutActivating, true);
        waylandHost_->setGeometry(getVirtualDesktopGeometry());
        setParent(waylandHost_);
    } else {
        setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
        setAttribute(Qt::WA_DeleteOnClose, true);
    }
    setObjectName("RecordingControlBar");
    setStyleSheet(QString(R"(
        QFrame#RecordingControlBar {
            background-color: %1;
            border: 1px solid %2;
            border-radius: 10px;
        }
    )")
                      .arg(theme.bgSurface, theme.borderStrong));

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(10, 6, 8, 6);
    layout->setSpacing(8);

    dot_ = new QFrame(this);
    dot_->setFixedSize(10, 10);
    dot_->setStyleSheet(QString("background-color: %1; border-radius: 5px;").arg(theme.danger));
    layout->addWidget(dot_);

    timerLbl_ = new QLabel("00:00", this);
    timerLbl_->setStyleSheet(QString("font-family: %1; font-size: 13px; font-weight: 600; color: %2;")
                                 .arg(theme.fontMono, theme.textPrimary));
    layout->addWidget(timerLbl_);

    int showFps = (config.recorder.format.toLower() == "gif") ? config.recorder.gifFps : config.recorder.fps;
    badge_ = new QLabel(QString("%1 · %2fps").arg(config.recorder.format.toUpper()).arg(showFps), this);
    badge_->setStyleSheet(QString(R"(
        background-color: %1; color: %2; border: 1px solid %3;
        border-radius: 5px; padding: 2px 6px; font-size: 11px;
    )")
                              .arg(theme.bgElevated, theme.textSecondary, theme.border));
    layout->addWidget(badge_);

    btnPause_ = new IconToolButton("pause", "暂停/继续录制", theme, false, {}, 28, 15, this);
    connect(btnPause_, &QToolButton::clicked, this, &RecordingSessionBar::togglePause);
    layout->addWidget(btnPause_);

    btnStop_ = new IconToolButton("stop", QString("停止并保存 (%1)").arg(config.hotkeys.record),
                                  theme, false, theme.danger, 28, 15, this);
    connect(btnStop_, &QToolButton::clicked, this, &RecordingSessionBar::stopAndSave);
    layout->addWidget(btnStop_);

    btnCancel_ = new IconToolButton("close", "取消并丢弃", theme, false, {}, 28, 14, this);
    connect(btnCancel_, &QToolButton::clicked, this, &RecordingSessionBar::cancelRecording);
    layout->addWidget(btnCancel_);

    adjustSize();

    // Only show red border if there is room outside the capture region (skip for full-screen recording)
    QRect desktop = getVirtualDesktopGeometry();
    bool isNearFullscreen = (logicalRegion_.width() >= desktop.width() - 8 &&
                             logicalRegion_.height() >= desktop.height() - 8);
    if (!isNearFullscreen) {
        frame_ = new RecordingRegionFrame(logicalRegion_, theme);
        if (isWaylandRuntime()) {
            frame_->showFullScreen();
        } else {
            frame_->show();
        }
    }

    // Place control bar STRICTLY outside logicalRegion_; if no non-overlapping space exists, keep hidden!
    barVisible_ = placeStrictlyOutside(logicalRegion_);

    uiTimer_ = new QTimer(this);
    uiTimer_->setInterval(500);
    connect(uiTimer_, &QTimer::timeout, this, &RecordingSessionBar::tickUi);

    // Delay recorder start by 120ms so ScreenshotOverlay is 100% unmapped before frame 0
    QTimer::singleShot(120, this, [this]() {
        if (stopping_) return;
        QString err;
        QString outPath = recorder_->start(logicalRegion_, &err);
        if (outPath.isEmpty()) {
            qWarning().noquote() << "[recorder] Failed to start recording:" << err;
            UnifiedToast::showMessage("启动录屏失败: " + err, theme_, "danger", 3000);
            finishAndDestroy();
        } else {
            uiTimer_->start();
        }
    });
}

void RecordingSessionBar::syncHostMask() {
    if (!waylandHost_) return;
    if (isVisible()) {
        waylandHost_->setMask(QRegion(geometry()));
    } else {
        waylandHost_->clearMask();
    }
}

void RecordingSessionBar::showBar() {
    if (waylandHost_) {
        show();
        syncHostMask();
        waylandHost_->showFullScreen();
        waylandHost_->raise();
    } else {
        show();
        raise();
    }
}

void RecordingSessionBar::hideBar() {
    if (waylandHost_) {
        waylandHost_->hide();
    } else {
        hide();
    }
}

bool RecordingSessionBar::placeStrictlyOutside(const QRect& reg) {
    QScreen* scr = QGuiApplication::screenAt(reg.center());
    if (!scr) scr = QGuiApplication::primaryScreen();
    QRect avail = scr ? scr->availableGeometry() : getVirtualDesktopGeometry();
    const QPoint hostOrigin = waylandHost_ ? waylandHost_->geometry().topLeft() : QPoint(0, 0);

    int bw = width();
    int bh = height();
    constexpr int gap = 14;

    // Candidate 1: Below region (centered horizontally under the region)
    QRect below(std::clamp(reg.center().x() - bw / 2, avail.left() + 6, std::max(avail.left() + 6, avail.right() - bw - 6)),
                reg.bottom() + gap, bw, bh);
    if (avail.contains(below) && !below.intersects(reg)) {
        move(below.topLeft() - hostOrigin);
        syncHostMask();
        return true;
    }

    // Candidate 2: Above region (centered horizontally above the region)
    QRect above(std::clamp(reg.center().x() - bw / 2, avail.left() + 6, std::max(avail.left() + 6, avail.right() - bw - 6)),
                reg.top() - bh - gap, bw, bh);
    if (avail.contains(above) && !above.intersects(reg)) {
        move(above.topLeft() - hostOrigin);
        syncHostMask();
        return true;
    }

    // Candidate 3: Right of region
    QRect right(reg.right() + gap,
                std::clamp(reg.top(), avail.top() + 6, std::max(avail.top() + 6, avail.bottom() - bh - 6)),
                bw, bh);
    if (avail.contains(right) && !right.intersects(reg)) {
        move(right.topLeft() - hostOrigin);
        syncHostMask();
        return true;
    }

    // Candidate 4: Left of region
    QRect left(reg.left() - bw - gap,
               std::clamp(reg.top(), avail.top() + 6, std::max(avail.top() + 6, avail.bottom() - bh - 6)),
               bw, bh);
    if (avail.contains(left) && !left.intersects(reg)) {
        move(left.topLeft() - hostOrigin);
        syncHostMask();
        return true;
    }

    // Full-screen or near-fullscreen: DO NOT place inside the capture area!
    return false;
}

RecordingSessionBar::~RecordingSessionBar() {
    if (frame_) {
        frame_->close();
        delete frame_;
        frame_ = nullptr;
    }
    if (waylandHost_) {
        QWidget* h = waylandHost_;
        waylandHost_ = nullptr;
        h->hide();
        h->deleteLater();
    }
}

void RecordingSessionBar::tickUi() {
    int sec = static_cast<int>(recorder_->elapsedSeconds());
    timerLbl_->setText(QString("%1:%2").arg(sec / 60, 2, 10, QChar('0')).arg(sec % 60, 2, 10, QChar('0')));

    if (recorder_->state() == RecorderState::Recording) {
        pulseOn_ = !pulseOn_;
        dot_->setStyleSheet(QString("background-color: %1; border-radius: 5px;")
                                .arg(pulseOn_ ? theme_.danger : theme_.bgHover));
    } else if (recorder_->state() == RecorderState::Paused) {
        dot_->setStyleSheet(QString("background-color: %1; border-radius: 5px;").arg(theme_.warning));
    }
    if (sec >= config_.recorder.maxDurationSec) {
        stopAndSave();
    }
}

void RecordingSessionBar::togglePause() {
    if (recorder_->state() == RecorderState::Recording) {
        if (recorder_->pause()) btnPause_->setIconName("play");
    } else if (recorder_->state() == RecorderState::Paused) {
        if (recorder_->resume()) btnPause_->setIconName("pause");
    }
}

void RecordingSessionBar::finishAndDestroy() {
    if (uiTimer_) uiTimer_->stop();
    if (frame_) {
        frame_->hide();
        frame_->close();
    }
    if (waylandHost_) {
        waylandHost_->hide();
        waylandHost_->deleteLater();
        waylandHost_ = nullptr;
        emit sessionFinished();
        return;
    }
    if (isVisible()) {
        close();
    } else {
        emit sessionFinished();
        deleteLater();
    }
}

void RecordingSessionBar::stopAndSave() {
    if (stopping_) return;
    stopping_ = true;
    uiTimer_->stop();
    btnPause_->setEnabled(false);
    btnStop_->setEnabled(false);
    btnCancel_->setEnabled(false);
    badge_->setText("正在封装导出...");
    if (frame_) frame_->hide();

    auto doneFlag = std::make_shared<std::atomic<bool>>(false);
    // Keep a local raw pointer to watchdog-safe forceCleanup only while this exists;
    // the watchdog unblocks worker (never deletes `this` while worker still holds it).
    QTimer::singleShot(12000, this, [this, doneFlag]() {
        if (doneFlag->load(std::memory_order_relaxed)) return;
        qWarning().noquote() << "[recorder] stopAndSave timed out after 12s; forcing FFmpeg cleanup";
        badge_->setText("正在强制结束...");
        recorder_->forceCleanup();
    });

    auto* worker = QThread::create([this, doneFlag]() {
        QString err;
        QString outPath = recorder_->stop(&err);
        doneFlag->store(true, std::memory_order_relaxed);
        QMetaObject::invokeMethod(this, [this, outPath, err]() {
            if (!err.isEmpty()) {
                qWarning().noquote() << "[recorder] Export failed:" << err;
                UnifiedToast::showMessage("录屏导出失败: " + err, theme_, "danger", 3000);
            } else if (!outPath.isEmpty()) {
                copyTextToClipboard(outPath);
                UnifiedToast::showMessage("录屏已保存: " + QFileInfo(outPath).fileName() + " (路径已复制)",
                                          theme_, "success", 2800);
            }
            finishAndDestroy();
        }, Qt::QueuedConnection);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

void RecordingSessionBar::cancelRecording() {
    if (stopping_) return;
    stopping_ = true;
    uiTimer_->stop();
    if (frame_) frame_->hide();
    auto* worker = QThread::create([this]() {
        recorder_->cancel();
        QMetaObject::invokeMethod(this, [this]() {
            UnifiedToast::showMessage("已取消录屏并清理临时文件", theme_, "info", 1800);
            finishAndDestroy();
        }, Qt::QueuedConnection);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

void RecordingSessionBar::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        dragging_ = true;
        if (waylandHost_) {
            dragOffset_ = event->globalPosition().toPoint() - geometry().topLeft();
        } else {
            dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        }
        event->accept();
    }
}

void RecordingSessionBar::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        if (waylandHost_) {
            QPoint next = event->globalPosition().toPoint() - dragOffset_;
            const QRect hr = waylandHost_->rect();
            next.setX(std::clamp(next.x(), hr.left(), std::max(hr.left(), hr.right() - width())));
            next.setY(std::clamp(next.y(), hr.top(), std::max(hr.top(), hr.bottom() - height())));
            move(next);
            syncHostMask();
        } else {
            move(event->globalPosition().toPoint() - dragOffset_);
        }
        event->accept();
    }
}

void RecordingSessionBar::mouseReleaseEvent(QMouseEvent*) {
    dragging_ = false;
}

void RecordingSessionBar::closeEvent(QCloseEvent* event) {
    if (uiTimer_) uiTimer_->stop();
    if (frame_) frame_->close();
    emit sessionFinished();
    QFrame::closeEvent(event);
}

} // namespace fanpin
