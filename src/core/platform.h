#pragma once

#include <QImage>
#include <QRect>
#include <QString>

namespace fanpin {

enum class DisplayBackend {
    X11,
    Wayland,
    Offscreen,
    Unknown,
};

struct WaylandCapabilities {
    bool hasPortalScreenshot = false;
    bool hasKwinScreenShot = false;
    bool hasGrim = false;
    bool hasSpectacle = false;
    bool hasWlCopy = false;
    bool hasWfRecorder = false;
};

// Pure helper suitable for unit testing with explicit environment values.
// If all arguments are empty, reads from process environment variables.
DisplayBackend detectSessionBackend(const QString& xdgSessionType = {},
                                    const QString& waylandDisplay = {},
                                    const QString& displayEnv = {},
                                    const QString& qtPlatform = {});

// Returns recommended QT_QPA_PLATFORM value when not already overridden by caller:
// "wayland;xcb" on Wayland sessions, "xcb" on X11 sessions.
QString preferredQtQpaPlatform(const QString& xdgSessionType = {},
                               const QString& waylandDisplay = {},
                               const QString& displayEnv = {},
                               const QString& qtPlatform = {});

bool isWaylandSession();
bool isWaylandRuntime();
bool isX11Runtime();
QString sessionBackendName();

WaylandCapabilities probeWaylandCapabilities();
QString formatWaylandCapabilitiesSummary(const WaylandCapabilities& caps);

// Wayland screenshot capture with ordered backend fallback:
//   1. XDG Desktop Portal (org.freedesktop.portal.Screenshot via QtDBus)
//   2. grim (wlroots compositors: Sway, Hyprland, River, Niri)
//   3. spectacle -b -n -f (KDE Plasma Wayland)
//   4. QScreen::grabWindow(0) last resort (XWayland / virtual platforms)
QImage captureWaylandDesktop(QRect* outLogicalGeom = nullptr,
                             double* outDpr = nullptr,
                             QString* errOut = nullptr,
                             int portalTimeoutMs = 15000);

} // namespace fanpin
