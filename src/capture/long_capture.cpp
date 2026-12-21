#include "capture/long_capture.h"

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
#include <QScreen>
#include <QScrollBar>
#include <QVBoxLayout>
#include <algorithm>

#include "core/clipboard.h"
#include "x11/x11_helper.h"
#include "core/platform.h"

namespace fanpin {

LongCaptureBorderFrame::LongCaptureBorderFrame(const QRect& region, const ThemeTokens& theme)
    : QWidget(nullptr), theme_(theme) {
    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowTransparentForInput;
    if (!isWaylandRuntime()) {
        flags |= Qt::BypassWindowManagerHint;
    }
    setWindowFlags(flags);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setGeometry(region.adjusted(-5, -5, 5, 5));
}

void LongCaptureBorderFrame::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setPen(QPen(QColor(theme_.accent), 2, Qt::DashLine));
    p.setBrush(Qt::NoBrush);
    p.drawRect(1, 1, width() - 3, height() - 3);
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
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setAttribute(Qt::WA_DeleteOnClose, true);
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
    border_->show();

    focusTarget_ = new ScrollFocusTarget(region, theme);
    focusTarget_->show();

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    statusLbl_ = new QLabel("拖动靶心对准滚动区，手动慢滚或按 A 自动滚动", this);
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
            consecutiveFailures_ = 0;
            consecutiveStatic_ = 0;
            pollTimer_->stop();
            // Hide focus target only while auto-scrolling so wheel events hit the underlying pane directly
            if (focusTarget_) focusTarget_->hide();

            // Place cursor ONCE at the user-positioned focus target (never re-warp on subsequent ticks!)
            QPoint target = focusTarget_ ? focusTarget_->targetGlobalPos() : region_.center();
            QCursor::setPos(target);
            autoScrolling_ = true;
            statusLbl_->setText("自动滚动中...（挪动鼠标或按 Esc 立即停止）");

            QTimer::singleShot(90, this, [this]() {
                if (!capturing_ || !autoScrolling_) return;
                lastAutoCursorPos_ = QCursor::pos();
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
    if (!placeStrictlyOutside(region)) {
        scrollArea_->hide();
        adjustSize();
        if (!placeStrictlyOutside(region)) {
            QScreen* scr = QGuiApplication::screenAt(region.center());
            if (!scr) scr = QGuiApplication::primaryScreen();
            QRect avail = scr ? scr->availableGeometry() : getVirtualDesktopGeometry();
            move(std::max(avail.left() + 12, avail.right() - width() - 12), avail.top() + 12);
        }
    }

    pollTimer_ = new QTimer(this);
    pollTimer_->setInterval(180);
    connect(pollTimer_, &QTimer::timeout, this, &LongCaptureSession::onTick);

    autoWatchTimer_ = new QTimer(this);
    autoWatchTimer_->setInterval(30);
    connect(autoWatchTimer_, &QTimer::timeout, this, &LongCaptureSession::onAutoWatchTick);

    // Zero-flicker XComposite layered capture skips our own windows directly — ready immediately!
    QTimer::singleShot(120, this, [this]() {
        if (!capturing_) return;
        grabAndStitch();
        if (!autoScrolling_) pollTimer_->start();
    });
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
}

void LongCaptureSession::stopAutoScroll(const QString& reason) {
    autoScrolling_ = false;
    consecutiveFailures_ = 0;
    consecutiveStatic_ = 0;
    if (autoWatchTimer_) autoWatchTimer_->stop();
    if (btnAuto_ && btnAuto_->isChecked()) {
        btnAuto_->blockSignals(true);
        btnAuto_->setChecked(false);
        btnAuto_->blockSignals(false);
    }
    if (capturing_ && focusTarget_) {
        focusTarget_->show();
    }
    if (!reason.isEmpty() && statusLbl_) {
        statusLbl_->setText(reason);
    }
    if (capturing_ && pollTimer_ && !pollTimer_->isActive()) {
        pollTimer_->start();
    }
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
    QPoint cur = QCursor::pos();
    if (!region_.contains(cur) ||
        (cur - lastAutoCursorPos_).manhattanLength() > 14 ||
        QGuiApplication::mouseButtons() != Qt::NoButton) {
        stopAutoScroll("检测到鼠标操作，已立即停止自动滚动");
    }
}

void LongCaptureSession::scheduleNextAutoStep() {
    if (!capturing_ || !autoScrolling_) return;

    QPoint cur = QCursor::pos();
    if (!region_.contains(cur) || (cur - lastAutoCursorPos_).manhattanLength() > 14) {
        stopAutoScroll("检测到鼠标移动，已立即停止自动滚动");
        return;
    }

    int steps = std::clamp(config_.capture.longScrollSteps, 1, 2);
    sendX11Scroll(stitcher_.isVertical(), steps);
    QTimer::singleShot(240, this, &LongCaptureSession::grabAndStitch);
}

bool LongCaptureSession::placeStrictlyOutside(const QRect& reg) {
    QScreen* scr = QGuiApplication::screenAt(reg.center());
    if (!scr) scr = QGuiApplication::primaryScreen();
    QRect avail = scr ? scr->availableGeometry() : getVirtualDesktopGeometry();

    int pw = width();
    int ph = height();
    constexpr int gap = 12;

    QRect right(reg.right() + gap,
                std::clamp(reg.top(), avail.top() + 4, std::max(avail.top() + 4, avail.bottom() - ph - 4)),
                pw, ph);
    if (avail.contains(right) && !right.intersects(reg)) {
        move(right.topLeft());
        return true;
    }
    QRect left(reg.left() - pw - gap,
               std::clamp(reg.top(), avail.top() + 4, std::max(avail.top() + 4, avail.bottom() - ph - 4)),
               pw, ph);
    if (avail.contains(left) && !left.intersects(reg)) {
        move(left.topLeft());
        return true;
    }
    QRect below(std::clamp(reg.left(), avail.left() + 4, std::max(avail.left() + 4, avail.right() - pw - 4)),
                reg.bottom() + gap, pw, ph);
    if (avail.contains(below) && !below.intersects(reg)) {
        move(below.topLeft());
        return true;
    }
    QRect above(std::clamp(reg.left(), avail.left() + 4, std::max(avail.left() + 4, avail.right() - pw - 4)),
                reg.top() - ph - gap, pw, ph);
    if (avail.contains(above) && !above.intersects(reg)) {
        move(above.topLeft());
        return true;
    }
    return false;
}

void LongCaptureSession::onTick() {
    if (!capturing_ || autoScrolling_) return;
    grabAndStitch();
}

void LongCaptureSession::grabAndStitch() {
    if (!capturing_) return;

    // Zero-flicker XComposite capture: reads every underlying X11 window pixmap directly
    // and skips ALL FanPin windows — never hides/blinks the panel or focus target!
    QImage frame = captureScreenRegionExcludingSelf(region_);

    auto [ok, msg] = stitcher_.appendFrame(frame);
    if (ok) {
        consecutiveFailures_ = 0;
        consecutiveStatic_ = 0;
        statusLbl_->setText(msg);
        refreshPreview();
    } else if (msg == "画面未变化") {
        if (autoScrolling_) {
            ++consecutiveStatic_;
            if (consecutiveStatic_ >= 3) {
                stopAutoScroll(QString("已滚动到底部，共拼接 %1 帧").arg(stitcher_.frameCount()));
                return;
            }
        }
    } else if (msg.startsWith("匹配度不足")) {
        statusLbl_->setText(msg);
        if (autoScrolling_) {
            ++consecutiveFailures_;
            if (consecutiveFailures_ >= 3) {
                stopAutoScroll("连续匹配失败，已自动停止，请手动慢滚或点完成");
                return;
            }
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
    else if (k == Qt::Key_A) btnAuto_->click();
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
    emit sessionClosed();
    QFrame::closeEvent(event);
}

} // namespace fanpin
