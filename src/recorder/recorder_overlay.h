#pragma once

#include <QFrame>
#include <QLabel>
#include <QPoint>
#include <QRect>
#include <QThread>
#include <QTimer>
#include <QWidget>
#include <memory>

#include "core/config.h"
#include "recorder/screen_recorder.h"
#include "ui/components.h"
#include "ui/theme.h"

namespace fanpin {

class RecordingRegionFrame : public QWidget {
    Q_OBJECT
public:
    RecordingRegionFrame(const QRect& logicalRegion, const ThemeTokens& theme);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void updateBorderMask();
    QRect logicalRegion_;
    ThemeTokens theme_;
};

class RecordingSessionBar : public QFrame {
    Q_OBJECT
public:
    RecordingSessionBar(const QRect& logicalRegion,
                        const AppConfig& config,
                        const ThemeTokens& theme,
                        QWidget* parent = nullptr);
    ~RecordingSessionBar() override;

    void stopAndSave();
    void cancelRecording();
    void showBar();
    void hideBar();
    bool hasVisibleBar() const { return barVisible_; }

signals:
    void sessionFinished();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void tickUi();
    void togglePause();
    void finishAndDestroy();
    void syncHostMask();
    bool placeStrictlyOutside(const QRect& logicalRegion);

    QRect logicalRegion_;
    AppConfig config_;
    ThemeTokens theme_;
    std::unique_ptr<X11ScreenRecorder> recorder_;
    RecordingRegionFrame* frame_ = nullptr;
    QWidget* waylandHost_ = nullptr;

    QFrame* dot_ = nullptr;
    QLabel* timerLbl_ = nullptr;
    QLabel* badge_ = nullptr;
    IconToolButton* btnPause_ = nullptr;
    IconToolButton* btnStop_ = nullptr;
    IconToolButton* btnCancel_ = nullptr;
    QTimer* uiTimer_ = nullptr;

    bool barVisible_ = false;
    bool stopping_ = false;
    bool pulseOn_ = true;
    bool dragging_ = false;
    QPoint dragOffset_;
};

} // namespace fanpin
