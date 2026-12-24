#pragma once

#include <QImage>
#include <QPoint>
#include <QRect>
#include <QString>
#include <cstdint>
#include <vector>

namespace fanpin {

struct WindowRect {
    QRect rect; // Logical Qt desktop coordinates
    QString title;
    uint64_t windowId = 0;
};

class X11WindowDetector {
public:
    void refresh(uint64_t excludeWindowId = 0, double dpr = 1.0);
    std::vector<WindowRect> windows() const { return cached_; }
    const WindowRect* windowAt(const QPoint& globalLogicalPos) const;

private:
    std::vector<WindowRect> cached_;
};

double getPrimaryDevicePixelRatio();
QRect getVirtualDesktopGeometry();
QImage captureVirtualDesktop(QRect* outLogicalGeom = nullptr, double* outDpr = nullptr);
QImage captureScreenRegion(const QRect& globalLogicalRect);
// Zero-flicker XComposite layered capture: composites every visible X11 window
// from bottom to top while skipping ALL windows owned by FanPin itself (same PID).
QImage captureScreenRegionExcludingSelf(const QRect& globalLogicalRect);
bool isWaylandScrollAvailable();
bool sendWaylandScroll(bool vertical = true, int steps = 2);
bool sendX11Scroll(bool vertical = true, int steps = 2);
bool isX11EscapePressed();

} // namespace fanpin
