#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <cstdint>
#include <optional>
#include <vector>

namespace pixpinx {

/**
 * Pure C++20 visual UI element detector for browser tabs, modals, cards, buttons, and inputs.
 * Precomputes a 0.5x grayscale + edge map once per screenshot (~15ms), then detects tight UI
 * bounding boxes under the cursor in <1ms.
 */
class VisualUiDetector {
public:
    void prepare(const QImage& baseImage, double dpr = 1.0);
    std::optional<QRect> detectElementAt(const QPoint& localLogicalPos, const QRect& parentBoundsLogical) const;

private:
    int sw_ = 0;
    int sh_ = 0;
    double scaleToSmall_ = 0.5;
    double dpr_ = 1.0;
    std::vector<uint8_t> gray_;
    std::vector<uint8_t> edge_;
};

} // namespace pixpinx
