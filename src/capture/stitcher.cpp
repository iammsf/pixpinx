#include "capture/stitcher.h"

#include <QPainter>
#include <algorithm>
#include <cmath>
#include <vector>

namespace pixpinx {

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

void LongScreenshotStitcher::reset() {
    canvas_ = QImage();
    lastFrame_ = QImage();
    frameCount_ = 0;
    lastViewportOffset_ = 0;
    hasMoveCols_ = false;
    activeMoveLeft_ = 0;
    activeMoveRight_ = 0;
    sidebarContentBottomY_ = 0;
    lastFooterH_ = 0;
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
        frameCount_ = 1;
        lastViewportOffset_ = 0;
        hasMoveCols_ = false;
        activeMoveLeft_ = 0;
        activeMoveRight_ = frame.width();
        sidebarContentBottomY_ = 0;
        lastFooterH_ = 0;
        leftSidebarBg_ = QColor();
        rightSidebarBg_ = QColor();
        return {true, "已捕获首帧"};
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

        // Step 1: Column-wise diff over the middle vertical band to isolate static sidebars
        const int colY0 = fh / 6;
        const int colY1 = std::max(colY0 + 16, (fh * 5) / 6);
        const int colYStep = std::max(2, (colY1 - colY0) / 80);
        std::vector<double> colDiff(fw, 0.0);
        double maxColDiff = 0.0;
        for (int x = 0; x < fw; ++x) {
            double s = 0.0;
            int n = 0;
            for (int y = colY0; y < colY1; y += colYStep) {
                const uchar* a = frame.constScanLine(y);
                const uchar* b = lastFrame_.constScanLine(y);
                int idx = x * 3;
                s += std::abs(static_cast<int>(a[idx]) - static_cast<int>(b[idx])) +
                     std::abs(static_cast<int>(a[idx + 1]) - static_cast<int>(b[idx + 1])) +
                     std::abs(static_cast<int>(a[idx + 2]) - static_cast<int>(b[idx + 2]));
                n += 3;
            }
            colDiff[x] = (n > 0) ? (s / n) : 0.0;
            if (colDiff[x] > maxColDiff) maxColDiff = colDiff[x];
        }

        // Fast static-frame check across entire frame
        if (maxColDiff < 0.8) {
            return {false, "画面未变化"};
        }

        // Detect contiguous static left/right sidebars (capped at 45% width each, >= 48px)
        int staticLeft = 0;
        while (staticLeft < (fw * 45) / 100 && colDiff[staticLeft] < 1.0) ++staticLeft;
        int staticRight = 0;
        while (staticRight < (fw * 45) / 100 && colDiff[fw - 1 - staticRight] < 1.0) ++staticRight;

        int detLeft = (staticLeft >= 48) ? staticLeft : 0;
        int detRight = (staticRight >= 48) ? (fw - staticRight) : fw;
        if (detRight - detLeft < std::max(160, fw / 3)) {
            detLeft = 0;
            detRight = fw;
        }

        int moveLeft = hasMoveCols_ ? std::min(activeMoveLeft_, detLeft) : detLeft;
        int moveRight = hasMoveCols_ ? std::max(activeMoveRight_, detRight) : detRight;
        int moveW = moveRight - moveLeft;

        // Step 2: Row-wise diff STRICTLY inside [moveLeft, moveRight) to detect fixed headers/footers
        std::vector<double> rowDiff(fh, 0.0);
        double totalDiff = 0.0;
        for (int y = 0; y < fh; ++y) {
            const uchar* a = frame.constScanLine(y);
            const uchar* b = lastFrame_.constScanLine(y);
            double s = 0.0;
            int n = 0;
            for (int x = moveLeft; x < moveRight; x += 2) {
                int idx = x * 3;
                s += std::abs(static_cast<int>(a[idx]) - static_cast<int>(b[idx]));
                ++n;
            }
            rowDiff[y] = (n > 0) ? (s / n) : 0.0;
            totalDiff += rowDiff[y];
        }
        if ((totalDiff / std::max(1, fh)) < 0.8) {
            return {false, "画面未变化"};
        }

        int staticTop = 0;
        while (staticTop < fh / 3 && rowDiff[staticTop] < 1.2) ++staticTop;
        int staticBot = 0;
        while (staticBot < fh / 3 && rowDiff[fh - 1 - staticBot] < 1.2) ++staticBot;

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

        auto [shift, score] = findVerticalShift(canvasBand, frameBand);
        if (shift <= 2 && (moveTop > 0 || moveBot > 0)) {
            moveTop = 0;
            moveBot = 0;
            moveH = fh;
            cbH = canvas_.height();
            canvasBand = canvas_.copy(moveLeft, 0, moveW, cbH);
            frameBand = frame.copy(moveLeft, 0, moveW, fh);
            auto fallback = findVerticalShift(canvasBand, frameBand);
            shift = fallback.first;
            score = fallback.second;
        }
        // Full-frame fallback if sidebar crop was too tight on sparse pages
        if (shift <= 2 && (moveLeft > 0 || moveRight < fw)) {
            moveLeft = 0;
            moveRight = fw;
            moveW = fw;
            moveTop = 0;
            moveBot = 0;
            moveH = fh;
            cbH = canvas_.height();
            canvasBand = canvas_;
            frameBand = frame;
            auto fallback = findVerticalShift(canvasBand, frameBand);
            shift = fallback.first;
            score = fallback.second;
        }
        if (shift <= 2) {
            return {false, QString("匹配度不足 (%1)，请稍慢滚动").arg(score, 0, 'f', 2)};
        }

        // Only commit active moving column span AFTER a frame successfully matches!
        if (!hasMoveCols_) {
            activeMoveLeft_ = moveLeft;
            activeMoveRight_ = moveRight;
            hasMoveCols_ = true;
        } else {
            activeMoveLeft_ = std::min(activeMoveLeft_, moveLeft);
            activeMoveRight_ = std::max(activeMoveRight_, moveRight);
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

} // namespace pixpinx
