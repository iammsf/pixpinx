#pragma once

#include <QImage>
#include <QLineEdit>
#include <QPixmap>
#include <QPoint>
#include <QRect>
#include <QString>
#include <QWidget>
#include <optional>

#include "annotation/annotation_engine.h"
#include "core/config.h"
#include "ui/theme.h"
#include "ui/toolbar.h"
#include "capture/ui_detector.h"
#include "ocr/qr_decoder.h"
#include "x11/x11_helper.h"

namespace fanpin {

class ScreenshotOverlay : public QWidget {
    Q_OBJECT
public:
    ScreenshotOverlay(const QRect& desktopGeom,
                      const QImage& screenshot,
                      double dpr,
                      const AppConfig& config,
                      const ThemeTokens& theme,
                      const QString& mode = "capture",
                      QWidget* parent = nullptr);

signals:
    void pinRequested(const QImage& img, const QPoint& globalTopLeft);
    void ocrRequested(const QImage& img);
    void qrRequested(const QImage& img, const std::vector<fanpin::QrCodeResult>& results);
    void longCaptureRequested(const QRect& globalLogicalRect);
    void recordRequested(const QRect& globalPhysicalRect);
    void overlayClosed();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void positionToolbars();
    QString hitResizeHandle(const QPoint& pos) const;
    QRect logicalToPhysicalRect(const QRect& logical) const;
    QPoint logicalToPhysicalPoint(const QPoint& logical) const;
    QImage renderCroppedImage() const;
    QRect globalLogicalSelectionRect() const;
    QRect globalPhysicalSelectionRect() const;
    void spawnTextInput(const QPoint& pos);
    void commitTextInput();
    void ensureScaledBackground();
    QRect magnifierRectForPos(const QPoint& pos) const;
    void drawDimensionBadge(QPainter& p, const QRect& r);
    void drawMagnifier(QPainter& p);

    void copyAndClose();
    void saveSelection();
    void emitPin();
    void emitOcr();
    void emitQr();
    void scanSelectionForQr();
    void emitLongCapture();
    void emitRecord();

    QRect desktopGeom_;
    QImage baseImage_;
    QPixmap basePixmap_;
    QPixmap scaledBg_;
    QPixmap dimmedBg_;
    QSize scaledBgSize_;
    QRect lastMagRect_;
    QFont badgeFont_;
    QFont magFont_;
    double dpr_ = 1.0;
    AppConfig config_;
    ThemeTokens theme_;
    QString mode_;

    X11WindowDetector detector_;
    VisualUiDetector uiDetector_;
    std::optional<WindowRect> hoverWin_;
    std::optional<QRect> hoverUiElem_;
    bool preferUiElement_ = false;
    QPoint cursorPos_;
    QStringList colorModes_ = {"HEX", "RGB", "HSL"};
    int colorModeIdx_ = 0;

    QRect selRect_;
    bool hasSelection_ = false;
    QString dragMode_ = "none";
    QPoint dragStart_;
    QRect origSelRect_;

    AnnotationStack annotations_;
    QString activeTool_ = "none";
    QString activeColor_ = "#EF4444";
    int activeStroke_ = 3;
    std::optional<AnnotationItem> currentItem_;
    QLineEdit* textInput_ = nullptr;

    CaptureToolbar* toolbar_ = nullptr;
    AnnotationSubBar* subBar_ = nullptr;
    std::vector<QrCodeResult> detectedQrs_;
};

} // namespace fanpin
