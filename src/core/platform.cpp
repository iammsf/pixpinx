#include "core/platform.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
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
#include <cmath>
#include <cstdlib>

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

    QString lastErr;
    QImage img = captureViaPortal(dpr, &lastErr, portalTimeoutMs);
    if (!img.isNull()) {
        const double effDpr = reconcileCapturedDpr(img, geom, dpr);
        if (outDpr) *outDpr = effDpr;
        qInfo().noquote() << QString("[capture] Wayland backend=portal size=%1x%2 geom=%3x%4 qtDpr=%5 effectiveDpr=%6")
                                 .arg(img.width()).arg(img.height())
                                 .arg(geom.width()).arg(geom.height())
                                 .arg(dpr, 0, 'f', 3).arg(effDpr, 0, 'f', 4);
        return img;
    }
    if (!lastErr.isEmpty()) {
        qWarning().noquote() << "[capture] Portal failed:" << lastErr;
    }

    QString grimErr;
    img = captureViaGrim(dpr, &grimErr);
    if (!img.isNull()) {
        const double effDpr = reconcileCapturedDpr(img, geom, dpr);
        if (outDpr) *outDpr = effDpr;
        qInfo().noquote() << QString("[capture] Wayland backend=grim size=%1x%2 geom=%3x%4 effectiveDpr=%5")
                                 .arg(img.width()).arg(img.height())
                                 .arg(geom.width()).arg(geom.height())
                                 .arg(effDpr, 0, 'f', 4);
        return img;
    }
    if (!grimErr.isEmpty()) {
        lastErr = grimErr;
        qWarning().noquote() << "[capture] grim failed:" << grimErr;
    }

    QString specErr;
    img = captureViaSpectacle(dpr, &specErr);
    if (!img.isNull()) {
        const double effDpr = reconcileCapturedDpr(img, geom, dpr);
        if (outDpr) *outDpr = effDpr;
        qInfo().noquote() << QString("[capture] Wayland backend=spectacle size=%1x%2 geom=%3x%4 effectiveDpr=%5")
                                 .arg(img.width()).arg(img.height())
                                 .arg(geom.width()).arg(geom.height())
                                 .arg(effDpr, 0, 'f', 4);
        return img;
    }
    if (!specErr.isEmpty()) {
        lastErr = specErr;
        qWarning().noquote() << "[capture] spectacle failed:" << specErr;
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
