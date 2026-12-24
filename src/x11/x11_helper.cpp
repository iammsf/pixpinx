#include "x11/x11_helper.h"
#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStandardPaths>
#include <sys/stat.h>
#include "core/platform.h"

#include <QDebug>
#include <QGuiApplication>
#include <QPainter>
#include <QPixmap>
#include <QScreen>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <unistd.h>

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XTest.h>
#ifdef FANPIN_USE_XCOMPOSITE
#include <X11/extensions/Xcomposite.h>
#endif
#include <X11/keysym.h>
#undef Bool
#undef None
#undef Status
#undef KeyPress
#undef KeyRelease

namespace fanpin {

namespace {
thread_local bool g_x11ErrorOccurred = false;

int ignoreX11Error(Display*, XErrorEvent*) {
    g_x11ErrorOccurred = true;
    return 0;
}

bool windowBelongsToPid(Display* dpy, Window w, Atom atomPid, uint64_t targetPid, int depth = 0) {
    Atom t = 0;
    int f = 0;
    unsigned long n = 0, ba = 0;
    unsigned char* prop = nullptr;
    if (XGetWindowProperty(dpy, w, atomPid, 0, 1, False, XA_CARDINAL,
                           &t, &f, &n, &ba, &prop) == Success && prop) {
        bool match = (n > 0 && static_cast<uint64_t>(*reinterpret_cast<unsigned long*>(prop)) == targetPid);
        XFree(prop);
        if (match) return true;
    }
    if (depth >= 3) return false;

    Window rootRet = 0, parentRet = 0;
    Window* children = nullptr;
    unsigned int nchildren = 0;
    if (XQueryTree(dpy, w, &rootRet, &parentRet, &children, &nchildren) && children) {
        bool found = false;
        for (unsigned int i = 0; i < nchildren; ++i) {
            if (windowBelongsToPid(dpy, children[i], atomPid, targetPid, depth + 1)) {
                found = true;
                break;
            }
        }
        XFree(children);
        if (found) return true;
    }
    return false;
}
} // namespace

double getPrimaryDevicePixelRatio() {
    if (auto* s = QGuiApplication::primaryScreen()) {
        double dpr = s->devicePixelRatio();
        return dpr > 0.1 ? dpr : 1.0;
    }
    return 1.0;
}

void X11WindowDetector::refresh(uint64_t excludeWindowId, double dpr) {
    cached_.clear();
    if (isWaylandRuntime()) {
        return;
    }
    double invDpr = 1.0 / (dpr > 0.1 ? dpr : 1.0);

    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) {
        return;
    }
    auto prevHandler = XSetErrorHandler(ignoreX11Error);

    Window root = DefaultRootWindow(dpy);
    Atom atomStacking = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
    Atom atomCurDesktop = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
    Atom atomWmDesktop = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
    Atom atomWmState = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom atomHidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
    Atom atomWmName = XInternAtom(dpy, "_NET_WM_NAME", False);
    Atom atomFrameExt = XInternAtom(dpy, "_NET_FRAME_EXTENTS", False);
    Atom atomGtkExt = XInternAtom(dpy, "_GTK_FRAME_EXTENTS", False);

    unsigned long curDesktop = 0;
    {
        Atom actualType;
        int actualFormat;
        unsigned long nitems = 0, bytesAfter = 0;
        unsigned char* prop = nullptr;
        if (XGetWindowProperty(dpy, root, atomCurDesktop, 0, 1, False, AnyPropertyType,
                               &actualType, &actualFormat, &nitems, &bytesAfter, &prop) == Success && prop) {
            if (nitems > 0) curDesktop = *reinterpret_cast<unsigned long*>(prop);
            XFree(prop);
        }
    }

    auto processWindow = [&](Window w) {
        if (excludeWindowId > 0 && static_cast<uint64_t>(w) == excludeWindowId) return;

        XWindowAttributes attrs{};
        if (!XGetWindowAttributes(dpy, w, &attrs) || attrs.map_state != IsViewable || attrs.c_class == InputOnly) {
            return;
        }

        // Skip minimized/hidden windows
        {
            Atom t; int f; unsigned long n = 0, ba = 0; unsigned char* p = nullptr;
            if (XGetWindowProperty(dpy, w, atomWmState, 0, 32, False, XA_ATOM, &t, &f, &n, &ba, &p) == Success && p) {
                auto* atoms = reinterpret_cast<Atom*>(p);
                bool hidden = false;
                for (unsigned long k = 0; k < n; ++k) {
                    if (atoms[k] == atomHidden) { hidden = true; break; }
                }
                XFree(p);
                if (hidden) return;
            }
        }

        // Skip windows on other virtual desktops
        {
            Atom t; int f; unsigned long n = 0, ba = 0; unsigned char* p = nullptr;
            if (XGetWindowProperty(dpy, w, atomWmDesktop, 0, 1, False, AnyPropertyType, &t, &f, &n, &ba, &p) == Success && p) {
                if (n > 0) {
                    unsigned long wDesk = *reinterpret_cast<unsigned long*>(p);
                    if (wDesk != curDesktop && wDesk != 0xFFFFFFFFUL) {
                        XFree(p);
                        return;
                    }
                }
                XFree(p);
            }
        }

        int absX = 0, absY = 0;
        Window child = 0;
        XTranslateCoordinates(dpy, w, root, 0, 0, &absX, &absY, &child);
        int ww = attrs.width;
        int wh = attrs.height;

        // Inset GTK CSD drop-shadow margins if present; otherwise outset server-side WM frame extents
        bool hadGtkExt = false;
        {
            Atom t; int f; unsigned long n = 0, ba = 0; unsigned char* p = nullptr;
            if (XGetWindowProperty(dpy, w, atomGtkExt, 0, 4, False, XA_CARDINAL, &t, &f, &n, &ba, &p) == Success && p) {
                if (n == 4) {
                    auto* ext = reinterpret_cast<unsigned long*>(p);
                    absX += static_cast<int>(ext[0]);
                    absY += static_cast<int>(ext[2]);
                    ww -= static_cast<int>(ext[0] + ext[1]);
                    wh -= static_cast<int>(ext[2] + ext[3]);
                    hadGtkExt = true;
                }
                XFree(p);
            }
        }
        if (!hadGtkExt) {
            Atom t; int f; unsigned long n = 0, ba = 0; unsigned char* p = nullptr;
            if (XGetWindowProperty(dpy, w, atomFrameExt, 0, 4, False, XA_CARDINAL, &t, &f, &n, &ba, &p) == Success && p) {
                if (n == 4) {
                    auto* ext = reinterpret_cast<unsigned long*>(p);
                    absX -= static_cast<int>(ext[0]);
                    absY -= static_cast<int>(ext[2]);
                    ww += static_cast<int>(ext[0] + ext[1]);
                    wh += static_cast<int>(ext[2] + ext[3]);
                }
                XFree(p);
            }
        }

        if (ww < 16 || wh < 16) return;

        int lx = static_cast<int>(std::lround(absX * invDpr));
        int ly = static_cast<int>(std::lround(absY * invDpr));
        int lw = static_cast<int>(std::lround(ww * invDpr));
        int lh = static_cast<int>(std::lround(wh * invDpr));

        QString title;
        {
            Atom t; int f; unsigned long n = 0, ba = 0; unsigned char* p = nullptr;
            if (XGetWindowProperty(dpy, w, atomWmName, 0, 256, False, AnyPropertyType, &t, &f, &n, &ba, &p) == Success && p) {
                title = QString::fromUtf8(reinterpret_cast<const char*>(p));
                XFree(p);
            }
        }

        cached_.push_back(WindowRect{QRect(lx, ly, lw, lh), title, static_cast<uint64_t>(w)});
    };

    Atom actualType;
    int actualFormat;
    unsigned long nitems = 0, bytesAfter = 0;
    unsigned char* prop = nullptr;
    if (XGetWindowProperty(dpy, root, atomStacking, 0, 4096, False, XA_WINDOW,
                           &actualType, &actualFormat, &nitems, &bytesAfter, &prop) == Success && prop) {
        auto* wins = reinterpret_cast<Window*>(prop);
        for (long i = static_cast<long>(nitems) - 1; i >= 0; --i) {
            processWindow(wins[i]);
        }
        XFree(prop);
    }

    XSetErrorHandler(prevHandler);
    XCloseDisplay(dpy);
}

const WindowRect* X11WindowDetector::windowAt(const QPoint& globalLogicalPos) const {
    for (const auto& w : cached_) {
        if (w.rect.contains(globalLogicalPos)) {
            return &w;
        }
    }
    return nullptr;
}

QRect getVirtualDesktopGeometry() {
    auto screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        return QRect(0, 0, 1920, 1080);
    }
    QRect total;
    for (auto* s : screens) {
        total = total.united(s->geometry());
    }
    return total;
}

QImage captureVirtualDesktop(QRect* outLogicalGeom, double* outDpr) {
    if (isWaylandRuntime() || isWaylandSession()) {
        QString err;
        QImage img = captureWaylandDesktop(outLogicalGeom, outDpr, &err);
        if (!img.isNull()) {
            return img;
        }
        qWarning().noquote() << "[capture] captureWaylandDesktop failed:" << err;
        QRect geom = getVirtualDesktopGeometry();
        if (outLogicalGeom) *outLogicalGeom = geom;
        if (outDpr) *outDpr = getPrimaryDevicePixelRatio();
        return QImage(std::max(1, geom.width()), std::max(1, geom.height()), QImage::Format_RGBA8888);
    }
    QRect geom = getVirtualDesktopGeometry();
    double dpr = getPrimaryDevicePixelRatio();
    if (outLogicalGeom) *outLogicalGeom = geom;
    if (outDpr) *outDpr = dpr;
    return captureScreenRegion(geom);
}

QImage captureScreenRegion(const QRect& globalLogicalRect) {
    if (isWaylandRuntime() || isWaylandSession()) {
        QRect deskGeom;
        double dpr = 1.0;
        QImage full = captureWaylandDesktop(&deskGeom, &dpr);
        if (!full.isNull() && globalLogicalRect.width() > 0 && globalLogicalRect.height() > 0) {
            QRect local = globalLogicalRect.translated(-deskGeom.topLeft());
            const double imgDpr = full.devicePixelRatio() > 0.1 ? full.devicePixelRatio() : dpr;
            QRect pxRect(static_cast<int>(std::lround(local.x() * imgDpr)),
                         static_cast<int>(std::lround(local.y() * imgDpr)),
                         std::max(1, static_cast<int>(std::lround(local.width() * imgDpr))),
                         std::max(1, static_cast<int>(std::lround(local.height() * imgDpr))));
            pxRect = pxRect.intersected(full.rect());
            if (!pxRect.isEmpty()) {
                QImage cropped = full.copy(pxRect);
                cropped.setDevicePixelRatio(imgDpr);
                return cropped;
            }
        }
        return QImage(std::max(1, globalLogicalRect.width()), std::max(1, globalLogicalRect.height()), QImage::Format_RGBA8888);
    }
    auto* screen = QGuiApplication::primaryScreen();
    if (!screen || globalLogicalRect.width() <= 0 || globalLogicalRect.height() <= 0) {
        return QImage(std::max(1, globalLogicalRect.width()), std::max(1, globalLogicalRect.height()), QImage::Format_RGB32);
    }
    QPixmap pm = screen->grabWindow(0, globalLogicalRect.x(), globalLogicalRect.y(),
                                    globalLogicalRect.width(), globalLogicalRect.height());
    QImage img = pm.toImage().convertToFormat(QImage::Format_RGBA8888);
    img.setDevicePixelRatio(pm.devicePixelRatio());
    return img;
}

QImage captureScreenRegionExcludingSelf(const QRect& globalLogicalRect) {
    if (isWaylandRuntime() || isWaylandSession()) {
        return captureScreenRegion(globalLogicalRect);
    }
#ifdef FANPIN_USE_XCOMPOSITE
    if (globalLogicalRect.width() <= 0 || globalLogicalRect.height() <= 0) {
        return captureScreenRegion(globalLogicalRect);
    }

    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return captureScreenRegion(globalLogicalRect);

    int compEv = 0, compErr = 0;
    if (!XCompositeQueryExtension(dpy, &compEv, &compErr)) {
        XCloseDisplay(dpy);
        return captureScreenRegion(globalLogicalRect);
    }

    const double dpr = getPrimaryDevicePixelRatio();
    const int rx = static_cast<int>(std::lround(globalLogicalRect.x() * dpr));
    const int ry = static_cast<int>(std::lround(globalLogicalRect.y() * dpr));
    const int rw = std::max(1, static_cast<int>(std::lround(globalLogicalRect.width() * dpr)));
    const int rh = std::max(1, static_cast<int>(std::lround(globalLogicalRect.height() * dpr)));
    const QRect physRegion(rx, ry, rw, rh);

    auto prevHandler = XSetErrorHandler(ignoreX11Error);
    Window root = DefaultRootWindow(dpy);
    Atom atomPid = XInternAtom(dpy, "_NET_WM_PID", False);
    const uint64_t selfPid = static_cast<uint64_t>(getpid());

    Window rootRet = 0, parentRet = 0;
    Window* children = nullptr;
    unsigned int nchildren = 0;
    bool compositedAny = false;

    QImage canvas(rw, rh, QImage::Format_RGB32);
    canvas.fill(Qt::black);

    if (XQueryTree(dpy, root, &rootRet, &parentRet, &children, &nchildren) && children) {
        QPainter painter(&canvas);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);

        for (unsigned int i = 0; i < nchildren; ++i) {
            Window w = children[i];
            g_x11ErrorOccurred = false;
            XWindowAttributes attrs{};
            if (!XGetWindowAttributes(dpy, w, &attrs) || g_x11ErrorOccurred) continue;
            if (attrs.map_state != IsViewable || attrs.c_class == InputOnly) continue;
            if (attrs.width <= 0 || attrs.height <= 0) continue;

            QRect winRect(attrs.x, attrs.y, attrs.width, attrs.height);
            QRect inter = winRect.intersected(physRegion);
            if (inter.isEmpty()) continue;

            // Skip EVERY window owned by FanPin (floating panel, border, focus target, toasts)
            if (windowBelongsToPid(dpy, w, atomPid, selfPid, 0)) {
                continue;
            }

            g_x11ErrorOccurred = false;
            Pixmap pm = XCompositeNameWindowPixmap(dpy, w);
            XSync(dpy, False);
            if (!pm || g_x11ErrorOccurred) {
                if (pm) XFreePixmap(dpy, pm);
                continue;
            }

            const int srcX = inter.x() - winRect.x();
            const int srcY = inter.y() - winRect.y();
            const int copyW = inter.width();
            const int copyH = inter.height();

            g_x11ErrorOccurred = false;
            XImage* ximg = XGetImage(dpy, pm, srcX, srcY,
                                     static_cast<unsigned int>(copyW),
                                     static_cast<unsigned int>(copyH),
                                     AllPlanes, ZPixmap);
            if (ximg && !g_x11ErrorOccurred && ximg->bits_per_pixel == 32 && ximg->data) {
                QImage::Format fmt = (attrs.depth == 32)
                                         ? QImage::Format_ARGB32_Premultiplied
                                         : QImage::Format_RGB32;
                QImage winImg(reinterpret_cast<const uchar*>(ximg->data),
                              copyW, copyH, ximg->bytes_per_line, fmt);
                painter.drawImage(inter.x() - rx, inter.y() - ry, winImg);
                compositedAny = true;
            }
            if (ximg) XDestroyImage(ximg);
            XFreePixmap(dpy, pm);
        }
        painter.end();
        XFree(children);
    }

    XSetErrorHandler(prevHandler);
    XCloseDisplay(dpy);

    if (compositedAny) {
        QImage out = canvas.convertToFormat(QImage::Format_RGBA8888);
        out.setDevicePixelRatio(1.0);
        return out;
    }
#endif
    return captureScreenRegion(globalLogicalRect);
}

namespace {
QString findYdotoolExecutable() {
    QString bin = QStandardPaths::findExecutable("ydotool");
    if (!bin.isEmpty()) return bin;
    const QString localBin = QDir::homePath() + "/.local/bin/ydotool";
    if (QFileInfo(localBin).isExecutable()) return localBin;
    return {};
}

bool isSocketFile(const QString& path) {
    if (path.isEmpty()) return false;
    struct stat st{};
    if (::stat(path.toLocal8Bit().constData(), &st) != 0) return false;
    return S_ISSOCK(st.st_mode);
}

QString findYdotoolSocket() {
    const QString envSock = QString::fromLocal8Bit(qgetenv("YDOTOOL_SOCKET"));
    if (isSocketFile(envSock)) return envSock;
    const QString runtimeDir = QString::fromLocal8Bit(qgetenv("XDG_RUNTIME_DIR"));
    if (!runtimeDir.isEmpty()) {
        const QString runtimeSock = runtimeDir + "/.ydotool_socket";
        if (isSocketFile(runtimeSock)) return runtimeSock;
    }
    const QString tmpSock = "/tmp/.ydotool_socket";
    if (isSocketFile(tmpSock)) return tmpSock;
    return {};
}
} // namespace

bool isWaylandScrollAvailable() {
    return !findYdotoolExecutable().isEmpty() && !findYdotoolSocket().isEmpty();
}

bool sendWaylandScroll(bool vertical, int steps) {
    const QString bin = findYdotoolExecutable();
    const QString sock = findYdotoolSocket();
    if (bin.isEmpty() || sock.isEmpty()) {
        return false;
    }
    const int n = std::max(1, steps);
    const int delta = -n;
    QProcess p;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("YDOTOOL_SOCKET", sock);
    p.setProcessEnvironment(env);
    // Always pass `--` before negative wheel deltas so ydotool doesn't parse them as flags.
    // On Linux evdev/libinput, negative vertical REL_WHEEL scrolls DOWN.
    QStringList args = vertical
        ? QStringList{"mousemove", "-w", "--", "0", QString::number(delta)}
        : QStringList{"mousemove", "-w", "--", QString::number(n), "0"};
    p.start(bin, args);
    const bool finished = p.waitForFinished(1500);
    const int exitCode = finished ? p.exitCode() : -1;
    const QString errStr = QString::fromUtf8(p.readAllStandardError()).trimmed();
    const bool ok = finished && exitCode == 0;
    qInfo().noquote() << QString("[scroll] ydotool args='%1' finished=%2 exit=%3 ok=%4%5")
                             .arg(args.join(' '))
                             .arg(finished ? "yes" : "no")
                             .arg(exitCode)
                             .arg(ok ? "yes" : "no")
                             .arg(errStr.isEmpty() ? QString() : QString(" err=%1").arg(errStr));
    if (!ok) {
        qWarning().noquote() << QString("[scroll] ydotool failed bin=%1 sock=%2 exit=%3 err=%4")
                                    .arg(bin, sock)
                                    .arg(exitCode)
                                    .arg(errStr);
    }
    return ok;
}

bool sendX11Scroll(bool vertical, int steps) {
    if (isWaylandRuntime()) return sendWaylandScroll(vertical, steps);
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return false;
    int button = vertical ? 5 : 7;
    for (int i = 0; i < std::max(1, steps); ++i) {
        XTestFakeButtonEvent(dpy, button, True, CurrentTime);
        XTestFakeButtonEvent(dpy, button, False, CurrentTime);
    }
    XFlush(dpy);
    XCloseDisplay(dpy);
    return true;
}

bool isX11EscapePressed() {
    if (isWaylandRuntime()) return false;
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return false;
    KeyCode esc = XKeysymToKeycode(dpy, XK_Escape);
    char keys[32] = {};
    XQueryKeymap(dpy, keys);
    XCloseDisplay(dpy);
    if (esc == 0) return false;
    return (keys[esc / 8] & (1 << (esc % 8))) != 0;
}

} // namespace fanpin
