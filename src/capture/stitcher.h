#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <utility>

namespace fanpin {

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

    static uint64_t frameHash(const QImage& frame);

private:
    struct RowSigResult {
        int delta = -1;
        int canvasY = -1;
        int matched = 0;
        int nonBlank = 0;
        double ratio = 0.0;
    };
    struct ProfileMatchResult {
        int canvasY = -1;
        bool valid = false;
        double ncc = 0.0;
        double mad = 999.0;
        int overlap = 0;
    };
    static RowSigResult findVerticalShiftByRowSig(const QImage& canvas, const QImage& frame);
    static RowSigResult findVerticalCanvasYByRowSig(const QImage& canvas, const QImage& frame);
    static ProfileMatchResult findVerticalCanvasYByProfileMad(const QImage& canvas, const QImage& frame);
    static std::pair<int, double> findVerticalShift(const QImage& canvas, const QImage& frame);

    bool vertical_;
    int maxDimension_;
    QImage canvas_;
    QImage lastFrame_;
    uint64_t lastFrameHash_ = 0;
    bool hasLastHash_ = false;
    int frameCount_ = 0;
    int lastViewportOffset_ = 0;
    bool hasMoveCols_ = false;
    int activeMoveLeft_ = 0;
    int activeMoveRight_ = 0;
    int sidebarContentBottomY_ = 0;
    int lastFooterH_ = 0;
    bool debugDumpSaved_ = false;
    QColor leftSidebarBg_;
    QColor rightSidebarBg_;
};

} // namespace fanpin
