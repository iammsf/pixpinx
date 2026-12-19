#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <utility>

namespace pixpinx {

class LongScreenshotStitcher {
public:
    explicit LongScreenshotStitcher(bool vertical = true, int maxDimension = 30000);

    std::pair<bool, QString> appendFrame(const QImage& frame);
    bool cropBeforeCurrent();
    bool cropAfterCurrent();
    void reset();

    QImage resultImage() const { return canvas_; }
    int frameCount() const { return frameCount_; }
    bool isVertical() const { return vertical_; }

private:
    static std::pair<int, double> findVerticalShift(const QImage& canvas, const QImage& frame);

    bool vertical_;
    int maxDimension_;
    QImage canvas_;
    QImage lastFrame_;
    int frameCount_ = 0;
    int lastViewportOffset_ = 0;
    bool hasMoveCols_ = false;
    int activeMoveLeft_ = 0;
    int activeMoveRight_ = 0;
    int sidebarContentBottomY_ = 0;
    int lastFooterH_ = 0;
    QColor leftSidebarBg_;
    QColor rightSidebarBg_;
};

} // namespace pixpinx
