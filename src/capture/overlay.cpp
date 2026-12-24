#include "capture/overlay.h"

#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <algorithm>
#include <cmath>

#include "core/clipboard.h"
#include "core/platform.h"
#include "ui/components.h"

namespace fanpin {

namespace {
constexpr int kHandleMargin = 8;
}

ScreenshotOverlay::ScreenshotOverlay(const QRect& desktopGeom,
                                     const QImage& screenshot,
                                     double dpr,
                                     const AppConfig& config,
                                     const ThemeTokens& theme,
                                     const QString& mode,
                                     QWidget* parent)
    : QWidget(parent),
      desktopGeom_(desktopGeom),
      baseImage_(screenshot),
      basePixmap_(QPixmap::fromImage(screenshot)),
      dpr_(dpr > 0.1 ? dpr : 1.0),
      config_(config),
      theme_(theme),
      mode_(mode) {
    basePixmap_.setDevicePixelRatio(dpr_);
    badgeFont_ = QFont("JetBrains Mono", 10, QFont::Medium);
    magFont_ = QFont("JetBrains Mono", 9);

    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint;
    if (!isWaylandRuntime()) {
        flags |= Qt::BypassWindowManagerHint;
    }
    setWindowFlags(flags);
    setAttribute(Qt::WA_DeleteOnClose, true);
    setMouseTracking(true);
    setCursor(Qt::CrossCursor);
    setGeometry(desktopGeom_);

    // Refresh X11 windows AFTER creating overlay window, excluding ONLY this overlay's winId (NOT whole PID!)
    if (config_.capture.autoDetectWindows) {
        detector_.refresh(static_cast<uint64_t>(winId()), dpr_);
        uiDetector_.prepare(baseImage_, dpr_);
    }

    int idx = colorModes_.indexOf(config_.capture.colorFormat.toUpper());
    colorModeIdx_ = (idx >= 0) ? idx : 0;

    toolbar_ = new CaptureToolbar(theme_, this);
    toolbar_->hide();
    subBar_ = new AnnotationSubBar(theme_, this);
    subBar_->hide();

    connect(toolbar_, &CaptureToolbar::toolSelected, this, [this](const QString& t) {
        commitTextInput();
        activeTool_ = t;
        if (t != "none") {
            subBar_->show();
            positionToolbars();
            setCursor(Qt::CrossCursor);
        } else {
            subBar_->hide();
            setCursor(Qt::ArrowCursor);
        }
        update();
    });
    connect(toolbar_, &CaptureToolbar::undoClicked, this, [this]() { if (annotations_.undo()) update(); });
    connect(toolbar_, &CaptureToolbar::redoClicked, this, [this]() { if (annotations_.redo()) update(); });
    connect(toolbar_, &CaptureToolbar::longCaptureClicked, this, &ScreenshotOverlay::emitLongCapture);
    connect(toolbar_, &CaptureToolbar::recordClicked, this, &ScreenshotOverlay::emitRecord);
    connect(toolbar_, &CaptureToolbar::ocrClicked, this, &ScreenshotOverlay::emitOcr);
    connect(toolbar_, &CaptureToolbar::qrClicked, this, &ScreenshotOverlay::emitQr);
    connect(toolbar_, &CaptureToolbar::pinClicked, this, &ScreenshotOverlay::emitPin);
    connect(toolbar_, &CaptureToolbar::saveClicked, this, &ScreenshotOverlay::saveSelection);
    connect(toolbar_, &CaptureToolbar::closeClicked, this, &QWidget::close);
    connect(toolbar_, &CaptureToolbar::copyClicked, this, &ScreenshotOverlay::copyAndClose);

    connect(subBar_, &AnnotationSubBar::colorChanged, this, [this](const QString& c) { activeColor_ = c; });
    connect(subBar_, &AnnotationSubBar::strokeChanged, this, [this](int w) {
        activeStroke_ = w;
        if (activeTool_ == "mosaic") update();
    });
}

QRect ScreenshotOverlay::logicalToPhysicalRect(const QRect& logical) const {
    return QRect(static_cast<int>(std::lround(logical.x() * dpr_)),
                 static_cast<int>(std::lround(logical.y() * dpr_)),
                 std::max(1, static_cast<int>(std::lround(logical.width() * dpr_))),
                 std::max(1, static_cast<int>(std::lround(logical.height() * dpr_))));
}

QPoint ScreenshotOverlay::logicalToPhysicalPoint(const QPoint& logical) const {
    return QPoint(static_cast<int>(std::lround(logical.x() * dpr_)),
                  static_cast<int>(std::lround(logical.y() * dpr_)));
}

void ScreenshotOverlay::positionToolbars() {
    if (!hasSelection_ || selRect_.isEmpty()) {
        toolbar_->hide();
        subBar_->hide();
        return;
    }
    toolbar_->adjustSize();
    int tw = toolbar_->width();
    int th = toolbar_->height();
    int margin = 8;

    int x = std::clamp(selRect_.right() - tw + 1, margin, std::max(margin, width() - tw - margin));
    int y = selRect_.bottom() + margin;
    bool above = false;
    if (y + th + 48 > height()) {
        y = selRect_.top() - th - margin;
        above = true;
    }
    if (y < margin) {
        y = selRect_.bottom() - th - margin;
        above = false;
    }
    toolbar_->move(x, y);
    toolbar_->show();

    if (activeTool_ != "none") {
        subBar_->adjustSize();
        int sw = subBar_->width();
        int sh = subBar_->height();
        int sx = std::clamp(x, margin, std::max(margin, width() - sw - margin));
        int sy = above ? (y - sh - 6) : (y + th + 6);
        subBar_->move(sx, std::clamp(sy, margin, std::max(margin, height() - sh - margin)));
        subBar_->show();
    }
}

QString ScreenshotOverlay::hitResizeHandle(const QPoint& pos) const {
    if (!hasSelection_) return {};
    const QRect& r = selRect_;
    bool l = std::abs(pos.x() - r.left()) <= kHandleMargin;
    bool ri = std::abs(pos.x() - r.right()) <= kHandleMargin;
    bool t = std::abs(pos.y() - r.top()) <= kHandleMargin;
    bool b = std::abs(pos.y() - r.bottom()) <= kHandleMargin;
    if (t && l) return "tl";
    if (t && ri) return "tr";
    if (b && l) return "bl";
    if (b && ri) return "br";
    if (t && pos.x() >= r.left() && pos.x() <= r.right()) return "t";
    if (b && pos.x() >= r.left() && pos.x() <= r.right()) return "b";
    if (l && pos.y() >= r.top() && pos.y() <= r.bottom()) return "l";
    if (ri && pos.y() >= r.top() && pos.y() <= r.bottom()) return "r";
    return {};
}

QImage ScreenshotOverlay::renderCroppedImage() const {
    QRect physR = logicalToPhysicalRect(selRect_.normalized())
                      .intersected(QRect(0, 0, baseImage_.width(), baseImage_.height()));
    if (physR.width() <= 0 || physR.height() <= 0) return {};
    QImage out = baseImage_.copy(physR);
    out.setDevicePixelRatio(1.0);
    if (!annotations_.items().empty()) {
        // Scale annotations from logical overlay coords to physical pixel coords
        std::vector<AnnotationItem> scaledItems = annotations_.items();
        for (auto& it : scaledItems) {
            it.strokeWidth = std::max(1, static_cast<int>(std::lround(it.strokeWidth * dpr_)));
            it.fontSize = std::max(10, static_cast<int>(std::lround(it.fontSize * dpr_)));
            for (auto& pt : it.points) {
                pt = QPointF(pt.x() * dpr_, pt.y() * dpr_);
            }
        }
        QPainter p(&out);
        QRect clip(0, 0, out.width(), out.height());
        renderAnnotations(p, scaledItems, &baseImage_, physR.x(), physR.y(), &clip);
        p.end();
    }
    return out;
}

QRect ScreenshotOverlay::globalLogicalSelectionRect() const {
    QRect r = selRect_.normalized();
    return QRect(r.x() + desktopGeom_.x(), r.y() + desktopGeom_.y(), r.width(), r.height());
}

QRect ScreenshotOverlay::globalPhysicalSelectionRect() const {
    QRect g = globalLogicalSelectionRect();
    int x = std::max(0, static_cast<int>(std::lround(g.x() * dpr_)));
    int y = std::max(0, static_cast<int>(std::lround(g.y() * dpr_)));
    int w = std::max(16, static_cast<int>(std::lround(g.width() * dpr_)));
    int h = std::max(16, static_cast<int>(std::lround(g.height() * dpr_)));
    if (!baseImage_.isNull() && baseImage_.width() >= 32 && baseImage_.height() >= 32) {
        x = std::clamp(x, 0, baseImage_.width() - 16);
        y = std::clamp(y, 0, baseImage_.height() - 16);
        w = std::min(w, baseImage_.width() - x);
        h = std::min(h, baseImage_.height() - y);
    }
    return QRect(x, y, w, h);
}

void ScreenshotOverlay::copyAndClose() {
    commitTextInput();
    QImage img = renderCroppedImage();
    if (!img.isNull()) {
        copyImageToClipboard(img);
        UnifiedToast::showMessage("截图已复制到剪贴板", theme_, "success", 1500);
    }
    close();
}

void ScreenshotOverlay::saveSelection() {
    commitTextInput();
    QImage img = renderCroppedImage();
    if (img.isNull()) return;
    QDir().mkpath(config_.capture.saveDir);
    QString ext = config_.capture.imageFormat.toLower();
    QString defPath = config_.capture.saveDir + "/FanPin_" +
                      QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss") + "." + ext;
    hide();
    QString path = QFileDialog::getSaveFileName(nullptr, "保存截图", defPath, "PNG (*.png);;JPEG (*.jpg);;WebP (*.webp)");
    if (!path.isEmpty()) {
        int q = (path.endsWith(".jpg", Qt::CaseInsensitive) || path.endsWith(".jpeg", Qt::CaseInsensitive))
                    ? config_.capture.jpgQuality
                    : -1;
        img.save(path, nullptr, q);
        UnifiedToast::showMessage("已保存至 " + QFileInfo(path).fileName(), theme_, "success");
    }
    close();
}

void ScreenshotOverlay::emitPin() {
    commitTextInput();
    QImage img = renderCroppedImage();
    if (!img.isNull()) emit pinRequested(img, globalLogicalSelectionRect().topLeft());
    close();
}

void ScreenshotOverlay::emitOcr() {
    commitTextInput();
    QImage img = renderCroppedImage();
    if (!img.isNull()) emit ocrRequested(img);
    close();
}

void ScreenshotOverlay::scanSelectionForQr() {
    detectedQrs_.clear();
    if (hasSelection_ && !selRect_.isEmpty()) {
        QImage crop = renderCroppedImage();
        if (!crop.isNull()) detectedQrs_ = decodeQrCodes(crop);
    }
    toolbar_->setQrCount(static_cast<int>(detectedQrs_.size()));
}

void ScreenshotOverlay::emitQr() {
    commitTextInput();
    QImage img = renderCroppedImage();
    if (!img.isNull()) {
        auto res = detectedQrs_.empty() ? decodeQrCodes(img) : detectedQrs_;
        emit qrRequested(img, res);
    }
    close();
}

void ScreenshotOverlay::emitLongCapture() {
    QRect g = globalLogicalSelectionRect();
    if (toolbar_) toolbar_->hide();
    if (subBar_) subBar_->hide();
    setWindowOpacity(0.0);
    hide();
    QCoreApplication::processEvents();
    if (g.width() >= 20 && g.height() >= 20) emit longCaptureRequested(g);
    close();
}

void ScreenshotOverlay::emitRecord() {
    // Single unambiguous contract: emit global LOGICAL coordinates (matching Qt Wayland & KWin CaptureArea).
    QRect g = globalLogicalSelectionRect();
    if (toolbar_) toolbar_->hide();
    if (subBar_) subBar_->hide();
    setWindowOpacity(0.0);
    hide();
    QCoreApplication::processEvents();
    if (g.width() >= 20 && g.height() >= 20) emit recordRequested(g);
    close();
}

void ScreenshotOverlay::spawnTextInput(const QPoint& pos) {
    commitTextInput();
    textInput_ = new QLineEdit(this);
    textInput_->setPlaceholderText("输入标注文字，Enter 确认");
    textInput_->setStyleSheet(QString(R"(
        QLineEdit {
            background-color: rgba(20, 22, 28, 225);
            color: %1;
            border: 1px solid %2;
            border-radius: 5px;
            padding: 4px 8px;
            font-size: %3px;
        }
    )")
                                  .arg(activeColor_, theme_.accent)
                                  .arg(14 + activeStroke_ * 2));
    textInput_->move(pos);
    textInput_->resize(220, 34);
    connect(textInput_, &QLineEdit::returnPressed, this, &ScreenshotOverlay::commitTextInput);
    textInput_->show();
    textInput_->setFocus();
}

void ScreenshotOverlay::commitTextInput() {
    if (!textInput_) return;
    QString txt = textInput_->text().trimmed();
    QPoint pos = textInput_->pos();
    textInput_->deleteLater();
    textInput_ = nullptr;
    if (!txt.isEmpty()) {
        AnnotationItem it;
        it.tool = "text";
        it.color = activeColor_;
        it.strokeWidth = activeStroke_;
        it.points = {QPointF(pos.x(), pos.y() + 22)};
        it.text = txt;
        annotations_.push(it);
        update();
    }
}

void ScreenshotOverlay::ensureScaledBackground() {
    const QSize targetLogical = rect().size();
    if (targetLogical.isEmpty() || basePixmap_.isNull()) {
        return;
    }
    if (!scaledBg_.isNull() && !dimmedBg_.isNull() && scaledBgSize_ == targetLogical) {
        return;
    }
    scaledBgSize_ = targetLogical;
    // Keep full native physical resolution (e.g. 2560x1440) with effective DPR for razor-sharp HiDPI rendering.
    scaledBg_ = basePixmap_;
    scaledBg_.setDevicePixelRatio(dpr_);

    // Pre-bake the dimmed scrim once at native resolution so paintEvent() never alpha-blends 2M+ pixels per move.
    dimmedBg_ = scaledBg_.copy();
    dimmedBg_.setDevicePixelRatio(dpr_);
    QPainter sp(&dimmedBg_);
    sp.fillRect(QRectF(0, 0, dimmedBg_.width() / dpr_, dimmedBg_.height() / dpr_), QColor(10, 12, 16, 125));
    sp.end();
}

QRect ScreenshotOverlay::magnifierRectForPos(const QPoint& pos) const {
    constexpr int gridN = 11;
    constexpr int cell = 11;
    constexpr int magW = gridN * cell;
    constexpr int infoH = 46;
    constexpr int boxW = magW + 2;
    constexpr int boxH = magW + infoH + 2;

    int mx = pos.x() + 20;
    int my = pos.y() + 20;
    if (mx + boxW > width() - 8) mx = pos.x() - boxW - 20;
    if (my + boxH > height() - 8) my = pos.y() - boxH - 20;
    return QRect(mx, my, boxW, boxH);
}

void ScreenshotOverlay::paintEvent(QPaintEvent* event) {
    ensureScaledBackground();
    QPainter p(this);
    const QRect dirty = event ? event->rect().intersected(rect()) : rect();

    QRect activeRect = selRect_.isEmpty() ? QRect() : selRect_.normalized();
    if (activeRect.isEmpty()) {
        if (preferUiElement_ && hoverUiElem_.has_value()) {
            activeRect = hoverUiElem_->intersected(rect());
        } else if (hoverWin_.has_value()) {
            activeRect = hoverWin_->rect.translated(-desktopGeom_.x(), -desktopGeom_.y()).intersected(rect());
        }
    }

    if (activeRect.isEmpty()) {
        if (!dimmedBg_.isNull()) {
            // Keep source-to-destination mapping locked at (0,0) to prevent fractional-DPR sub-pixel jitter.
            p.save();
            if (event) p.setClipRegion(event->region());
            p.drawPixmap(QRectF(rect()), dimmedBg_, QRectF(dimmedBg_.rect()));
            p.restore();
        } else {
            p.drawPixmap(rect(), basePixmap_);
            p.fillRect(dirty, QColor(10, 12, 16, 125));
        }
    } else {
        const QRect& r = activeRect;
        if (!dimmedBg_.isNull()) {
            p.save();
            if (event) p.setClipRegion(event->region());
            p.drawPixmap(QRectF(rect()), dimmedBg_, QRectF(dimmedBg_.rect()));
            p.restore();

            const QRect inside = dirty.intersected(r);
            if (!inside.isEmpty()) {
                p.save();
                p.setClipRect(inside);
                p.drawPixmap(QRectF(rect()), scaledBg_, QRectF(scaledBg_.rect()));
                p.restore();
            }
        } else {
            p.drawPixmap(rect(), basePixmap_);
            QColor scrim(10, 12, 16, 125);
            p.fillRect(QRect(0, 0, width(), r.top()), scrim);
            p.fillRect(QRect(0, r.bottom() + 1, width(), height() - r.bottom() - 1), scrim);
            p.fillRect(QRect(0, r.top(), r.left(), r.height()), scrim);
            p.fillRect(QRect(r.right() + 1, r.top(), width() - r.right() - 1, r.height()), scrim);
        }

        auto allItems = annotations_.items();
        if (currentItem_.has_value()) allItems.push_back(*currentItem_);
        if (!allItems.empty()) {
            renderAnnotations(p, allItems, &baseImage_, 0.0, 0.0, &r, dpr_);
        }

        if (hasSelection_ && activeTool_ == "mosaic" && r.contains(cursorPos_)) {
            const double brushRad = mosaicBrushDiameter(activeStroke_) * 0.5;
            p.save();
            p.setRenderHint(QPainter::Antialiasing, true);
            p.setClipRect(r);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(QColor(0, 0, 0, 165), 2.2));
            p.drawEllipse(QPointF(cursorPos_), brushRad, brushRad);
            p.setPen(QPen(QColor(255, 255, 255, 235), 1.2));
            p.drawEllipse(QPointF(cursorPos_), brushRad, brushRad);
            p.restore();
        }

        QColor borderCol(mode_ == "record" ? theme_.danger : theme_.accent);
        p.setPen(QPen(borderCol, 2));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);

        if (hasSelection_ && activeTool_ == "none") {
            p.setPen(QPen(QColor("#FFFFFF"), 1));
            p.setBrush(borderCol);
            const QPoint pts[8] = {
                r.topLeft(), r.topRight(), r.bottomLeft(), r.bottomRight(),
                QPoint(r.center().x(), r.top()), QPoint(r.center().x(), r.bottom()),
                QPoint(r.left(), r.center().y()), QPoint(r.right(), r.center().y()),
            };
            for (const QPoint& pt : pts) p.drawRect(QRect(pt.x() - 3, pt.y() - 3, 7, 7));
        }

        if (hasSelection_ && !detectedQrs_.empty()) {
            double invDpr = 1.0 / dpr_;
            for (int qi = 0; qi < static_cast<int>(detectedQrs_.size()); ++qi) {
                const QRect& qr = detectedQrs_[qi].rect;
                QRectF qBox(r.left() + qr.x() * invDpr, r.top() + qr.y() * invDpr,
                            qr.width() * invDpr, qr.height() * invDpr);
                p.setPen(QPen(QColor(theme_.success), 2.0, Qt::DashLine));
                p.setBrush(QColor(34, 197, 94, 30));
                p.drawRoundedRect(qBox, 4, 4);
                QRectF tagRect(qBox.left(), std::max(double(r.top()), qBox.top() - 18.0), 40, 17);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(theme_.success));
                p.drawRoundedRect(tagRect, 4, 4);
                p.setPen(QColor("#FFFFFF"));
                p.setFont(QFont("JetBrains Mono", 8, QFont::Bold));
                p.drawText(tagRect, Qt::AlignCenter, QString("QR %1").arg(qi + 1));
            }
        }
        drawDimensionBadge(p, r);
    }

    if (config_.capture.showMagnifier && (!hasSelection_ || dragMode_ == "select")) {
        drawMagnifier(p);
    }
    p.end();
}

void ScreenshotOverlay::drawDimensionBadge(QPainter& p, const QRect& r) {
    QRect phys = logicalToPhysicalRect(r);
    QString tag;
    if (mode_ == "record") tag = " · 录屏选区";
    else if (mode_ == "ocr") tag = " · OCR";
    else if (mode_ == "long_capture") tag = " · 长截图";
    if (!hasSelection_ && hoverUiElem_.has_value() && hoverWin_.has_value()) {
        tag += preferUiElement_ ? " · UI元素 (Tab切整窗)" : " · 整窗 (Tab切元素)";
    }
    QString text = QString("%1 × %2%3").arg(phys.width()).arg(phys.height()).arg(tag);
    p.setFont(badgeFont_);
    int bw = p.fontMetrics().horizontalAdvance(text) + 16;
    int bh = 24;
    int bx = std::clamp(r.left(), 6, std::max(6, width() - bw - 6));
    int by = (r.top() - bh - 6 >= 6) ? (r.top() - bh - 6) : (r.top() + 6);
    QRect badge(bx, by, bw, bh);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(22, 24, 30, 225));
    p.drawRoundedRect(badge, 5, 5);
    p.setPen(QColor("#F1F4F9"));
    p.drawText(badge, Qt::AlignCenter, text);
}

void ScreenshotOverlay::drawMagnifier(QPainter& p) {
    QPoint physPt = logicalToPhysicalPoint(cursorPos_);
    int px = physPt.x(), py = physPt.y();
    if (px < 0 || py < 0 || px >= baseImage_.width() || py >= baseImage_.height()) return;

    constexpr int gridN = 11;
    constexpr int cell = 11;
    const int magW = gridN * cell;
    const QRect box = magnifierRectForPos(cursorPos_);
    const int mx = box.x();
    const int my = box.y();
    const int boxW = box.width();
    const int boxH = box.height();
    lastMagRect_ = box.adjusted(-2, -2, 2, 2);

    p.setPen(QPen(QColor(theme_.borderStrong), 1));
    p.setBrush(QColor(24, 26, 32, 240));
    p.drawRoundedRect(QRect(mx, my, boxW, boxH), 7, 7);

    int half = gridN / 2;
    QImage patch = baseImage_.copy(px - half, py - half, gridN, gridN);
    p.drawImage(QRect(mx + 1, my + 1, magW, magW), patch);

    p.setPen(QPen(QColor(theme_.accent), 1.5));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRect(mx + 1 + half * cell, my + 1 + half * cell, cell, cell));

    QColor qcol = baseImage_.pixelColor(px, py);
    QString colStr = formatColor(qcol, colorModes_[colorModeIdx_]);

    p.setFont(magFont_);
    p.setPen(QColor("#F1F4F9"));
    p.drawText(QRect(mx + 8, my + magW + 4, boxW - 16, 18), Qt::AlignLeft | Qt::AlignVCenter, colStr + " (C复制)");
    p.setPen(QColor("#9CA3AF"));
    p.drawText(QRect(mx + 8, my + magW + 22, boxW - 16, 18), Qt::AlignLeft | Qt::AlignVCenter,
               QString("POS: %1,%2  Shift切换").arg(px).arg(py));
}

void ScreenshotOverlay::mousePressEvent(QMouseEvent* event) {
    QPoint pos = event->position().toPoint();
    cursorPos_ = pos;

    if (event->button() == Qt::RightButton) {
        if (hasSelection_) {
            hasSelection_ = false;
            selRect_ = QRect();
            annotations_.clear();
            toolbar_->selectTool("none");
            toolbar_->hide();
            subBar_->hide();
            setCursor(Qt::CrossCursor);
            update();
        } else {
            close();
        }
        return;
    }
    if (event->button() != Qt::LeftButton) return;

    if (hasSelection_ && activeTool_ != "none" && selRect_.contains(pos)) {
        if (activeTool_ == "text") {
            spawnTextInput(pos);
            return;
        }
        if (activeTool_ == "step") {
            AnnotationItem it;
            it.tool = "step";
            it.color = activeColor_;
            it.strokeWidth = activeStroke_;
            it.points = {QPointF(pos)};
            it.stepNum = annotations_.nextStepNumber();
            annotations_.push(it);
            update();
            return;
        }
        dragMode_ = "annotate";
        AnnotationItem it;
        it.tool = activeTool_;
        it.color = activeColor_;
        it.strokeWidth = activeStroke_;
        it.points = {QPointF(pos)};
        currentItem_ = it;
        update();
        return;
    }

    if (hasSelection_) {
        QString h = hitResizeHandle(pos);
        if (!h.isEmpty()) {
            dragMode_ = "resize_" + h;
            dragStart_ = pos;
            origSelRect_ = selRect_;
            toolbar_->hide();
            subBar_->hide();
            return;
        }
        if (selRect_.contains(pos)) {
            dragMode_ = "move";
            dragStart_ = pos;
            origSelRect_ = selRect_;
            toolbar_->hide();
            subBar_->hide();
            return;
        }
    }

    hasSelection_ = false;
    dragMode_ = "select";
    dragStart_ = pos;
    selRect_ = QRect(pos, pos);
    toolbar_->hide();
    subBar_->hide();
    update();
}

void ScreenshotOverlay::mouseMoveEvent(QMouseEvent* event) {
    QPoint pos = event->position().toPoint();
    cursorPos_ = pos;

    if (dragMode_ == "select") {
        selRect_ = QRect(dragStart_, pos).normalized();
        update();
        return;
    }
    if (dragMode_ == "move") {
        QRect m = origSelRect_.translated(pos - dragStart_);
        if (m.left() < 0) m.moveLeft(0);
        if (m.top() < 0) m.moveTop(0);
        if (m.right() >= width()) m.moveRight(width() - 1);
        if (m.bottom() >= height()) m.moveBottom(height() - 1);
        selRect_ = m;
        update();
        return;
    }
    if (dragMode_.startsWith("resize_")) {
        QString d = dragMode_.mid(7);
        QRect r = origSelRect_;
        if (d.contains('l')) r.setLeft(pos.x());
        if (d.contains('r')) r.setRight(pos.x());
        if (d.contains('t')) r.setTop(pos.y());
        if (d.contains('b')) r.setBottom(pos.y());
        selRect_ = r.normalized();
        update();
        return;
    }
    if (dragMode_ == "annotate" && currentItem_.has_value()) {
        if (currentItem_->tool == "brush" || currentItem_->tool == "highlighter" ||
            currentItem_->tool == "mosaic") {
            const QPointF nextPt(pos);
            if (currentItem_->points.empty() ||
                std::hypot(nextPt.x() - currentItem_->points.back().x(),
                           nextPt.y() - currentItem_->points.back().y()) >= 1.5) {
                currentItem_->points.push_back(nextPt);
            }
        } else {
            if (currentItem_->points.size() == 1) currentItem_->points.push_back(QPointF(pos));
            else currentItem_->points.back() = QPointF(pos);
        }
        update();
        return;
    }

    if (hasSelection_ && activeTool_ == "mosaic") {
        update();
    }

    if (!hasSelection_ && config_.capture.autoDetectWindows) {
        const auto prevWinRect = hoverWin_.has_value() ? hoverWin_->rect : QRect();
        const auto prevUiRect = hoverUiElem_.has_value() ? *hoverUiElem_ : QRect();

        if (const auto* w = detector_.windowAt(pos + desktopGeom_.topLeft())) {
            hoverWin_ = *w;
            if (preferUiElement_) {
                QRect localWin = w->rect.translated(-desktopGeom_.x(), -desktopGeom_.y()).intersected(rect());
                hoverUiElem_ = uiDetector_.detectElementAt(pos, localWin);
            } else {
                hoverUiElem_.reset();
            }
        } else {
            hoverWin_.reset();
            if (preferUiElement_) {
                hoverUiElem_ = uiDetector_.detectElementAt(pos, rect());
            } else {
                hoverUiElem_.reset();
            }
        }

        const auto newWinRect = hoverWin_.has_value() ? hoverWin_->rect : QRect();
        const auto newUiRect = hoverUiElem_.has_value() ? *hoverUiElem_ : QRect();
        if (newWinRect != prevWinRect || newUiRect != prevUiRect) {
            update();
        } else if (config_.capture.showMagnifier) {
            const QRect newMag = magnifierRectForPos(pos).adjusted(-2, -2, 2, 2);
            const QRect dirty = lastMagRect_.isEmpty() ? newMag : lastMagRect_.united(newMag);
            update(dirty);
        }
    } else if (!hasSelection_ && config_.capture.showMagnifier) {
        const QRect newMag = magnifierRectForPos(pos).adjusted(-2, -2, 2, 2);
        const QRect dirty = lastMagRect_.isEmpty() ? newMag : lastMagRect_.united(newMag);
        update(dirty);
    } else if (hasSelection_ && activeTool_ == "none") {
        QString h = hitResizeHandle(pos);
        if (h == "tl" || h == "br") setCursor(Qt::SizeFDiagCursor);
        else if (h == "tr" || h == "bl") setCursor(Qt::SizeBDiagCursor);
        else if (h == "t" || h == "b") setCursor(Qt::SizeVerCursor);
        else if (h == "l" || h == "r") setCursor(Qt::SizeHorCursor);
        else if (selRect_.contains(pos)) setCursor(Qt::SizeAllCursor);
        else setCursor(Qt::ArrowCursor);
    }
}

void ScreenshotOverlay::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    QString dm = dragMode_;
    dragMode_ = "none";

    if (dm == "annotate" && currentItem_.has_value()) {
        if (currentItem_->points.size() >= 2 ||
            (currentItem_->tool == "mosaic" && !currentItem_->points.empty())) {
            annotations_.push(*currentItem_);
        }
        currentItem_.reset();
        update();
        return;
    }
    if (dm == "select") {
        if (selRect_.width() < 6 && selRect_.height() < 6) {
            if (preferUiElement_ && hoverUiElem_.has_value()) {
                selRect_ = hoverUiElem_->intersected(rect());
            } else if (hoverWin_.has_value()) {
                selRect_ = hoverWin_->rect.translated(-desktopGeom_.x(), -desktopGeom_.y()).intersected(rect());
            }
        }
        if (selRect_.width() >= 6 && selRect_.height() >= 6) {
            hasSelection_ = true;
            if (mode_ == "record") { emitRecord(); return; }
            if (mode_ == "ocr") { emitOcr(); return; }
            if (mode_ == "long_capture") { emitLongCapture(); return; }
            positionToolbars();
        } else {
            selRect_ = QRect();
            hasSelection_ = false;
        }
        update();
        return;
    }
    if (dm == "move" || dm.startsWith("resize_")) {
        scanSelectionForQr();
        positionToolbars();
        update();
    }
}

void ScreenshotOverlay::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && hasSelection_ && activeTool_ == "none" &&
        selRect_.contains(event->position().toPoint())) {
        copyAndClose();
    }
}

void ScreenshotOverlay::keyPressEvent(QKeyEvent* event) {
    int k = event->key();
    auto mods = event->modifiers();

    if (k == Qt::Key_Escape) {
        close();
    } else if (k == Qt::Key_Tab && !hasSelection_) {
        preferUiElement_ = !preferUiElement_;
        update();
    } else if (k == Qt::Key_Shift && !hasSelection_) {
        colorModeIdx_ = (colorModeIdx_ + 1) % colorModes_.size();
        update();
    } else if (k == Qt::Key_C && !hasSelection_ && !mods.testFlag(Qt::ControlModifier)) {
        QPoint physPt = logicalToPhysicalPoint(cursorPos_);
        if (baseImage_.rect().contains(physPt)) {
            QString val = formatColor(baseImage_.pixelColor(physPt), colorModes_[colorModeIdx_]);
            copyTextToClipboard(val);
            UnifiedToast::showMessage("已复制色值 " + val, theme_, "success", 1500);
            close();
        }
    } else if ((k == Qt::Key_Return || k == Qt::Key_Enter) && hasSelection_) {
        copyAndClose();
    } else if (k == Qt::Key_Z && mods.testFlag(Qt::ControlModifier)) {
        if (annotations_.undo()) update();
    } else if (k == Qt::Key_Y && mods.testFlag(Qt::ControlModifier)) {
        if (annotations_.redo()) update();
    } else if (k == Qt::Key_T && mods.testFlag(Qt::ControlModifier) && hasSelection_) {
        emitPin();
    } else if (k == Qt::Key_S && mods.testFlag(Qt::ControlModifier) && hasSelection_) {
        saveSelection();
    } else if (k == Qt::Key_C && mods.testFlag(Qt::ShiftModifier) && hasSelection_) {
        emitOcr();
    } else if (k == Qt::Key_L && hasSelection_) {
        emitLongCapture();
    } else if (k == Qt::Key_R && hasSelection_) {
        emitRecord();
    } else if (k == Qt::Key_Q && hasSelection_) {
        emitQr();
    } else if (hasSelection_ && k >= Qt::Key_1 && k <= Qt::Key_9) {
        static const QStringList keys = {"rect", "ellipse", "arrow", "line", "brush", "highlighter", "mosaic", "text", "step"};
        toolbar_->selectTool(keys[k - Qt::Key_1]);
    } else {
        QWidget::keyPressEvent(event);
    }
}

void ScreenshotOverlay::closeEvent(QCloseEvent* event) {
    commitTextInput();
    emit overlayClosed();
    QWidget::closeEvent(event);
}

} // namespace fanpin
