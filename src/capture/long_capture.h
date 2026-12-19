#pragma once

#include <QFrame>
#include <QImage>
#include <QLabel>
#include <QPoint>
#include <QRect>
#include <QScrollArea>
#include <QTimer>
#include <QWidget>

#include "capture/stitcher.h"
#include "core/config.h"
#include "ui/components.h"
#include "ui/theme.h"

namespace pixpinx {

class LongCaptureBorderFrame : public QWidget {
    Q_OBJECT
public:
    LongCaptureBorderFrame(const QRect& region, const ThemeTokens& theme);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    ThemeTokens theme_;
};

// Draggable crosshair/scroll-wheel target icon so users can aim auto-scroll
// at any specific scrollable pane (especially helpful for full-screen captures).
// Automatically excluded from captures via XComposite per-window layering (zero flicker).
class ScrollFocusTarget : public QWidget {
    Q_OBJECT
public:
    ScrollFocusTarget(const QRect& bounds, const ThemeTokens& theme);
    QPoint targetGlobalPos() const;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    QRect bounds_;
    ThemeTokens theme_;
    bool dragging_ = false;
    QPoint dragOffset_;
};

class LongCaptureSession : public QFrame {
    Q_OBJECT
public:
    LongCaptureSession(const QRect& region,
                       const AppConfig& config,
                       const ThemeTokens& theme,
                       bool vertical = true,
                       QWidget* parent = nullptr);
    ~LongCaptureSession() override;

signals:
    void finishedPin(const QImage& img);
    void finishedOcr(const QImage& img);
    void sessionClosed();

protected:
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void onTick();
    void onAutoWatchTick();
    void stopAutoScroll(const QString& reason);
    void scheduleNextAutoStep();
    void grabAndStitch();
    void refreshPreview();
    void finishCopy();
    void finishSave();
    bool placeStrictlyOutside(const QRect& region);

    QRect region_;
    AppConfig config_;
    ThemeTokens theme_;
    LongScreenshotStitcher stitcher_;
    bool autoScrolling_ = false;
    bool capturing_ = true;
    QPoint lastAutoCursorPos_;
    int consecutiveFailures_ = 0;
    int consecutiveStatic_ = 0;

    LongCaptureBorderFrame* border_ = nullptr;
    ScrollFocusTarget* focusTarget_ = nullptr;
    QLabel* statusLbl_ = nullptr;
    QScrollArea* scrollArea_ = nullptr;
    QLabel* previewLbl_ = nullptr;
    IconToolButton* btnAuto_ = nullptr;
    QTimer* pollTimer_ = nullptr;
    QTimer* autoWatchTimer_ = nullptr;
};

} // namespace pixpinx
