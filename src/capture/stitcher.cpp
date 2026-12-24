#include "capture/stitcher.h"

#include <QDebug>
#include <QPainter>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace fanpin {

namespace {

// Sample the dominant (median) background color of a static sidebar region
// so extending below a non-scrolling sidebar blends cleanly without duplicating UI cards.
QColor sampleSidebarBgColor(const QImage& img, int x0, int x1, int yBottom) {
    if (img.isNull() || x1 <= x0 || yBottom <= 0) return Qt::white;
    int yStart = std::max(0, yBottom - 28);
    int yEnd = std::min(img.height(), yBottom);
    std::vector<int> rs, gs, bs;
    for (int y = yStart; y < yEnd; y += 2) {
        const uchar* row = img.constScanLine(y);
        for (int x = x0; x < x1; x += 6) {
            rs.push_back(row[x * 3]);
            gs.push_back(row[x * 3 + 1]);
            bs.push_back(row[x * 3 + 2]);
        }
    }
    if (rs.empty()) return Qt::white;
    auto med = [](std::vector<int>& v) {
        size_t m = v.size() / 2;
        std::nth_element(v.begin(), v.begin() + m, v.end());
        return v[m];
    };
    return QColor(med(rs), med(gs), med(bs));
}

// Find the lowest-difference horizontal seam row inside the upper-middle [25%..55%]
// of the overlap. Overwriting the lower 45%..75% of the previous frame's overlap
// automatically erases floating bottom buttons (like scroll-to-bottom arrows) and
// places the seam in clean inter-line whitespace!
int findBestSeamRow(const QImage& canvasBand, const QImage& frameBand, int shift) {
    const int cbH = canvasBand.height();
    const int fh = frameBand.height();
    const int w = frameBand.width();
    const int baseOffset = cbH - fh + shift;
    const int rStart = std::max(0, -baseOffset);
    const int rEnd = std::min(fh, cbH - baseOffset);
    const int ov = rEnd - rStart;
    if (ov < 16) return std::max(0, rEnd);

    const int searchLo = rStart + std::max(4, ov / 4);
    const int searchHi = rStart + std::min(ov - 4, (ov * 55) / 100);
    if (searchHi <= searchLo) return rStart + ov / 2;

    const int xStep = std::max(2, w / 120);
    int bestR = (searchLo + searchHi) / 2;
    double bestErr = 1e18;

    for (int r = searchLo; r <= searchHi; ++r) {
        const uchar* fr = frameBand.constScanLine(r);
        const uchar* cr = canvasBand.constScanLine(baseOffset + r);
        double err = 0.0;
        int cnt = 0;
        for (int x = 0; x < w; x += xStep) {
            int idx = x * 3;
            err += std::abs(static_cast<int>(fr[idx]) - static_cast<int>(cr[idx])) +
                   std::abs(static_cast<int>(fr[idx + 1]) - static_cast<int>(cr[idx + 1])) +
                   std::abs(static_cast<int>(fr[idx + 2]) - static_cast<int>(cr[idx + 2]));
            ++cnt;
        }
        err /= std::max(1, cnt);
        if (err < bestErr) {
            bestErr = err;
            bestR = r;
        }
    }
    return bestR;
}

} // namespace

LongScreenshotStitcher::LongScreenshotStitcher(bool vertical, int maxDimension)
    : vertical_(vertical), maxDimension_(maxDimension) {}

uint64_t LongScreenshotStitcher::frameHash(const QImage& rawFrame) {
    if (rawFrame.isNull() || rawFrame.width() <= 0 || rawFrame.height() <= 0) return 0;
    QImage rgb = (rawFrame.format() == QImage::Format_RGB888)
                     ? rawFrame
                     : rawFrame.convertToFormat(QImage::Format_RGB888);
    const int w = rgb.width();
    const int h = rgb.height();
    const int stepY = std::max(1, h / 128);
    const int stepX = std::max(1, w / 128);
    uint64_t hash = 14695981039346656037ULL;
    for (int y = 0; y < h; y += stepY) {
        const uchar* row = rgb.constScanLine(y);
        for (int x = 0; x < w; x += stepX) {
            const int idx = x * 3;
            uint32_t q = (static_cast<uint32_t>(row[idx] >> 3) << 10) |
                         (static_cast<uint32_t>(row[idx + 1] >> 3) << 5) |
                         static_cast<uint32_t>(row[idx + 2] >> 3);
            hash ^= q;
            hash *= 1099511628211ULL;
        }
    }
    return hash;
}

void LongScreenshotStitcher::reset() {
    canvas_ = QImage();
    lastFrame_ = QImage();
    lastFrameHash_ = 0;
    hasLastHash_ = false;
    frameCount_ = 0;
    lastViewportOffset_ = 0;
    hasMoveCols_ = false;
    activeMoveLeft_ = 0;
    activeMoveRight_ = 0;
    sidebarContentBottomY_ = 0;
    lastFooterH_ = 0;
    debugDumpSaved_ = false;
    leftSidebarBg_ = QColor();
    rightSidebarBg_ = QColor();
}

std::pair<bool, QString> LongScreenshotStitcher::appendFrame(const QImage& rawFrame) {
    if (rawFrame.isNull() || rawFrame.width() < 20 || rawFrame.height() < 20) {
        return {false, "选区过小"};
    }
    // CRITICAL: Always normalize to Format_RGB888 with devicePixelRatio = 1.0!
    QImage frame = rawFrame.convertToFormat(QImage::Format_RGB888);
    frame.setDevicePixelRatio(1.0);

    if (canvas_.isNull()) {
        canvas_ = frame.copy();
        canvas_.setDevicePixelRatio(1.0);
        lastFrame_ = frame.copy();
        lastFrame_.setDevicePixelRatio(1.0);
        lastFrameHash_ = frameHash(frame);
        hasLastHash_ = true;
        frameCount_ = 1;
        lastViewportOffset_ = 0;
        hasMoveCols_ = false;
        activeMoveLeft_ = 0;
        activeMoveRight_ = frame.width();
        sidebarContentBottomY_ = 0;
        lastFooterH_ = 0;
        leftSidebarBg_ = QColor();
        rightSidebarBg_ = QColor();
        qInfo().noquote() << QString("[stitch] frame=1 hash=%1 size=%2x%3")
                                 .arg(QString::number(lastFrameHash_, 16))
                                 .arg(frame.width()).arg(frame.height());
        return {true, "已捕获首帧"};
    }

    const uint64_t curHash = frameHash(frame);
    const bool sameAsPrev = hasLastHash_ && (curHash == lastFrameHash_);
    if (sameAsPrev) {
        qInfo().noquote() << QString("[stitch] hash=%1 sameAsPrev=yes delta=0 matched=0 nonBlank=0 ratio=1.00")
                                 .arg(QString::number(curHash, 16));
        return {false, "画面未变化"};
    }

    if (lastFrame_.size() != frame.size()) {
        return {false, "选区尺寸变化，跳过本帧"};
    }

    const int fh = frame.height();
    const int fw = frame.width();

    if (vertical_) {
        if (canvas_.height() >= maxDimension_) {
            return {false, "已达到最大拼接高度"};
        }

        // Step 1: Column-wise diff over the middle vertical band to isolate static sidebars.
        // Track both mean diff and fraction of strongly changed rows so a small scrollspy dot,
        // badge, or 1px anti-aliasing jitter inside a sticky sidebar doesn't mark the whole sidebar moving.
        const int colY0 = fh / 6;
        const int colY1 = std::max(colY0 + 16, (fh * 5) / 6);
        const int colYStep = std::max(2, (colY1 - colY0) / 80);
        std::vector<double> colDiff(fw, 0.0);
        std::vector<double> colChangedFrac(fw, 0.0);
        double maxColDiff = 0.0;
        for (int x = 0; x < fw; ++x) {
            double s = 0.0;
            int n = 0;
            int changedRows = 0;
            int totalRows = 0;
            for (int y = colY0; y < colY1; y += colYStep) {
                const uchar* a = frame.constScanLine(y);
                const uchar* b = lastFrame_.constScanLine(y);
                int idx = x * 3;
                int dR = std::abs(static_cast<int>(a[idx]) - static_cast<int>(b[idx]));
                int dG = std::abs(static_cast<int>(a[idx + 1]) - static_cast<int>(b[idx + 1]));
                int dB = std::abs(static_cast<int>(a[idx + 2]) - static_cast<int>(b[idx + 2]));
                s += dR + dG + dB;
                n += 3;
                if (std::max({dR, dG, dB}) > 10) ++changedRows;
                ++totalRows;
            }
            colDiff[x] = (n > 0) ? (s / n) : 0.0;
            colChangedFrac[x] = (totalRows > 0) ? (static_cast<double>(changedRows) / totalRows) : 0.0;
            if (colDiff[x] > maxColDiff) maxColDiff = colDiff[x];
        }

        // Fast static-frame check across entire frame
        if (maxColDiff < 0.8) {
            return {false, "画面未变化"};
        }

        auto isStaticCol = [&](int x) {
            return colDiff[x] < 2.2 && colChangedFrac[x] < 0.08;
        };

        // Detect contiguous static left/right sidebars (capped at 45% width each, >= 48px),
        // bridging narrow gaps (<= 10px) caused by thin scrollspy indicators or hover borders.
        const int maxSidebarW = (fw * 45) / 100;
        int staticLeft = 0;
        {
            int x = 0;
            int gap = 0;
            while (x < maxSidebarW) {
                if (isStaticCol(x)) {
                    staticLeft = x + 1;
                    gap = 0;
                } else if (++gap > 10) {
                    break;
                }
                ++x;
            }
        }
        int staticRight = 0;
        {
            int off = 0;
            int gap = 0;
            while (off < maxSidebarW) {
                const int x = fw - 1 - off;
                if (isStaticCol(x)) {
                    staticRight = off + 1;
                    gap = 0;
                } else if (++gap > 10) {
                    break;
                }
                ++off;
            }
        }

        int detLeft = (staticLeft >= 48) ? staticLeft : 0;
        int detRight = (staticRight >= 48) ? (fw - staticRight) : fw;
        if (detRight - detLeft < std::max(160, fw / 3)) {
            detLeft = 0;
            detRight = fw;
        }

        // Do NOT permanently widen activeMoveLeft_/activeMoveRight_ to full frame from a single
        // noisy frame; use the current frame's detected span (or previously locked span when
        // current detection clearly collapses on a sparse frame).
        int moveLeft = detLeft;
        int moveRight = detRight;
        if (hasMoveCols_) {
            if (detLeft == 0 && activeMoveLeft_ >= 48 && colChangedFrac[activeMoveLeft_ / 2] < 0.25) {
                moveLeft = activeMoveLeft_;
            }
            if (detRight == fw && fw - activeMoveRight_ >= 48 && colChangedFrac[(activeMoveRight_ + fw) / 2] < 0.25) {
                moveRight = activeMoveRight_;
            }
        }
        int moveW = moveRight - moveLeft;

        // Step 2: Row-wise diff STRICTLY inside [moveLeft, moveRight) to detect fixed headers/footers
        std::vector<double> rowDiff(fh, 0.0);
        std::vector<double> rowChangedFrac(fh, 0.0);
        double totalDiff = 0.0;
        for (int y = 0; y < fh; ++y) {
            const uchar* a = frame.constScanLine(y);
            const uchar* b = lastFrame_.constScanLine(y);
            double s = 0.0;
            int n = 0;
            int changedCols = 0;
            for (int x = moveLeft; x < moveRight; x += 2) {
                int idx = x * 3;
                int d = std::abs(static_cast<int>(a[idx]) - static_cast<int>(b[idx]));
                s += d;
                if (d > 10) ++changedCols;
                ++n;
            }
            rowDiff[y] = (n > 0) ? (s / n) : 0.0;
            rowChangedFrac[y] = (n > 0) ? (static_cast<double>(changedCols) / n) : 0.0;
            totalDiff += rowDiff[y];
        }
        if ((totalDiff / std::max(1, fh)) < 0.8) {
            return {false, "画面未变化"};
        }

        auto isStaticRow = [&](int y) {
            return rowDiff[y] < 1.8 && rowChangedFrac[y] < 0.08;
        };

        int staticTop = 0;
        while (staticTop < fh / 3 && isStaticRow(staticTop)) ++staticTop;
        int staticBot = 0;
        while (staticBot < fh / 3 && isStaticRow(fh - 1 - staticBot)) ++staticBot;

        int moveTop = staticTop;
        int moveBot = staticBot;
        int moveH = fh - moveTop - moveBot;
        if (moveH < 64) {
            moveTop = 0;
            moveBot = 0;
            moveH = fh;
        }

        int cbH = (moveBot > 0 && canvas_.height() > moveBot + 64)
                      ? (canvas_.height() - moveBot)
                      : canvas_.height();
        if (cbH == canvas_.height()) moveBot = 0;

        QImage canvasBand = canvas_.copy(moveLeft, 0, moveW, cbH);
        QImage frameBand = frame.copy(moveLeft, moveTop, moveW, moveH);

        bool usedFullFrameFallback = false;
        int shift = 0;
        double score = 0.0;
        QString method = "rowsig";
        RowSigResult rs = findVerticalShiftByRowSig(canvasBand, frameBand);
        const double meanDiff = totalDiff / std::max(1, fh);
        qInfo().noquote() << QString("[stitch] hash=%1 sameAsPrev=no delta=%2 matched=%3 nonBlank=%4 ratio=%5 move=%6x%7 meanDiff=%8")
                                 .arg(QString::number(curHash, 16))
                                 .arg(rs.delta)
                                 .arg(rs.matched)
                                 .arg(rs.nonBlank)
                                 .arg(rs.ratio, 0, 'f', 3)
                                 .arg(moveW).arg(moveH)
                                 .arg(meanDiff, 0, 'f', 2);
        if (rs.delta == 0 && rs.nonBlank >= 12 && rs.ratio >= 0.85) {
            return {false, "画面未变化"};
        }
        if (rs.delta >= 1 && rs.nonBlank >= 12 && rs.ratio >= 0.85) {
            shift = rs.delta;
            score = rs.ratio;
        } else {
            // Check full canvas for upward scroll (prepend above top) or scrolling back inside
            // already-stitched content (0 <= canvasY <= ch - fh).
            QImage upCanvasBand = canvas_.copy(moveLeft, moveTop, moveW, std::max(0, cbH - moveTop));
            auto handleUpwardPrepend = [&](int prepend, const QString& tag, double matchScore, int matched, int nonBlank) -> std::pair<bool, QString> {
                if (canvas_.height() + prepend > maxDimension_) {
                    return {false, "已达到最大拼接高度"};
                }
                const bool hasLeftSidebar = (moveLeft >= 48);
                const bool hasRightSidebar = (fw - moveRight >= 48);
                const int newH = canvas_.height() + prepend;
                QImage next(fw, newH, QImage::Format_RGB888);
                next.setDevicePixelRatio(1.0);
                next.fill(Qt::white);

                QPainter p(&next);
                // 1. Shift existing canvas body downward by prepend pixels
                if (canvas_.height() > moveTop) {
                    p.drawImage(0, moveTop + prepend, canvas_, 0, moveTop, fw, canvas_.height() - moveTop);
                }
                // 2. Extend static sidebars cleanly across the prepended strip
                if (hasLeftSidebar) {
                    if (!leftSidebarBg_.isValid()) {
                        leftSidebarBg_ = sampleSidebarBgColor(canvas_, 0, moveLeft, std::min(fh, (fh * 2) / 3));
                    }
                    p.fillRect(0, moveTop, moveLeft, prepend, leftSidebarBg_);
                }
                if (hasRightSidebar) {
                    if (!rightSidebarBg_.isValid()) {
                        rightSidebarBg_ = sampleSidebarBgColor(canvas_, moveRight, fw, std::min(fh, (fh * 2) / 3));
                    }
                    p.fillRect(moveRight, moveTop, fw - moveRight, prepend, rightSidebarBg_);
                }
                // 3. Draw newly revealed moving band above the previous canvas top
                p.drawImage(moveLeft, moveTop, frame, moveLeft, moveTop, moveW, prepend);
                // 4. Re-attach current fixed top header cleanly at y=0
                if (moveTop > 0) {
                    p.drawImage(0, 0, frame, 0, 0, fw, moveTop);
                }
                p.end();

                canvas_ = next;
                lastViewportOffset_ = 0;
                lastFrame_ = frame.copy();
                lastFrame_.setDevicePixelRatio(1.0);
                lastFrameHash_ = curHash;
                hasLastHash_ = true;
                ++frameCount_;
                qInfo().noquote() << QString("[stitch] accepted method=%1 prepend=%2 matched=%3 nonBlank=%4 ratio=%5")
                                         .arg(tag).arg(prepend).arg(matched).arg(nonBlank).arg(matchScore, 0, 'f', 3);
                return {true, QString("已拼接 %1 帧 (%2×%3)").arg(frameCount_).arg(canvas_.width()).arg(canvas_.height())};
            };

            RowSigResult rsUp = findVerticalCanvasYByRowSig(upCanvasBand, frameBand);
            if (rsUp.nonBlank >= 12 && rsUp.ratio >= 0.85) {
                const int maxInsideY = std::max(0, upCanvasBand.height() - frameBand.height());
                if (rsUp.canvasY >= 0 && rsUp.canvasY <= maxInsideY) {
                    qInfo().noquote() << QString("[stitch] inside-canvas method=rowsig-up canvasY=%1 matched=%2 nonBlank=%3 ratio=%4")
                                             .arg(rsUp.canvasY).arg(rsUp.matched).arg(rsUp.nonBlank).arg(rsUp.ratio, 0, 'f', 3);
                    lastFrame_ = frame.copy();
                    lastFrame_.setDevicePixelRatio(1.0);
                    lastFrameHash_ = curHash;
                    hasLastHash_ = true;
                    lastViewportOffset_ = rsUp.canvasY;
                    return {false, "已在当前长图范围内"};
                }
                if (rsUp.canvasY < 0) {
                    return handleUpwardPrepend(-rsUp.canvasY, "rowsig-prepend", rsUp.ratio, rsUp.matched, rsUp.nonBlank);
                }
            }

            // Fast row-profile MAD/NCC fallback across full canvas range [-(fh-minOv), ch-minOv]
            // Handles fractional DPR (e.g. 1.3002x), Chrome smooth-scroll anti-aliasing, and
            // downward/inside-canvas/upward scrolls symmetrically when exact rowsig misses.
            ProfileMatchResult pm = findVerticalCanvasYByProfileMad(upCanvasBand, frameBand);
            if (pm.valid) {
                const int maxInsideY = std::max(0, upCanvasBand.height() - frameBand.height());
                if (pm.canvasY >= 0 && pm.canvasY <= maxInsideY) {
                    qInfo().noquote() << QString("[stitch] inside-canvas method=mad-up canvasY=%1 overlap=%2 ncc=%3 mad=%4")
                                             .arg(pm.canvasY).arg(pm.overlap).arg(pm.ncc, 0, 'f', 3).arg(pm.mad, 0, 'f', 2);
                    lastFrame_ = frame.copy();
                    lastFrame_.setDevicePixelRatio(1.0);
                    lastFrameHash_ = curHash;
                    hasLastHash_ = true;
                    lastViewportOffset_ = pm.canvasY;
                    return {false, "已在当前长图范围内"};
                }
                if (pm.canvasY < 0) {
                    return handleUpwardPrepend(-pm.canvasY, "mad-prepend", pm.ncc, pm.overlap, pm.overlap);
                }
                const int downShift = pm.canvasY - (upCanvasBand.height() - frameBand.height());
                if (downShift >= 1) {
                    shift = downShift;
                    score = pm.ncc;
                    method = "mad-down";
                }
            }

            if (shift < 1) {
                method = "ncc";
                std::tie(shift, score) = findVerticalShift(canvasBand, frameBand);
            }
        }
        if (shift <= 2 && (moveTop > 0 || moveBot > 0)) {
            moveTop = 0;
            moveBot = 0;
            moveH = fh;
            cbH = canvas_.height();
            canvasBand = canvas_.copy(moveLeft, 0, moveW, cbH);
            frameBand = frame.copy(moveLeft, 0, moveW, fh);
            RowSigResult rs2 = findVerticalShiftByRowSig(canvasBand, frameBand);
            if (rs2.delta == 0 && rs2.nonBlank >= 12 && rs2.ratio >= 0.85) {
                return {false, "画面未变化"};
            }
            if (rs2.delta >= 1 && rs2.nonBlank >= 12 && rs2.ratio >= 0.85) {
                shift = rs2.delta;
                score = rs2.ratio;
                method = "rowsig-fullv";
            } else {
                auto fallback = findVerticalShift(canvasBand, frameBand);
                shift = fallback.first;
                score = fallback.second;
                method = "ncc-fullv";
            }
        }
        // Full-frame fallback ONLY if it achieves high confidence; otherwise sticky sidebars
        // would falsely match at the wrong Y offset and produce overlapping ghost frames.
        if (shift <= 2 && (moveLeft > 0 || moveRight < fw)) {
            QImage fullCanvasBand = canvas_;
            QImage fullFrameBand = frame;
            RowSigResult rsFull = findVerticalShiftByRowSig(fullCanvasBand, fullFrameBand);
            if (rsFull.delta == 0 && rsFull.nonBlank >= 12 && rsFull.ratio >= 0.85) {
                return {false, "画面未变化"};
            }
            if (rsFull.delta >= 1 && rsFull.nonBlank >= 12 && rsFull.ratio >= 0.85) {
                moveLeft = 0;
                moveRight = fw;
                moveW = fw;
                moveTop = 0;
                moveBot = 0;
                moveH = fh;
                cbH = canvas_.height();
                canvasBand = fullCanvasBand;
                frameBand = fullFrameBand;
                shift = rsFull.delta;
                score = rsFull.ratio;
                usedFullFrameFallback = true;
                method = "rowsig-full";
            } else {
                auto fallback = findVerticalShift(fullCanvasBand, fullFrameBand);
                if (fallback.first > 2 && fallback.second >= 0.85) {
                    moveLeft = 0;
                    moveRight = fw;
                    moveW = fw;
                    moveTop = 0;
                    moveBot = 0;
                    moveH = fh;
                    cbH = canvas_.height();
                    canvasBand = fullCanvasBand;
                    frameBand = fullFrameBand;
                    shift = fallback.first;
                    score = fallback.second;
                    usedFullFrameFallback = true;
                    method = "ncc-full";
                }
            }
        }
        if (shift < 1) {
            if (!debugDumpSaved_) {
                debugDumpSaved_ = true;
                canvas_.save("/tmp/fanpin_dbg_f1.png");
                frame.save("/tmp/fanpin_dbg_f2.png");
                qInfo().noquote() << QString("[stitch] saved debug frames /tmp/fanpin_dbg_f1.png (%1x%2) & /tmp/fanpin_dbg_f2.png (%3x%4)")
                                         .arg(canvas_.width()).arg(canvas_.height())
                                         .arg(frame.width()).arg(frame.height());
            }
            return {false, QString("匹配度不足 (%1)，请稍慢滚动").arg(score, 0, 'f', 2)};
        }
        qInfo().noquote() << QString("[stitch] accepted method=%1 shift=%2 score=%3")
                                 .arg(method).arg(shift).arg(score, 0, 'f', 3);

        // Only commit active moving column span from genuine cropped matches (never from fallback).
        if (!usedFullFrameFallback) {
            if (!hasMoveCols_) {
                activeMoveLeft_ = moveLeft;
                activeMoveRight_ = moveRight;
                hasMoveCols_ = true;
            } else {
                // Only widen when the newly included region genuinely shows strong motion.
                if (moveLeft < activeMoveLeft_ && colChangedFrac[(moveLeft + activeMoveLeft_) / 2] > 0.25) {
                    activeMoveLeft_ = moveLeft;
                }
                if (moveRight > activeMoveRight_ && colChangedFrac[(moveRight + activeMoveRight_) / 2] > 0.25) {
                    activeMoveRight_ = moveRight;
                }
            }
        }
        const bool hasLeftSidebar = (moveLeft >= 48);
        const bool hasRightSidebar = (fw - moveRight >= 48);

        // Step 3: Pick lowest-error seam in upper-middle of overlap to erase floating bottom buttons!
        const int seamR = findBestSeamRow(canvasBand, frameBand, shift);
        const int canvasCutY = std::clamp((cbH - moveH + shift) + seamR, 0, cbH);
        const int drawH = (cbH + shift) - canvasCutY;
        const int srcStartY = moveTop + (moveH - drawH);

        const int newH = cbH + shift + moveBot;
        QImage next(fw, newH, QImage::Format_RGB888);
        next.setDevicePixelRatio(1.0);
        next.fill(Qt::white);

        QPainter p(&next);
        // 1. Preserve existing canvas above the bottom footer
        p.drawImage(0, 0, canvas_, 0, 0, fw, cbH);

        // Record clean sidebar termination & sample background ONCE from mid-height (never from dark taskbar!)
        if (sidebarContentBottomY_ == 0) {
            sidebarContentBottomY_ = std::max(fh / 2, fh - std::max(moveBot, 48));
        }
        if (hasLeftSidebar && !leftSidebarBg_.isValid()) {
            leftSidebarBg_ = sampleSidebarBgColor(canvas_, 0, moveLeft, std::min(sidebarContentBottomY_, (fh * 2) / 3));
        }
        if (hasRightSidebar && !rightSidebarBg_.isValid()) {
            rightSidebarBg_ = sampleSidebarBgColor(canvas_, moveRight, fw, std::min(sidebarContentBottomY_, (fh * 2) / 3));
        }

        // 2. Keep static sidebars clean from sidebarContentBottomY_ down to cbH + shift
        //    (erases any leftover previous-frame footer avatars/taskbar slivers when moveBot fluctuates!)
        const int clearStartY = std::min(sidebarContentBottomY_, std::max(0, canvas_.height() - std::max(lastFooterH_, moveBot)));
        if (hasLeftSidebar && cbH + shift > clearStartY) {
            p.fillRect(0, clearStartY, moveLeft, (cbH + shift) - clearStartY, leftSidebarBg_);
        }
        if (hasRightSidebar && cbH + shift > clearStartY) {
            p.fillRect(moveRight, clearStartY, fw - moveRight, (cbH + shift) - clearStartY, rightSidebarBg_);
        }

        // 3. Draw moving band from the optimal mid-overlap seam downward (erasing prior floating ↓ buttons!)
        p.drawImage(moveLeft, canvasCutY, frame, moveLeft, srcStartY, moveW, drawH);

        // 4. Re-attach current bottom footer / taskbar cleanly at the very bottom
        if (moveBot > 0) {
            p.drawImage(0, cbH + shift, frame, 0, fh - moveBot, fw, moveBot);
        }
        p.end();

        canvas_ = next;
        lastFooterH_ = moveBot;
        lastViewportOffset_ = std::max(0, canvas_.height() - fh);
    } else {
        // Horizontal stitching
        double totalDiff = 0.0;
        for (int y = 0; y < fh; y += 2) {
            const uchar* a = frame.constScanLine(y);
            const uchar* b = lastFrame_.constScanLine(y);
            double s = 0.0;
            int n = 0;
            for (int x = 0; x < fw * 3; x += 6) {
                s += std::abs(static_cast<int>(a[x]) - static_cast<int>(b[x]));
                ++n;
            }
            totalDiff += (n > 0) ? (s / n) : 0.0;
        }
        if ((totalDiff / std::max(1, fh / 2)) < 0.8) {
            return {false, "画面未变化"};
        }
        if (canvas_.width() >= maxDimension_) {
            return {false, "已达到最大拼接宽度"};
        }
        QTransform tr;
        tr.rotate(90);
        QImage cRot = canvas_.transformed(tr);
        QImage fRot = frame.transformed(tr);
        cRot.setDevicePixelRatio(1.0);
        fRot.setDevicePixelRatio(1.0);
        auto [shift, score] = findVerticalShift(cRot, fRot);
        if (shift <= 2) {
            return {false, QString("匹配度不足 (%1)，请稍慢滚动").arg(score, 0, 'f', 2)};
        }
        QImage next(canvas_.width() + shift, canvas_.height(), QImage::Format_RGB888);
        next.setDevicePixelRatio(1.0);
        next.fill(Qt::white);
        QPainter p(&next);
        p.drawImage(0, 0, canvas_);
        p.drawImage(canvas_.width(), 0, frame, frame.width() - shift, 0, shift, frame.height());
        p.end();
        canvas_ = next;
        lastViewportOffset_ = std::max(0, canvas_.width() - fw);
    }

    lastFrame_ = frame.copy();
    lastFrame_.setDevicePixelRatio(1.0);
    lastFrameHash_ = curHash;
    hasLastHash_ = true;
    ++frameCount_;
    return {true, QString("已拼接 %1 帧 (%2×%3)").arg(frameCount_).arg(canvas_.width()).arg(canvas_.height())};
}

bool LongScreenshotStitcher::cropBeforeCurrent() {
    if (canvas_.isNull() || lastViewportOffset_ <= 0) return false;
    if (vertical_) {
        canvas_ = canvas_.copy(0, lastViewportOffset_, canvas_.width(), canvas_.height() - lastViewportOffset_);
    } else {
        canvas_ = canvas_.copy(lastViewportOffset_, 0, canvas_.width() - lastViewportOffset_, canvas_.height());
    }
    canvas_.setDevicePixelRatio(1.0);
    lastViewportOffset_ = 0;
    return true;
}

bool LongScreenshotStitcher::cropAfterCurrent() {
    if (canvas_.isNull() || lastFrame_.isNull()) return false;
    if (vertical_) {
        int end = std::min(canvas_.height(), lastViewportOffset_ + lastFrame_.height());
        canvas_ = canvas_.copy(0, 0, canvas_.width(), end);
    } else {
        int end = std::min(canvas_.width(), lastViewportOffset_ + lastFrame_.width());
        canvas_ = canvas_.copy(0, 0, end, canvas_.height());
    }
    canvas_.setDevicePixelRatio(1.0);
    return true;
}

LongScreenshotStitcher::RowSigResult LongScreenshotStitcher::findVerticalShiftByRowSig(
    const QImage& canvas, const QImage& frame) {
    RowSigResult best;
    const int fh = frame.height();
    const int fw = frame.width();
    const int ch = canvas.height();
    if (fw != canvas.width() || fh < 36 || ch < 36) return best;

    const int mx = std::max(0, static_cast<int>(fw * 0.02));
    const int x1 = mx;
    const int x2 = std::max(mx + 16, fw - mx);
    const int xStep = std::max(1, (x2 - x1) / 320);

    const int searchH = std::min(ch, fh);
    const int searchTop = ch - searchH;

    auto computeRowSigs = [&](const QImage& img, int yStart, int height,
                              std::vector<uint64_t>& hashes,
                              std::vector<uint8_t>& isBlank) {
        hashes.assign(static_cast<size_t>(height), 0);
        isBlank.assign(static_cast<size_t>(height), 1);
        for (int i = 0; i < height; ++i) {
            const uchar* row = img.constScanLine(yStart + i);
            uint64_t h = 14695981039346656037ULL;
            int minL = 255, maxL = 0;
            for (int x = x1; x < x2; x += xStep) {
                const int idx = x * 3;
                const int r = row[idx];
                const int g = row[idx + 1];
                const int b = row[idx + 2];
                const int lum = (r * 3 + g * 6 + b) / 10;
                if (lum < minL) minL = lum;
                if (lum > maxL) maxL = lum;
                uint32_t q = (static_cast<uint32_t>(r >> 3) << 10) |
                             (static_cast<uint32_t>(g >> 3) << 5) |
                             static_cast<uint32_t>(b >> 3);
                h ^= q;
                h *= 1099511628211ULL;
            }
            hashes[static_cast<size_t>(i)] = h;
            // Ignore pure-white / flat uniform background rows
            isBlank[static_cast<size_t>(i)] = ((maxL - minL) <= 8) ? 1 : 0;
        }
    };

    std::vector<uint64_t> sHash, fHash;
    std::vector<uint8_t> sBlank, fBlank;
    computeRowSigs(canvas, searchTop, searchH, sHash, sBlank);
    computeRowSigs(frame, 0, fh, fHash, fBlank);

    const int minOverlap = std::clamp(fh / 8, 28, 80);
    const int maxDelta = fh - minOverlap;
    if (maxDelta < 0) return best;

    for (int delta = 0; delta <= maxDelta; ++delta) {
        const int baseOffset = searchH - fh + delta;
        const int rStart = std::max(0, -baseOffset);
        const int rEnd = std::min(fh, searchH - baseOffset);
        if (rEnd - rStart < minOverlap) continue;

        int matched = 0;
        int nonBlank = 0;
        for (int r = rStart; r < rEnd; ++r) {
            const int sy = baseOffset + r;
            if (fBlank[static_cast<size_t>(r)] && sBlank[static_cast<size_t>(sy)]) continue;
            ++nonBlank;
            if (fHash[static_cast<size_t>(r)] == sHash[static_cast<size_t>(sy)]) {
                ++matched;
            }
        }
        if (nonBlank < 12) continue;
        const double ratio = static_cast<double>(matched) / static_cast<double>(nonBlank);
        if (delta == 0 && ratio >= 0.85) {
            return RowSigResult{0, searchTop, matched, nonBlank, ratio};
        }
        if (ratio > best.ratio || (std::abs(ratio - best.ratio) <= 1e-6 && matched > best.matched)) {
            best = RowSigResult{delta, searchTop + delta, matched, nonBlank, ratio};
        }
    }
    return best;
}

LongScreenshotStitcher::RowSigResult LongScreenshotStitcher::findVerticalCanvasYByRowSig(
    const QImage& canvas, const QImage& frame) {
    RowSigResult best;
    const int fh = frame.height();
    const int fw = frame.width();
    const int ch = canvas.height();
    if (fw != canvas.width() || fh < 36 || ch < 36) return best;

    const int mx = std::max(0, static_cast<int>(fw * 0.02));
    const int x1 = mx;
    const int x2 = std::max(mx + 16, fw - mx);
    const int xStep = std::max(1, (x2 - x1) / 320);

    auto computeRowSigs = [&](const QImage& img,
                              std::vector<uint64_t>& hashes,
                              std::vector<uint8_t>& isBlank) {
        const int height = img.height();
        hashes.assign(static_cast<size_t>(height), 0);
        isBlank.assign(static_cast<size_t>(height), 1);
        for (int i = 0; i < height; ++i) {
            const uchar* row = img.constScanLine(i);
            uint64_t h = 14695981039346656037ULL;
            int minL = 255, maxL = 0;
            for (int x = x1; x < x2; x += xStep) {
                const int idx = x * 3;
                const int r = row[idx];
                const int g = row[idx + 1];
                const int b = row[idx + 2];
                const int lum = (r * 3 + g * 6 + b) / 10;
                if (lum < minL) minL = lum;
                if (lum > maxL) maxL = lum;
                uint32_t q = (static_cast<uint32_t>(r >> 3) << 10) |
                             (static_cast<uint32_t>(g >> 3) << 5) |
                             static_cast<uint32_t>(b >> 3);
                h ^= q;
                h *= 1099511628211ULL;
            }
            hashes[static_cast<size_t>(i)] = h;
            isBlank[static_cast<size_t>(i)] = ((maxL - minL) <= 8) ? 1 : 0;
        }
    };

    std::vector<uint64_t> cHash, fHash;
    std::vector<uint8_t> cBlank, fBlank;
    computeRowSigs(canvas, cHash, cBlank);
    computeRowSigs(frame, fHash, fBlank);

    const int minOverlap = std::clamp(fh / 8, 28, 80);
    const int minY0 = -(fh - minOverlap);
    const int maxY0 = std::max(0, ch - fh);

    auto evalY0 = [&](int y0, int rStep) -> RowSigResult {
        RowSigResult res;
        res.canvasY = y0;
        const int rStart = std::max(0, -y0);
        const int rEnd = std::min(fh, ch - y0);
        if (rEnd - rStart < minOverlap) return res;
        int matched = 0;
        int nonBlank = 0;
        for (int r = rStart; r < rEnd; r += rStep) {
            const int cy = y0 + r;
            if (fBlank[static_cast<size_t>(r)] && cBlank[static_cast<size_t>(cy)]) continue;
            ++nonBlank;
            if (fHash[static_cast<size_t>(r)] == cHash[static_cast<size_t>(cy)]) {
                ++matched;
            }
        }
        if (nonBlank < 12) return res;
        res.matched = matched;
        res.nonBlank = nonBlank;
        res.ratio = static_cast<double>(matched) / static_cast<double>(nonBlank);
        return res;
    };

    // Fast coarse scan (2px overlap stride on tall canvases), then exact 1px refinement around best
    const int coarseStep = (ch > 3000) ? 4 : 2;
    for (int y0 = minY0; y0 <= maxY0; ++y0) {
        RowSigResult r = evalY0(y0, coarseStep);
        if (r.nonBlank < 12) continue;
        if (r.ratio > best.ratio || (std::abs(r.ratio - best.ratio) <= 1e-6 && r.matched > best.matched)) {
            best = r;
        }
    }
    if (best.nonBlank >= 12) {
        const int centerY = best.canvasY;
        RowSigResult exactBest;
        for (int y0 = std::max(minY0, centerY - 2); y0 <= std::min(maxY0, centerY + 2); ++y0) {
            RowSigResult r = evalY0(y0, 1);
            if (r.nonBlank < 12) continue;
            if (r.ratio > exactBest.ratio || (std::abs(r.ratio - exactBest.ratio) <= 1e-6 && r.matched > exactBest.matched)) {
                exactBest = r;
            }
        }
        if (exactBest.nonBlank >= 12) best = exactBest;
    }
    return best;
}

LongScreenshotStitcher::ProfileMatchResult LongScreenshotStitcher::findVerticalCanvasYByProfileMad(
    const QImage& canvas, const QImage& frame) {
    ProfileMatchResult result;
    const int fh = frame.height();
    const int fw = frame.width();
    const int ch = canvas.height();
    if (fw != canvas.width() || fh < 36 || ch < 36) return result;

    const int mx = std::max(0, static_cast<int>(fw * 0.04));
    const int x1 = mx;
    const int x2 = std::max(mx + 16, fw - mx);
    const int tw = x2 - x1;

    QImage cGray = canvas.copy(x1, 0, tw, ch).convertToFormat(QImage::Format_Grayscale8);
    QImage fGray = frame.copy(x1, 0, tw, fh).convertToFormat(QImage::Format_Grayscale8);

    constexpr int kBins = 16;
    auto buildRowStats = [&](const QImage& img, std::vector<float>& prof, std::vector<float>& rowStd) {
        const int h = img.height();
        const int w = img.width();
        prof.assign(static_cast<size_t>(h) * kBins, 0.0f);
        rowStd.assign(static_cast<size_t>(h), 0.0f);
        for (int y = 0; y < h; ++y) {
            const uchar* row = img.constScanLine(y);
            double sum = 0.0, sumSq = 0.0;
            int cnt = 0;
            for (int x = 0; x < w; x += 4) {
                const double v = row[x];
                sum += v;
                sumSq += v * v;
                ++cnt;
            }
            const double mean = sum / std::max(1, cnt);
            const double var = std::max(0.0, (sumSq / std::max(1, cnt)) - mean * mean);
            rowStd[static_cast<size_t>(y)] = static_cast<float>(std::sqrt(var));

            float* p = prof.data() + static_cast<size_t>(y) * kBins;
            for (int b = 0; b < kBins; ++b) {
                const int bx0 = (b * w) / kBins;
                const int bx1 = std::max(bx0 + 1, ((b + 1) * w) / kBins);
                int bSum = 0, bCnt = 0;
                for (int x = bx0; x < bx1; x += 4) {
                    bSum += row[x];
                    ++bCnt;
                }
                p[b] = static_cast<float>(bSum) / std::max(1, bCnt);
            }
        }
    };

    std::vector<float> cProf, cStd, fProf, fStd;
    buildRowStats(cGray, cProf, cStd);
    buildRowStats(fGray, fProf, fStd);

    const int minOverlap = std::clamp(fh / 8, 28, 80);
    const int minY0 = -(fh - minOverlap);
    const int maxY0 = ch - minOverlap;
    if (maxY0 < minY0) return result;

    struct Cand {
        int y0;
        double err;
    };
    std::vector<Cand> cands;
    cands.reserve((maxY0 - minY0) / 2 + 2);

    for (int y0 = minY0; y0 <= maxY0; y0 += 2) {
        const int rStart = std::max(0, -y0);
        const int rEnd = std::min(fh, ch - y0);
        const int ov = rEnd - rStart;
        if (ov < minOverlap) continue;

        const int rStep = std::max(2, ov / 36);
        std::vector<double> rowErrs;
        rowErrs.reserve(40);
        int textured = 0;
        for (int r = rStart; r < rEnd; r += rStep) {
            const int cy = y0 + r;
            if (fStd[static_cast<size_t>(r)] <= 4.0f && cStd[static_cast<size_t>(cy)] <= 4.0f) continue;
            ++textured;
            const float* fp = fProf.data() + static_cast<size_t>(r) * kBins;
            const float* cp = cProf.data() + static_cast<size_t>(cy) * kBins;
            double e = 0.0;
            for (int b = 0; b < kBins; ++b) {
                e += std::abs(fp[b] - cp[b]);
            }
            rowErrs.push_back(e / kBins);
        }
        if (textured < 4) continue;
        std::sort(rowErrs.begin(), rowErrs.end());
        const size_t keep = std::max<size_t>(3, (rowErrs.size() * 85) / 100);
        double avgErr = 0.0;
        for (size_t i = 0; i < keep; ++i) avgErr += rowErrs[i];
        avgErr /= static_cast<double>(keep);
        cands.push_back({y0, avgErr});
    }
    if (cands.empty()) return result;

    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.err < b.err; });
    std::vector<int> topY0s;
    for (const auto& c : cands) {
        bool near = false;
        for (int existing : topY0s) {
            if (std::abs(existing - c.y0) < 6) {
                near = true;
                break;
            }
        }
        if (!near) {
            topY0s.push_back(c.y0);
            if (topY0s.size() >= 8) break;
        }
    }

    const int colStep = std::max(2, tw / 120);
    ProfileMatchResult best;
    best.ncc = -1.0;

    auto evalExact = [&](int y0) -> ProfileMatchResult {
        ProfileMatchResult r;
        r.canvasY = y0;
        const int rStart = std::max(0, -y0);
        const int rEnd = std::min(fh, ch - y0);
        const int ov = rEnd - rStart;
        if (ov < minOverlap) return r;
        r.overlap = ov;

        const int step = std::max(1, ov / 48);
        std::vector<int> rows;
        for (int rowY = rStart; rowY < rEnd; rowY += step) {
            const int cy = y0 + rowY;
            if (fStd[static_cast<size_t>(rowY)] > 4.0f || cStd[static_cast<size_t>(cy)] > 4.0f) {
                rows.push_back(rowY);
            }
        }
        if (rows.size() < 3) return r;

        struct RowMetric {
            int rowY;
            double mad;
        };
        std::vector<RowMetric> metrics;
        metrics.reserve(rows.size());
        for (int rowY : rows) {
            const uchar* fr = fGray.constScanLine(rowY);
            const uchar* cr = cGray.constScanLine(y0 + rowY);
            double mad = 0.0;
            int cnt = 0;
            for (int x = 0; x < tw; x += colStep) {
                mad += std::abs(static_cast<int>(fr[x]) - static_cast<int>(cr[x]));
                ++cnt;
            }
            metrics.push_back({rowY, mad / std::max(1, cnt)});
        }
        std::sort(metrics.begin(), metrics.end(),
                  [](const RowMetric& a, const RowMetric& b) { return a.mad < b.mad; });
        const size_t keep = std::max<size_t>(3, (metrics.size() * 85) / 100);

        double sumF = 0.0, sumC = 0.0, totalMad = 0.0;
        int totalCnt = 0;
        for (size_t i = 0; i < keep; ++i) {
            const int rowY = metrics[i].rowY;
            totalMad += metrics[i].mad;
            const uchar* fr = fGray.constScanLine(rowY);
            const uchar* cr = cGray.constScanLine(y0 + rowY);
            for (int x = 0; x < tw; x += colStep) {
                sumF += fr[x];
                sumC += cr[x];
                ++totalCnt;
            }
        }
        if (totalCnt < 32) return r;
        const double meanF = sumF / totalCnt;
        const double meanC = sumC / totalCnt;
        const double avgMad = totalMad / static_cast<double>(keep);

        double dot = 0.0, normF = 0.0, normC = 0.0;
        for (size_t i = 0; i < keep; ++i) {
            const int rowY = metrics[i].rowY;
            const uchar* fr = fGray.constScanLine(rowY);
            const uchar* cr = cGray.constScanLine(y0 + rowY);
            for (int x = 0; x < tw; x += colStep) {
                const double df = fr[x] - meanF;
                const double dc = cr[x] - meanC;
                dot += df * dc;
                normF += df * df;
                normC += dc * dc;
            }
        }
        const double denom = std::sqrt(normF * normC);
        r.ncc = (denom > 1e-4) ? (dot / denom) : 0.0;
        r.mad = avgMad;
        r.valid = (r.ncc >= 0.72 && r.mad <= 12.0) || (r.ncc >= 0.58 && r.mad <= 8.0);
        return r;
    };

    for (int baseY0 : topY0s) {
        for (int y0 = std::max(minY0, baseY0 - 2); y0 <= std::min(maxY0, baseY0 + 2); ++y0) {
            ProfileMatchResult r = evalExact(y0);
            if (!r.valid) continue;
            if (!best.valid || r.ncc > best.ncc + 0.005 ||
                (std::abs(r.ncc - best.ncc) <= 0.005 && r.mad < best.mad)) {
                best = r;
            }
        }
    }
    return best;
}

std::pair<int, double> LongScreenshotStitcher::findVerticalShift(const QImage& canvas, const QImage& frame) {
    const int fh = frame.height();
    const int fw = frame.width();
    const int ch = canvas.height();
    if (fw != canvas.width() || fh < 36 || ch < 36) return {0, 0.0};

    // Ignore left/right 4% margins (scrollbars / pane borders)
    const int mx = std::max(0, static_cast<int>(fw * 0.04));
    const int x1 = mx;
    const int x2 = std::max(mx + 16, fw - mx);
    const int tw = x2 - x1;

    const int searchH = std::min(ch, fh);
    const int searchTop = ch - searchH;
    QImage searchGray = canvas.copy(x1, searchTop, tw, searchH).convertToFormat(QImage::Format_Grayscale8);
    QImage frameGray = frame.copy(x1, 0, tw, fh).convertToFormat(QImage::Format_Grayscale8);

    // Stage 1: 64-bin fine horizontal signatures + per-row pixel std-dev
    constexpr int kBins = 64;
    auto buildRowStats = [&](const QImage& img, std::vector<uint8_t>& prof, std::vector<float>& rowStd) {
        const int h = img.height();
        const int w = img.width();
        prof.assign(static_cast<size_t>(h) * kBins, 0);
        rowStd.assign(static_cast<size_t>(h), 0.0f);
        for (int y = 0; y < h; ++y) {
            const uchar* row = img.constScanLine(y);
            double sum = 0.0, sumSq = 0.0;
            int cnt = 0;
            for (int x = 0; x < w; x += 3) {
                double v = row[x];
                sum += v;
                sumSq += v * v;
                ++cnt;
            }
            double mean = sum / std::max(1, cnt);
            double var = std::max(0.0, (sumSq / std::max(1, cnt)) - mean * mean);
            rowStd[y] = static_cast<float>(std::sqrt(var));

            uint8_t* p = prof.data() + static_cast<size_t>(y) * kBins;
            for (int b = 0; b < kBins; ++b) {
                int bx0 = (b * w) / kBins;
                int bx1 = std::max(bx0 + 1, ((b + 1) * w) / kBins);
                int bSum = 0, bCnt = 0;
                for (int x = bx0; x < bx1; x += 2) {
                    bSum += row[x];
                    ++bCnt;
                }
                p[b] = static_cast<uint8_t>(bSum / std::max(1, bCnt));
            }
        }
    };

    std::vector<uint8_t> sProf, fProf;
    std::vector<float> sStd, fStd;
    buildRowStats(searchGray, sProf, sStd);
    buildRowStats(frameGray, fProf, fStd);

    // Stage 2: Coarse full-range shift search (4px up to ~85% of viewport height)
    const int minOverlap = std::clamp(fh / 8, 28, 80);
    const int maxDelta = fh - minOverlap;
    if (maxDelta < 4) return {0, 0.0};

    struct Cand {
        int delta;
        double err;
    };
    std::vector<Cand> cands;
    cands.reserve(maxDelta / 2 + 2);

    for (int delta = 4; delta <= maxDelta; delta += 2) {
        const int baseOffset = searchH - fh + delta;
        const int rStart = std::max(0, -baseOffset);
        const int rEnd = std::min(fh, searchH - baseOffset);
        const int ov = rEnd - rStart;
        if (ov < minOverlap) continue;

        const int step = std::max(1, ov / 36);
        std::vector<double> rowErrs;
        rowErrs.reserve(40);
        int texturedCount = 0;
        for (int r = rStart; r < rEnd; r += step) {
            const int sy = baseOffset + r;
            if (fStd[r] <= 4.5f && sStd[sy] <= 4.5f) continue;
            ++texturedCount;
            const uint8_t* fp = fProf.data() + static_cast<size_t>(r) * kBins;
            const uint8_t* sp = sProf.data() + static_cast<size_t>(sy) * kBins;
            int e = 0;
            for (int b = 0; b < kBins; ++b) {
                e += std::abs(static_cast<int>(fp[b]) - static_cast<int>(sp[b]));
            }
            rowErrs.push_back(static_cast<double>(e) / kBins);
        }
        if (texturedCount < 2) continue;

        std::sort(rowErrs.begin(), rowErrs.end());
        size_t keep = std::max<size_t>(3, (rowErrs.size() * 4) / 5);
        double avgErr = 0.0;
        for (size_t i = 0; i < keep; ++i) avgErr += rowErrs[i];
        avgErr /= static_cast<double>(keep);
        cands.push_back({delta, avgErr});
    }

    if (cands.empty()) return {0, 0.0};

    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.err < b.err; });

    std::vector<int> topDeltas;
    for (const auto& c : cands) {
        bool near = false;
        for (int d : topDeltas) {
            if (std::abs(d - c.delta) < 6) {
                near = true;
                break;
            }
        }
        if (!near) {
            topDeltas.push_back(c.delta);
            if (topDeltas.size() >= 16) break;
        }
    }

    // Stage 3: Fine 2D pixel-level verification (+/- 2px) with robust trimmed NCC + MAD
    const int colStep = std::max(2, tw / 160);
    int bestDelta = 0;
    double bestScore = -1.0;
    double bestMad = 999.0;

    auto evaluateDelta = [&](int delta) -> std::pair<double, double> {
        const int baseOffset = searchH - fh + delta;
        const int rStart = std::max(0, -baseOffset);
        const int rEnd = std::min(fh, searchH - baseOffset);
        const int ov = rEnd - rStart;
        if (ov < minOverlap) return {-1.0, 999.0};

        std::vector<int> rows;
        const int step = std::max(1, ov / 56);
        for (int r = rStart; r < rEnd; r += step) {
            const int sy = baseOffset + r;
            if (fStd[r] > 4.5f || sStd[sy] > 4.5f) rows.push_back(r);
        }
        if (rows.size() < 2) return {-1.0, 999.0};

        struct RowMetric {
            int r;
            double mad;
        };
        std::vector<RowMetric> metrics;
        metrics.reserve(rows.size());
        for (int r : rows) {
            const uchar* fr = frameGray.constScanLine(r);
            const uchar* sr = searchGray.constScanLine(baseOffset + r);
            double mad = 0.0;
            int cnt = 0;
            for (int x = 0; x < tw; x += colStep) {
                mad += std::abs(static_cast<int>(fr[x]) - static_cast<int>(sr[x]));
                ++cnt;
            }
            metrics.push_back({r, mad / std::max(1, cnt)});
        }
        std::sort(metrics.begin(), metrics.end(),
                  [](const RowMetric& a, const RowMetric& b) { return a.mad < b.mad; });
        size_t keep = std::max<size_t>(2, (metrics.size() * 85) / 100);

        double sumF = 0.0, sumS = 0.0, totalMad = 0.0;
        int totalCnt = 0;
        for (size_t i = 0; i < keep; ++i) {
            int r = metrics[i].r;
            totalMad += metrics[i].mad;
            const uchar* fr = frameGray.constScanLine(r);
            const uchar* sr = searchGray.constScanLine(baseOffset + r);
            for (int x = 0; x < tw; x += colStep) {
                sumF += fr[x];
                sumS += sr[x];
                ++totalCnt;
            }
        }
        if (totalCnt < 32) return {-1.0, 999.0};
        double meanF = sumF / totalCnt;
        double meanS = sumS / totalCnt;
        double avgMad = totalMad / static_cast<double>(keep);

        double dot = 0.0, normF = 0.0, normS = 0.0;
        for (size_t i = 0; i < keep; ++i) {
            int r = metrics[i].r;
            const uchar* fr = frameGray.constScanLine(r);
            const uchar* sr = searchGray.constScanLine(baseOffset + r);
            for (int x = 0; x < tw; x += colStep) {
                double df = fr[x] - meanF;
                double ds = sr[x] - meanS;
                dot += df * ds;
                normF += df * df;
                normS += ds * ds;
            }
        }
        double denom = std::sqrt(normF * normS);
        double ncc = (denom > 1e-4) ? (dot / denom) : 0.0;
        return {ncc, avgMad};
    };

    for (int baseD : topDeltas) {
        for (int d = std::max(4, baseD - 2); d <= std::min(maxDelta, baseD + 2); ++d) {
            auto [ncc, mad] = evaluateDelta(d);
            if (ncc > bestScore + 0.005 || (std::abs(ncc - bestScore) <= 0.005 && mad < bestMad)) {
                bestScore = ncc;
                bestMad = mad;
                bestDelta = d;
            }
        }
    }

    if (bestDelta < 4 || (bestScore < 0.68 && !(bestScore >= 0.55 && bestMad <= 8.0))) {
        return {0, std::max(0.0, bestScore)};
    }
    return {bestDelta, bestScore};
}

} // namespace fanpin
