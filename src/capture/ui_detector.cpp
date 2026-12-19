#include "capture/ui_detector.h"

#include <algorithm>
#include <cmath>
#include <queue>

namespace pixpinx {

void VisualUiDetector::prepare(const QImage& baseImage, double dpr) {
    dpr_ = dpr > 0.1 ? dpr : 1.0;
    if (baseImage.isNull()) {
        sw_ = sh_ = 0;
        gray_.clear();
        edge_.clear();
        return;
    }

    // Downsample to ~0.5x logical resolution for <1ms hover queries
    scaleToSmall_ = 0.5;
    int logW = std::max(1, static_cast<int>(std::lround(baseImage.width() / dpr_)));
    int logH = std::max(1, static_cast<int>(std::lround(baseImage.height() / dpr_)));
    sw_ = std::max(1, static_cast<int>(std::lround(logW * scaleToSmall_)));
    sh_ = std::max(1, static_cast<int>(std::lround(logH * scaleToSmall_)));

    QImage small = baseImage.scaled(sw_, sh_, Qt::IgnoreAspectRatio, Qt::FastTransformation)
                            .convertToFormat(QImage::Format_Grayscale8);

    gray_.assign(sw_ * sh_, 0);
    for (int y = 0; y < sh_; ++y) {
        const uchar* row = small.constScanLine(y);
        std::copy(row, row + sw_, gray_.data() + y * sw_);
    }

    // Compute fast gradient magnitude edge map
    edge_.assign(sw_ * sh_, 0);
    for (int y = 1; y < sh_ - 1; ++y) {
        for (int x = 1; x < sw_ - 1; ++x) {
            int gx = std::abs(int(gray_[y * sw_ + (x + 1)]) - int(gray_[y * sw_ + (x - 1)]));
            int gy = std::abs(int(gray_[(y + 1) * sw_ + x]) - int(gray_[(y - 1) * sw_ + x]));
            int g = gx + gy;
            edge_[y * sw_ + x] = (g >= 24) ? 1 : 0;
        }
    }
}

std::optional<QRect> VisualUiDetector::detectElementAt(const QPoint& localLogicalPos,
                                                       const QRect& parentBoundsLogical) const {
    if (sw_ < 16 || sh_ < 16) return std::nullopt;

    int sx = std::clamp(static_cast<int>(std::lround(localLogicalPos.x() * scaleToSmall_)), 1, sw_ - 2);
    int sy = std::clamp(static_cast<int>(std::lround(localLogicalPos.y() * scaleToSmall_)), 1, sh_ - 2);

    // Clamp search inside parent window bounds
    QRect pBounds = parentBoundsLogical.isEmpty()
                        ? QRect(0, 0, static_cast<int>(sw_ / scaleToSmall_), static_cast<int>(sh_ / scaleToSmall_))
                        : parentBoundsLogical;
    int bx1 = std::clamp(static_cast<int>(std::floor(pBounds.left() * scaleToSmall_)), 0, sw_ - 1);
    int by1 = std::clamp(static_cast<int>(std::floor(pBounds.top() * scaleToSmall_)), 0, sh_ - 1);
    int bx2 = std::clamp(static_cast<int>(std::ceil(pBounds.right() * scaleToSmall_)), 0, sw_ - 1);
    int by2 = std::clamp(static_cast<int>(std::ceil(pBounds.bottom() * scaleToSmall_)), 0, sh_ - 1);
    if (sx < bx1 || sx > bx2 || sy < by1 || sy > by2) return std::nullopt;

    // If cursor is directly on an edge pixel (e.g., text stroke), nudge slightly to find local background seed
    int seedX = sx, seedY = sy;
    if (edge_[sy * sw_ + sx]) {
        bool found = false;
        for (int r = 1; r <= 4 && !found; ++r) {
            for (int dy = -r; dy <= r && !found; ++dy) {
                for (int dx = -r; dx <= r && !found; ++dx) {
                    int nx = sx + dx, ny = sy + dy;
                    if (nx >= bx1 && nx <= bx2 && ny >= by1 && ny <= by2 && !edge_[ny * sw_ + nx]) {
                        seedX = nx;
                        seedY = ny;
                        found = true;
                    }
                }
            }
        }
    }

    const int seedLum = gray_[seedY * sw_ + seedX];
    constexpr int kLumTol = 18;
    const int maxPixels = std::max(500, ((bx2 - bx1 + 1) * (by2 - by1 + 1)) * 88 / 100);

    // Bounded region-growing flood fill for uniform UI surfaces (cards, buttons, dropdowns, modals, tabs)
    std::vector<uint8_t> visited(sw_ * sh_, 0);
    std::queue<std::pair<int, int>> q;
    q.push({seedX, seedY});
    visited[seedY * sw_ + seedX] = 1;

    int minX = seedX, maxX = seedX, minY = seedY, maxY = seedY;
    int count = 0;

    while (!q.empty()) {
        auto [cx, cy] = q.front();
        q.pop();
        minX = std::min(minX, cx);
        maxX = std::max(maxX, cx);
        minY = std::min(minY, cy);
        maxY = std::max(maxY, cy);
        if (++count > maxPixels) {
            return std::nullopt; // Spilled into whole window background
        }

        static const int dx[4] = {-1, 1, 0, 0};
        static const int dy[4] = {0, 0, -1, 1};
        for (int d = 0; d < 4; ++d) {
            int nx = cx + dx[d], ny = cy + dy[d];
            if (nx < bx1 || nx > bx2 || ny < by1 || ny > by2) continue;
            int idx = ny * sw_ + nx;
            if (visited[idx]) continue;
            if (edge_[idx]) continue;
            if (std::abs(int(gray_[idx]) - seedLum) <= kLumTol) {
                visited[idx] = 1;
                q.push({nx, ny});
            }
        }
    }

    int rx = static_cast<int>(std::floor((minX - 1) / scaleToSmall_));
    int ry = static_cast<int>(std::floor((minY - 1) / scaleToSmall_));
    int rw = static_cast<int>(std::ceil((maxX - minX + 3) / scaleToSmall_));
    int rh = static_cast<int>(std::ceil((maxY - minY + 3) / scaleToSmall_));

    // Filter out tiny noise or near-identical full-window rects
    if (rw < 36 || rh < 24) return std::nullopt;
    if (rw > pBounds.width() * 0.92 && rh > pBounds.height() * 0.92) return std::nullopt;
    double aspect = double(std::max(rw, rh)) / double(std::max(1, std::min(rw, rh)));
    if (aspect > 10.0) return std::nullopt; // Reject thin page margin slivers

    // Require crisp rectangular fill ratio (avoid wild irregular background shapes)
    double boxAreaSmall = std::max(1.0, double(maxX - minX + 1) * double(maxY - minY + 1));
    if (count / boxAreaSmall < 0.68) return std::nullopt;

    return QRect(rx, ry, rw, rh).intersected(pBounds);
}

} // namespace pixpinx
