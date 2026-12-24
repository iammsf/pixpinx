#include "pin/pin_window.h"

#include <QAction>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QPixmap>
#include <QTransform>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>

#include "core/clipboard.h"
#include "core/platform.h"
#include "ui/components.h"
#include <QWindow>

namespace fanpin {

QImage renderTextCardImage(const QString& text, const ThemeTokens& theme) {
    QStringList lines = text.split('\n');
    int maxLen = 10;
    for (const auto& l : lines) maxLen = std::max(maxLen, static_cast<int>(l.size()));
    int w = std::clamp(maxLen * 11 + 44, 240, 680);
    int h = std::clamp(static_cast<int>(lines.size()) * 24 + 40, 90, 720);

    QImage img(w, h, QImage::Format_RGBA8888);
    img.fill(QColor(theme.bgSurface));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setFont(QFont("Noto Sans CJK SC", 12));
    p.setPen(QColor(theme.textPrimary));
    p.drawText(QRectF(18, 16, w - 36, h - 32), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, text);
    p.setPen(QPen(QColor(theme.borderStrong), 2));
    p.drawRect(QRect(0, 0, w - 1, h - 1));
    p.end();
    return img;
}

QImage renderColorCardImage(const QColor& col, const ThemeTokens& theme) {
    int w = 260, h = 150;
    QImage img(w, h, QImage::Format_RGBA8888);
    img.fill(QColor(theme.bgSurface));
    QPainter p(&img);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.fillRect(QRect(0, 0, w, 66), col);
    p.setPen(QColor(theme.textPrimary));
    p.setFont(QFont("JetBrains Mono", 12, QFont::Bold));
    p.drawText(QRect(14, 74, w - 28, 22), Qt::AlignLeft | Qt::AlignVCenter, formatColor(col, "HEX"));

    p.setPen(QColor(theme.textSecondary));
    p.setFont(QFont("JetBrains Mono", 10));
    p.drawText(QRect(14, 98, w - 28, 20), Qt::AlignLeft | Qt::AlignVCenter, formatColor(col, "RGB"));
    p.drawText(QRect(14, 118, w - 28, 20), Qt::AlignLeft | Qt::AlignVCenter, formatColor(col, "HSL"));

    p.setPen(QPen(QColor(theme.borderStrong), 2));
    p.drawRect(QRect(0, 0, w - 1, h - 1));
    p.end();
    return img;
}

PinWindow::PinWindow(const QImage& image,
                     const AppConfig& config,
                     const ThemeTokens& theme,
                     const OfflineOcrEngine& ocrEngine,
                     const QPoint& initialPos,
                     bool hasInitialPos,
                     QWidget* parent)
    : QWidget(parent),
      config_(config),
      theme_(theme),
      ocrEngine_(ocrEngine),
      origImage_(image),
      displayImage_(image),
      opacity_(config.pin.defaultOpacity),
      textSelectEnabled_(config.pin.textSelectableDefault) {
    qRegisterMetaType<fanpin::OcrResult>("fanpin::OcrResult");
    setWindowFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool);
    setAttribute(Qt::WA_DeleteOnClose, true);
    setMouseTracking(true);
    setWindowOpacity(opacity_);

    updateGeometryFromScale();
    if (hasInitialPos) move(initialPos);
    if (config_.pin.autoOcrOnPin) runBackgroundOcr();
}

PinWindow::~PinWindow() {
    if (ocrWorker_ && ocrWorker_->isRunning()) {
        ocrWorker_->quit();
        ocrWorker_->wait(300);
    }
}

void PinWindow::runBackgroundOcr() {
    if (ocrWorker_ && ocrWorker_->isRunning()) return;
    ocrWorker_ = new OcrWorker(ocrEngine_, displayImage_, this);
    connect(ocrWorker_, &OcrWorker::finishedOcr, this, [this](const OcrResult& res) {
        ocrWorker_ = nullptr;
        if (res.error.isEmpty() && !res.boxes.empty()) {
            ocrBoxes_ = res.boxes;
            update();
        }
    });
    connect(ocrWorker_, &QThread::finished, ocrWorker_, &QObject::deleteLater);
    ocrWorker_->start();
}

void PinWindow::rebuildDisplayImage() {
    QTransform tr;
    if (rotation_ != 0) tr.rotate(rotation_);
    if (flipH_ || flipV_) tr.scale(flipH_ ? -1.0 : 1.0, flipV_ ? -1.0 : 1.0);
    displayImage_ = origImage_.transformed(tr, Qt::SmoothTransformation);
    ocrBoxes_.clear();
    selectedIndices_.clear();
    updateGeometryFromScale();
    if (config_.pin.autoOcrOnPin) runBackgroundOcr();
}

void PinWindow::updateGeometryFromScale() {
    const double dpr = displayImage_.devicePixelRatio() > 0.0 ? displayImage_.devicePixelRatio() : 1.0;
    const double logicalW = displayImage_.width() / dpr;
    const double logicalH = displayImage_.height() / dpr;
    int w = std::max(48, static_cast<int>(std::lround(logicalW * scale_)));
    int h = std::max(48, static_cast<int>(std::lround(logicalH * scale_)));
    resize(w, h);
    update();
}

int PinWindow::hitOcrBox(const QPoint& pos) const {
    if (!textSelectEnabled_ || ocrBoxes_.empty()) return -1;
    double inv = 1.0 / std::max(0.05, scale_);
    QPoint imgPt(static_cast<int>(pos.x() * inv), static_cast<int>(pos.y() * inv));
    for (int i = 0; i < static_cast<int>(ocrBoxes_.size()); ++i) {
        if (ocrBoxes_[i].rect.contains(imgPt)) return i;
    }
    return -1;
}

void PinWindow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.setRenderHint(QPainter::Antialiasing, true);

    p.drawImage(rect(), displayImage_);

    if (textSelectEnabled_ && !ocrBoxes_.empty()) {
        QColor hi(theme_.accent);
        hi.setAlpha(85);
        for (int idx : selectedIndices_) {
            if (idx >= 0 && idx < static_cast<int>(ocrBoxes_.size())) {
                const QRect& r = ocrBoxes_[idx].rect;
                p.fillRect(QRectF(r.x() * scale_, r.y() * scale_, r.width() * scale_, r.height() * scale_), hi);
            }
        }
        if (selectingText_) {
            QRect sel = QRect(selStart_, selEnd_).normalized();
            p.setPen(QPen(QColor(theme_.accent), 1, Qt::DashLine));
            p.setBrush(QColor(59, 130, 246, 35));
            p.drawRect(sel);
        }
    }

    p.setPen(QPen(QColor(theme_.accent), std::max(1, config_.pin.borderWidth)));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRect(0, 0, width() - 1, height() - 1));
    p.end();
}

void PinWindow::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        QPoint pos = event->position().toPoint();
        bool forceMove = event->modifiers().testFlag(Qt::AltModifier);
        if (!forceMove && hitOcrBox(pos) >= 0) {
            selectingText_ = true;
            selStart_ = pos;
            selEnd_ = pos;
            updateTextSelection();
            event->accept();
            return;
        }
        selectedIndices_.clear();
        if (isWaylandRuntime() && windowHandle() && windowHandle()->startSystemMove()) {
            event->accept();
            return;
        }
        draggingWindow_ = true;
        dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        setCursor(Qt::ClosedHandCursor);
        update();
        event->accept();
    } else if (event->button() == Qt::RightButton) {
        showContextMenu(event->globalPosition().toPoint());
        event->accept();
    }
}

void PinWindow::mouseMoveEvent(QMouseEvent* event) {
    QPoint pos = event->position().toPoint();
    if (selectingText_) {
        selEnd_ = pos;
        updateTextSelection();
        event->accept();
        return;
    }
    if (draggingWindow_) {
        move(event->globalPosition().toPoint() - dragOffset_);
        event->accept();
        return;
    }
    if (!event->modifiers().testFlag(Qt::AltModifier) && hitOcrBox(pos) >= 0) {
        setCursor(Qt::IBeamCursor);
    } else {
        setCursor(Qt::OpenHandCursor);
    }
}

void PinWindow::mouseReleaseEvent(QMouseEvent* event) {
    if (selectingText_) {
        selectingText_ = false;
        updateTextSelection();
        if (!selectedIndices_.isEmpty()) {
            UnifiedToast::showMessage("已选中文字，按 Ctrl+C 复制", theme_, "info", 1200);
        }
        update();
        event->accept();
        return;
    }
    if (draggingWindow_) {
        draggingWindow_ = false;
        setCursor(Qt::OpenHandCursor);
        event->accept();
    }
}

void PinWindow::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) close();
}

void PinWindow::wheelEvent(QWheelEvent* event) {
    int dy = event->angleDelta().y();
    if (dy == 0) return;
    int step = dy > 0 ? 1 : -1;
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        opacity_ = std::clamp(opacity_ + step * 0.08, 0.2, 1.0);
        setWindowOpacity(opacity_);
    } else {
        scale_ = std::clamp(scale_ + step * config_.pin.wheelZoomStep, 0.2, 5.0);
        updateGeometryFromScale();
    }
    event->accept();
}

void PinWindow::keyPressEvent(QKeyEvent* event) {
    int k = event->key();
    auto mods = event->modifiers();
    if (k == Qt::Key_Escape) {
        close();
    } else if (k == Qt::Key_C && mods.testFlag(Qt::ControlModifier)) {
        if (!selectedIndices_.isEmpty()) {
            copyTextToClipboard(selectedText());
            UnifiedToast::showMessage("已复制选中文字", theme_, "success");
        } else {
            copyImageToClipboard(displayImage_);
            UnifiedToast::showMessage("已复制贴图到剪贴板", theme_, "success");
        }
    } else if (k == Qt::Key_C && mods.testFlag(Qt::ShiftModifier)) {
        copyAllOcrText();
    } else if (k == Qt::Key_A && mods.testFlag(Qt::ControlModifier)) {
        for (int i = 0; i < static_cast<int>(ocrBoxes_.size()); ++i) selectedIndices_.insert(i);
        update();
    } else if (k == Qt::Key_S && mods.testFlag(Qt::ControlModifier)) {
        saveImage();
    } else if (k == Qt::Key_Q) {
        emit openQrDialogRequested(displayImage_);
    } else if (k == Qt::Key_E) {
        textSelectEnabled_ = !textSelectEnabled_;
        selectedIndices_.clear();
        if (textSelectEnabled_ && ocrBoxes_.empty()) {
            runBackgroundOcr();
        }
        UnifiedToast::showMessage(textSelectEnabled_ ? "已开启贴图划选文字 (Ctrl+C 复制)" : "已关闭划选文字 (拖动移动贴图)", theme_, "info", 1400);
        update();
    } else if (k == Qt::Key_1) {
        rotation_ = (rotation_ + 90) % 360;
        rebuildDisplayImage();
    } else if (k == Qt::Key_2) {
        rotation_ = (rotation_ + 270) % 360;
        rebuildDisplayImage();
    } else if (k == Qt::Key_3) {
        flipH_ = !flipH_;
        rebuildDisplayImage();
    } else if (k == Qt::Key_4) {
        flipV_ = !flipV_;
        rebuildDisplayImage();
    } else if (k == Qt::Key_0) {
        rotation_ = 0;
        flipH_ = flipV_ = false;
        scale_ = 1.0;
        opacity_ = 1.0;
        setWindowOpacity(1.0);
        rebuildDisplayImage();
    } else {
        QWidget::keyPressEvent(event);
    }
}

void PinWindow::updateTextSelection() {
    QRect sel = QRect(selStart_, selEnd_).normalized();
    double inv = 1.0 / std::max(0.05, scale_);
    QRect imgSel(static_cast<int>(sel.x() * inv),
                 static_cast<int>(sel.y() * inv),
                 std::max(1, static_cast<int>(sel.width() * inv)),
                 std::max(1, static_cast<int>(sel.height() * inv)));
    selectedIndices_.clear();
    for (int i = 0; i < static_cast<int>(ocrBoxes_.size()); ++i) {
        if (ocrBoxes_[i].rect.intersects(imgSel)) {
            selectedIndices_.insert(i);
        }
    }
    update();
}

QString PinWindow::selectedText() const {
    QList<int> sorted = selectedIndices_.values();
    std::sort(sorted.begin(), sorted.end());
    QStringList lines;
    for (int idx : sorted) {
        if (idx >= 0 && idx < static_cast<int>(ocrBoxes_.size())) {
            lines << ocrBoxes_[idx].text;
        }
    }
    return lines.join('\n');
}

void PinWindow::copyAllOcrText() {
    if (!ocrBoxes_.empty()) {
        QStringList lines;
        for (const auto& b : ocrBoxes_) lines << b.text;
        copyTextToClipboard(lines.join('\n'));
        UnifiedToast::showMessage("已识别并复制全部文字", theme_, "success");
    } else {
        emit openOcrDialogRequested(displayImage_);
    }
}

void PinWindow::saveImage() {
    QDir().mkpath(config_.capture.saveDir);
    QString defPath = config_.capture.saveDir + "/FanPin_Pin_" +
                      QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss") + ".png";
    QString path = QFileDialog::getSaveFileName(this, "保存贴图", defPath, "PNG (*.png);;JPEG (*.jpg);;WebP (*.webp)");
    if (!path.isEmpty()) {
        displayImage_.save(path);
        UnifiedToast::showMessage("已保存至 " + QFileInfo(path).fileName(), theme_, "success");
    }
}

void PinWindow::showContextMenu(const QPoint& globalPos) {
    QMenu menu(this);
    menu.addAction("复制图片 (Ctrl+C)", [this]() { copyImageToClipboard(displayImage_); });
    menu.addAction("保存图片 (Ctrl+S)", [this]() { saveImage(); });
    menu.addSeparator();
    menu.addAction("文字识别窗口 (OCR)", [this]() { emit openOcrDialogRequested(displayImage_); });
    menu.addAction("识别二维码 (Q)", [this]() { emit openQrDialogRequested(displayImage_); });
    menu.addAction("复制全部识别文字 (Shift+C)", [this]() { copyAllOcrText(); });
    auto* actSel = menu.addAction("允许划选贴图文字 (E)");
    actSel->setCheckable(true);
    actSel->setChecked(textSelectEnabled_);
    connect(actSel, &QAction::triggered, this, [this](bool on) {
        textSelectEnabled_ = on;
        selectedIndices_.clear();
        if (on && ocrBoxes_.empty()) runBackgroundOcr();
        update();
    });
    menu.addSeparator();
    menu.addAction("顺时针旋转 90° (1)", [this]() { rotation_ = (rotation_ + 90) % 360; rebuildDisplayImage(); });
    menu.addAction("逆时针旋转 90° (2)", [this]() { rotation_ = (rotation_ + 270) % 360; rebuildDisplayImage(); });
    menu.addAction("水平翻转 (3)", [this]() { flipH_ = !flipH_; rebuildDisplayImage(); });
    menu.addAction("还原原图 (0)", [this]() {
        rotation_ = 0; flipH_ = flipV_ = false; scale_ = 1.0; opacity_ = 1.0;
        setWindowOpacity(1.0); rebuildDisplayImage();
    });
    menu.addSeparator();
    menu.addAction("关闭贴图 (双击 / Esc)", this, &QWidget::close);
    menu.exec(globalPos);
}

void PinWindow::closeEvent(QCloseEvent* event) {
    emit pinClosed(this);
    QWidget::closeEvent(event);
}

} // namespace fanpin
