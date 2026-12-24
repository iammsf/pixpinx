#include "core/platform.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCall>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QDebug>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QGuiApplication>
#include <QPixmap>
#include <QProcess>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QVariantMap>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fanpin {

namespace {

QString envOrFallback(const QString& provided, const char* varName) {
    if (!provided.isEmpty()) {
        return provided.trimmed();
    }
    const char* raw = std::getenv(varName);
    return raw ? QString::fromLocal8Bit(raw).trimmed() : QString();
}

QRect virtualGeometryFallback() {
    const auto screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        return QRect(0, 0, 1920, 1080);
    }
    QRect total;
    for (auto* s : screens) {
        total = total.united(s->geometry());
    }
    return total;
}

double primaryDprFallback() {
    if (auto* s = QGuiApplication::primaryScreen()) {
        double dpr = s->devicePixelRatio();
        return dpr > 0.1 ? dpr : 1.0;
    }
    return 1.0;
}

QImage loadAndRemoveTempFile(const QString& filePath, double dpr) {
    if (filePath.isEmpty() || !QFile::exists(filePath)) {
        return {};
    }
    QImage img(filePath);
    QFile::remove(filePath);
    if (!img.isNull()) {
        img = img.convertToFormat(QImage::Format_RGBA8888);
        img.setDevicePixelRatio(dpr > 0.1 ? dpr : 1.0);
    }
    return img;
}

double reconcileCapturedDpr(QImage& img, const QRect& logicalGeom, double fallbackDpr) {
    double effectiveDpr = fallbackDpr > 0.1 ? fallbackDpr : 1.0;
    if (!img.isNull() && logicalGeom.width() > 0 && logicalGeom.height() > 0) {
        const double rx = static_cast<double>(img.width()) / static_cast<double>(logicalGeom.width());
        const double ry = static_cast<double>(img.height()) / static_cast<double>(logicalGeom.height());
        if (rx > 0.2 && ry > 0.2 && std::abs(rx - ry) < 0.08) {
            effectiveDpr = rx;
        }
    }
    if (!img.isNull()) {
        img.setDevicePixelRatio(effectiveDpr);
    }
    return effectiveDpr;
}

class PortalResponseWatcher : public QObject {
    Q_OBJECT
public:
    bool finished = false;
    uint responseCode = 2; // 0 = success, 1 = cancelled, 2 = other error
    QVariantMap results;

    explicit PortalResponseWatcher(QObject* parent = nullptr) : QObject(parent) {}

public slots:
    void onResponse(uint code, const QVariantMap& map) {
        responseCode = code;
        results = map;
        finished = true;
        emit done();
    }

signals:
    void done();
};

QImage captureViaKWinScreenShot2(double dpr, QString* errOut) {
    static std::chrono::steady_clock::time_point s_kwinRetryAfter{};
    static bool s_kwinBackoffLogged = false;
    const auto nowStart = std::chrono::steady_clock::now();
    if (nowStart < s_kwinRetryAfter) {
        return {};
    }

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        return {};
    }

    QDBusInterface kwin("org.kde.KWin",
                        "/org/kde/KWin/ScreenShot2",
                        "org.kde.KWin.ScreenShot2",
                        bus);
    if (!kwin.isValid()) {
        s_kwinRetryAfter = nowStart + std::chrono::seconds(30);
        if (!s_kwinBackoffLogged) {
            s_kwinBackoffLogged = true;
            if (errOut) *errOut = "KWin ScreenShot2 D-Bus interface invalid (retrying in 30s)";
        }
        return {};
    }

    int pipeFds[2] = {-1, -1};
    if (::pipe2(pipeFds, O_CLOEXEC | O_NONBLOCK) != 0) {
        if (errOut) *errOut = "pipe2 failed for KWin ScreenShot2";
        return {};
    }

    QVariantMap options;
    options["native-resolution"] = true;
    options["include-cursor"] = false;

    QDBusUnixFileDescriptor fdArg(pipeFds[1]);
    ::close(pipeFds[1]);

    QDBusPendingCall pending = kwin.asyncCall("CaptureWorkspace", options, QVariant::fromValue(fdArg));
    // Drop our duplicate fd reference so EOF is seen once KWin finishes writing
    fdArg = QDBusUnixFileDescriptor();

    std::vector<uchar> rawBytes;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
    bool timedOut = false;
    uchar buf[65536];
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            timedOut = true;
            break;
        }
        const int waitMs = static_cast<int>(std::min<int64_t>(
            50, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()));
        struct pollfd pfd{};
        pfd.fd = pipeFds[0];
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, std::max(1, waitMs));
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            if (pending.isFinished() && !rawBytes.empty()) {
                for (;;) {
                    const ssize_t n = ::read(pipeFds[0], buf, sizeof(buf));
                    if (n > 0) {
                        rawBytes.insert(rawBytes.end(), buf, buf + n);
                    } else {
                        break;
                    }
                }
                break;
            }
            continue;
        }
        bool gotEof = false;
        for (;;) {
            const ssize_t n = ::read(pipeFds[0], buf, sizeof(buf));
            if (n > 0) {
                rawBytes.insert(rawBytes.end(), buf, buf + n);
            } else if (n == 0) {
                gotEof = true;
                break;
            } else if (errno == EINTR) {
                continue;
            } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                break;
            } else {
                gotEof = true;
                break;
            }
        }
        if (gotEof) {
            break;
        }
    }
    ::close(pipeFds[0]);

    while (!pending.isFinished()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            timedOut = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    if (timedOut && !pending.isFinished()) {
        s_kwinRetryAfter = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        if (errOut) *errOut = "KWin ScreenShot2 timed out (1200ms, retrying in 5s)";
        return {};
    }

    QDBusPendingReply<QVariantMap> reply = pending;
    if (!reply.isValid()) {
        const QString errName = reply.error().name();
        const QString errMsg = reply.error().message();
        if (errName.contains("NoAuthorized") || errName.contains("UnknownService") ||
            errName.contains("UnknownObject") || errName.contains("UnknownInterface")) {
            s_kwinRetryAfter = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            if (!s_kwinBackoffLogged) {
                s_kwinBackoffLogged = true;
                if (errOut) *errOut = QString("KWin ScreenShot2 failed (%1): %2 (retrying in 30s)").arg(errName, errMsg);
            }
        } else {
            s_kwinRetryAfter = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            if (errOut) *errOut = QString("KWin ScreenShot2 failed (%1): %2 (retrying in 5s)").arg(errName, errMsg);
        }
        return {};
    }
    s_kwinBackoffLogged = false;
    s_kwinRetryAfter = {};

    const QVariantMap meta = reply.value();
    const int w = meta.value("width").toInt();
    const int h = meta.value("height").toInt();
    const int stride = meta.value("stride").toInt();
    const int qtFmt = meta.value("format").toInt();
    if (w <= 0 || h <= 0 || stride <= 0 || rawBytes.size() < static_cast<size_t>(stride) * static_cast<size_t>(h)) {
        if (errOut) *errOut = "KWin ScreenShot2 returned invalid image metadata or truncated buffer";
        return {};
    }

    QImage::Format fmt = static_cast<QImage::Format>(qtFmt);
    if (fmt <= QImage::Format_Invalid || fmt >= QImage::NImageFormats) {
        fmt = QImage::Format_ARGB32_Premultiplied;
    }

    QImage view(rawBytes.data(), w, h, stride, fmt);
    QImage img = view.convertToFormat(QImage::Format_RGBA8888);
    img.setDevicePixelRatio(dpr > 0.1 ? dpr : 1.0);
    return img;
}

QImage captureViaPortal(double dpr, QString* errOut, int timeoutMs) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        if (errOut) *errOut = "Session DBus unavailable";
        return {};
    }

    QDBusInterface portal("org.freedesktop.portal.Desktop",
                          "/org/freedesktop/portal/desktop",
                          "org.freedesktop.portal.Screenshot",
                          bus);
    if (!portal.isValid()) {
        if (errOut) *errOut = "org.freedesktop.portal.Screenshot interface unavailable";
        return {};
    }

    const QString token = "fanpin_" + QUuid::createUuid().toString(QUuid::Id128);
    QVariantMap options;
    options["handle_token"] = token;
    options["interactive"] = false;

    // Subscribe BEFORE calling Screenshot() to avoid missing a fast portal Response signal.
    QString sender = bus.baseService();
    if (sender.startsWith(':')) {
        sender.remove(0, 1);
    }
    sender.replace('.', '_');
    const QString expectedReqPath = QString("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);

    PortalResponseWatcher watcher;
    bool connected = bus.connect("org.freedesktop.portal.Desktop",
                                 expectedReqPath,
                                 "org.freedesktop.portal.Request",
                                 "Response",
                                 &watcher,
                                 SLOT(onResponse(uint, QVariantMap)));

    QDBusReply<QDBusObjectPath> reply = portal.call("Screenshot", QString(), options);
    if (!reply.isValid()) {
        if (connected) {
            bus.disconnect("org.freedesktop.portal.Desktop",
                           expectedReqPath,
                           "org.freedesktop.portal.Request",
                           "Response",
                           &watcher,
                           SLOT(onResponse(uint, QVariantMap)));
        }
        if (errOut) *errOut = QString("Portal Screenshot call failed: %1").arg(reply.error().message());
        return {};
    }

    const QString reqPath = reply.value().path();
    if (reqPath != expectedReqPath) {
        if (connected) {
            bus.disconnect("org.freedesktop.portal.Desktop",
                           expectedReqPath,
                           "org.freedesktop.portal.Request",
                           "Response",
                           &watcher,
                           SLOT(onResponse(uint, QVariantMap)));
        }
        connected = bus.connect("org.freedesktop.portal.Desktop",
                                reqPath,
                                "org.freedesktop.portal.Request",
                                "Response",
                                &watcher,
                                SLOT(onResponse(uint, QVariantMap)));
    }
    if (!connected) {
        if (errOut) *errOut = "Failed to subscribe to portal Response signal";
        return {};
    }

    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&watcher, &PortalResponseWatcher::done, &loop, &QEventLoop::quit);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(std::max(500, timeoutMs));
    loop.exec();

    if (!watcher.finished) {
        if (errOut) *errOut = "Portal Screenshot timed out waiting for compositor permission";
        return {};
    }
    if (watcher.responseCode != 0) {
        if (errOut) *errOut = QString("Portal Screenshot rejected/cancelled (code=%1)").arg(watcher.responseCode);
        return {};
    }

    const QString uri = watcher.results.value("uri").toString();
    const QUrl url(uri);
    const QString localPath = url.isLocalFile() ? url.toLocalFile() : uri;
    QImage img = loadAndRemoveTempFile(localPath, dpr);
    if (img.isNull() && errOut) {
        *errOut = "Portal Screenshot returned empty or unreadable image URI";
    }
    return img;
}

QImage captureViaGrim(double dpr, QString* errOut) {
    const QString grim = QStandardPaths::findExecutable("grim");
    if (grim.isEmpty()) {
        return {};
    }
    const QString tmp = QDir::tempPath() + "/fanpin_grim_" + QUuid::createUuid().toString(QUuid::Id128) + ".png";
    QProcess p;
    p.start(grim, {tmp});
    if (!p.waitForFinished(8000) || p.exitCode() != 0) {
        if (errOut) *errOut = QString("grim failed: %1").arg(QString::fromUtf8(p.readAllStandardError()).trimmed());
        QFile::remove(tmp);
        return {};
    }
    return loadAndRemoveTempFile(tmp, dpr);
}

QImage captureViaSpectacle(double dpr, QString* errOut) {
    const QString spec = QStandardPaths::findExecutable("spectacle");
    if (spec.isEmpty()) {
        return {};
    }
    const QString tmp = QDir::tempPath() + "/fanpin_spec_" + QUuid::createUuid().toString(QUuid::Id128) + ".png";
    QProcess p;
    p.start(spec, {"-b", "-n", "-f", "-o", tmp});
    if (!p.waitForFinished(10000) || p.exitCode() != 0) {
        if (errOut) *errOut = QString("spectacle failed: %1").arg(QString::fromUtf8(p.readAllStandardError()).trimmed());
        QFile::remove(tmp);
        return {};
    }
    return loadAndRemoveTempFile(tmp, dpr);
}

} // namespace

DisplayBackend detectSessionBackend(const QString& xdgSessionType,
                                    const QString& waylandDisplay,
                                    const QString& displayEnv,
                                    const QString& qtPlatform) {
    const QString qpa = envOrFallback(qtPlatform, "QT_QPA_PLATFORM").toLower();
    if (qpa.startsWith("offscreen") || qpa.startsWith("minimal")) {
        return DisplayBackend::Offscreen;
    }
    if (qpa == "wayland" || qpa.startsWith("wayland;")) {
        return DisplayBackend::Wayland;
    }
    if (qpa == "xcb") {
        return DisplayBackend::X11;
    }

    const QString sess = envOrFallback(xdgSessionType, "XDG_SESSION_TYPE").toLower();
    if (sess == "wayland") return DisplayBackend::Wayland;
    if (sess == "x11") return DisplayBackend::X11;

    if (!envOrFallback(waylandDisplay, "WAYLAND_DISPLAY").isEmpty()) {
        return DisplayBackend::Wayland;
    }
    if (!envOrFallback(displayEnv, "DISPLAY").isEmpty()) {
        return DisplayBackend::X11;
    }
    return DisplayBackend::Unknown;
}

QString preferredQtQpaPlatform(const QString& xdgSessionType,
                               const QString& waylandDisplay,
                               const QString& displayEnv,
                               const QString& qtPlatform) {
    const QString existing = envOrFallback(qtPlatform, "QT_QPA_PLATFORM");
    if (!existing.isEmpty()) {
        return existing;
    }
    switch (detectSessionBackend(xdgSessionType, waylandDisplay, displayEnv, {})) {
        case DisplayBackend::Wayland:
            return "wayland;xcb";
        case DisplayBackend::X11:
            return "xcb";
        case DisplayBackend::Offscreen:
            return "offscreen";
        default:
            return "wayland;xcb";
    }
}

bool isWaylandSession() {
    const QString sess = envOrFallback({}, "XDG_SESSION_TYPE").toLower();
    if (sess == "wayland") return true;
    if (sess == "x11") return false;
    return !envOrFallback({}, "WAYLAND_DISPLAY").isEmpty();
}

bool isWaylandRuntime() {
    if (qApp) {
        const QString p = QGuiApplication::platformName().toLower();
        if (p.contains("wayland")) return true;
        if (p == "xcb" || p.contains("offscreen") || p.contains("minimal")) return false;
    }
    return detectSessionBackend() == DisplayBackend::Wayland;
}

bool isX11Runtime() {
    if (qApp) {
        const QString p = QGuiApplication::platformName().toLower();
        if (p == "xcb") return true;
        if (p.contains("wayland") || p.contains("offscreen") || p.contains("minimal")) return false;
    }
    return detectSessionBackend() == DisplayBackend::X11;
}

QString sessionBackendName() {
    if (qApp) {
        const QString p = QGuiApplication::platformName().toLower();
        if (p.contains("wayland")) return "Wayland";
        if (p == "xcb") return "X11";
        if (p.contains("offscreen") || p.contains("minimal")) return "Offscreen";
    }
    switch (detectSessionBackend()) {
        case DisplayBackend::Wayland: return "Wayland";
        case DisplayBackend::X11: return "X11";
        case DisplayBackend::Offscreen: return "Offscreen";
        default: return "Unknown";
    }
}

WaylandCapabilities probeWaylandCapabilities() {
    WaylandCapabilities caps;
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (bus.isConnected()) {
        if (auto* iface = bus.interface()) {
            caps.hasPortalScreenshot = iface->isServiceRegistered("org.freedesktop.portal.Desktop");
            caps.hasKwinScreenShot = iface->isServiceRegistered("org.kde.KWin");
        }
    }
    caps.hasGrim = !QStandardPaths::findExecutable("grim").isEmpty();
    caps.hasSpectacle = !QStandardPaths::findExecutable("spectacle").isEmpty();
    caps.hasWlCopy = !QStandardPaths::findExecutable("wl-copy").isEmpty();
    caps.hasWfRecorder = !QStandardPaths::findExecutable("wf-recorder").isEmpty();
    return caps;
}

QString formatWaylandCapabilitiesSummary(const WaylandCapabilities& caps) {
    return QString("portal=%1 kwin=%2 grim=%3 spectacle=%4 wl-copy=%5 wf-recorder=%6")
        .arg(caps.hasPortalScreenshot ? "yes" : "no")
        .arg(caps.hasKwinScreenShot ? "yes" : "no")
        .arg(caps.hasGrim ? "yes" : "no")
        .arg(caps.hasSpectacle ? "yes" : "no")
        .arg(caps.hasWlCopy ? "yes" : "no")
        .arg(caps.hasWfRecorder ? "yes" : "no");
}

QImage captureWaylandDesktop(QRect* outLogicalGeom,
                             double* outDpr,
                             QString* errOut,
                             int portalTimeoutMs) {
    const QRect geom = virtualGeometryFallback();
    const double dpr = primaryDprFallback();
    if (outLogicalGeom) *outLogicalGeom = geom;
    if (outDpr) *outDpr = dpr;

    static QString s_lastLogKey;
    auto logBackendOnce = [&](const QString& backend, const QImage& img, double effDpr) {
        const QString key = QString("%1:%2x%3:%4x%5:%6")
                                .arg(backend)
                                .arg(img.width()).arg(img.height())
                                .arg(geom.width()).arg(geom.height())
                                .arg(effDpr, 0, 'f', 3);
        if (key != s_lastLogKey) {
            s_lastLogKey = key;
            qInfo().noquote() << QString("[capture] Wayland backend=%1 size=%2x%3 geom=%4x%5 qtDpr=%6 effectiveDpr=%7")
                                     .arg(backend)
                                     .arg(img.width()).arg(img.height())
                                     .arg(geom.width()).arg(geom.height())
                                     .arg(dpr, 0, 'f', 3).arg(effDpr, 0, 'f', 4);
        }
    };

    QString lastErr;
    QString kwinErr;
    QImage img = captureViaKWinScreenShot2(dpr, &kwinErr);
    if (!img.isNull()) {
        const double effDpr = reconcileCapturedDpr(img, geom, dpr);
        if (outDpr) *outDpr = effDpr;
        logBackendOnce("kwin", img, effDpr);
        return img;
    }
    if (!kwinErr.isEmpty()) {
        lastErr = kwinErr;
        qWarning().noquote() << "[capture] KWin ScreenShot2 unavailable:" << kwinErr;
    }

    QString specErr;
    img = captureViaSpectacle(dpr, &specErr);
    if (!img.isNull()) {
        const double effDpr = reconcileCapturedDpr(img, geom, dpr);
        if (outDpr) *outDpr = effDpr;
        logBackendOnce("spectacle", img, effDpr);
        return img;
    }
    if (!specErr.isEmpty()) {
        lastErr = specErr;
        qWarning().noquote() << "[capture] spectacle failed:" << specErr;
    }

    QString grimErr;
    img = captureViaGrim(dpr, &grimErr);
    if (!img.isNull()) {
        const double effDpr = reconcileCapturedDpr(img, geom, dpr);
        if (outDpr) *outDpr = effDpr;
        logBackendOnce("grim", img, effDpr);
        return img;
    }
    if (!grimErr.isEmpty()) {
        lastErr = grimErr;
        qWarning().noquote() << "[capture] grim failed:" << grimErr;
    }

    QString portalErr;
    img = captureViaPortal(dpr, &portalErr, portalTimeoutMs);
    if (!img.isNull()) {
        const double effDpr = reconcileCapturedDpr(img, geom, dpr);
        if (outDpr) *outDpr = effDpr;
        logBackendOnce("portal", img, effDpr);
        return img;
    }
    if (!portalErr.isEmpty()) {
        lastErr = portalErr;
        qWarning().noquote() << "[capture] Portal failed:" << portalErr;
    }

    if (auto* screen = QGuiApplication::primaryScreen()) {
        QPixmap pm = screen->grabWindow(0, geom.x(), geom.y(), geom.width(), geom.height());
        if (!pm.isNull()) {
            qWarning().noquote() << "[capture] Falling back to QScreen::grabWindow(0) on Wayland session (may be black under XWayland/Wayland)";
            img = pm.toImage().convertToFormat(QImage::Format_RGBA8888);
            img.setDevicePixelRatio(pm.devicePixelRatio());
            return img;
        }
    }

    if (errOut) {
        *errOut = lastErr.isEmpty() ? "No Wayland screenshot backend succeeded" : lastErr;
    }
    return {};
}

} // namespace fanpin

#include "platform.moc"
