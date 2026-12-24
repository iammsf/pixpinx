#include "app_controller.h"

#include <QLocalSocket>
#include <QTimer>

#include "core/clipboard.h"
#include "core/platform.h"
#include "ocr/ocr_dialog.h"
#include "ocr/qr_dialog.h"
#include "ui/components.h"
#include "ui/icons.h"
#include "x11/x11_helper.h"

namespace fanpin {

AppController::AppController(QApplication* app, const QString& ipcName, QObject* parent)
    : QObject(parent),
      app_(app),
      ipcName_(ipcName),
      config_(configMgr_.current()),
      theme_(getTheme(config_.theme)),
      ocrEngine_(config_.ocr.languages) {
    applyTheme();
    syncAutostartDesktopEntry(config_.autoStart);
    if (isWaylandRuntime()) {
        const auto caps = probeWaylandCapabilities();
        qInfo().noquote() << QString("[platform] Backend=Wayland (%1)").arg(formatWaylandCapabilitiesSummary(caps));
    } else {
        qInfo().noquote() << QString("[platform] Backend=%1").arg(sessionBackendName());
    }
    auto* themeWatch = new QTimer(this);
    themeWatch->setInterval(4000);
    connect(themeWatch, &QTimer::timeout, this, [this]() {
        if (config_.theme == "system") {
            ThemeTokens latest = getTheme("system");
            if (latest.name != theme_.name) {
                applyTheme();
            }
        }
    });
    themeWatch->start();

    tray_ = new QSystemTrayIcon(makeVectorIcon("app_logo", "#FFFFFF", 24), this);
    tray_->setToolTip("FanPin — 截图 / 贴图 / OCR / 录屏");
    rebuildTrayMenu();
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) handleCommand("capture");
    });
    tray_->show();

    hotkeys_ = new X11GlobalHotkeyManager(this);
    connect(hotkeys_, &X11GlobalHotkeyManager::hotkeyTriggered, this, &AppController::handleCommand, Qt::QueuedConnection);
    syncHotkeys();
    hotkeys_->start();
    ResourceGuard::global().registerCleanup("x11_hotkeys", [this]() {
        if (hotkeys_) hotkeys_->stop();
    });
}

AppController::~AppController() {
    if (hotkeys_) hotkeys_->stop();
    if (ipcServer_) {
        ipcServer_->close();
        QLocalServer::removeServer(ipcName_);
    }
}

bool AppController::startIpcServer() {
    QLocalServer::removeServer(ipcName_);
    ipcServer_ = new QLocalServer(this);
    ipcServer_->setSocketOptions(QLocalServer::UserAccessOption);
    if (!ipcServer_->listen(ipcName_)) {
        return false;
    }
    connect(ipcServer_, &QLocalServer::newConnection, this, [this]() {
        while (QLocalSocket* sock = ipcServer_->nextPendingConnection()) {
            connect(sock, &QLocalSocket::readyRead, this, [this, sock]() {
                QString cmd = QString::fromUtf8(sock->readAll()).trimmed();
                sock->write("OK\n");
                sock->flush();
                sock->disconnectFromServer();
                if (!cmd.isEmpty() && cmd != "ping") {
                    handleCommand(cmd);
                }
            });
            connect(sock, &QLocalSocket::disconnected, sock, &QObject::deleteLater);
        }
    });
    ResourceGuard::global().registerCleanup("ipc_server", [name = ipcName_]() {
        QLocalServer::removeServer(name);
    });
    return true;
}

void AppController::applyTheme() {
    theme_ = getTheme(config_.theme);
    app_->setStyleSheet(buildGlobalQss(theme_));
}

void AppController::syncHotkeys() {
    QMap<QString, QString> m;
    m["capture"] = config_.hotkeys.capture;
    m["pin"] = config_.hotkeys.pin;
    m["record"] = config_.hotkeys.record;
    m["ocr"] = config_.hotkeys.ocr;
    m["long_capture"] = config_.hotkeys.longCapture;
    hotkeys_->setBindings(m);
}

void AppController::rebuildTrayMenu() {
    if (trayMenu_) trayMenu_->deleteLater();
    trayMenu_ = new QMenu();
    const auto& hk = config_.hotkeys;

    trayMenu_->addAction(QString("截图 (%1)").arg(hk.capture), [this]() { handleCommand("capture"); });
    trayMenu_->addAction(QString("剪贴板贴图 (%1)").arg(hk.pin), [this]() { handleCommand("pin"); });
    trayMenu_->addAction(QString("滚动长截图 (%1)").arg(hk.longCapture), [this]() { handleCommand("long_capture"); });
    trayMenu_->addAction(QString("文字识别 OCR (%1)").arg(hk.ocr), [this]() { handleCommand("ocr"); });
    QString recLabel = activeRecord_ ? QString("停止并保存录屏 (%1)").arg(hk.record)
                                     : QString("区域屏幕录制 (%1)").arg(hk.record);
    trayMenu_->addAction(recLabel, [this]() { handleCommand("record"); });
    trayMenu_->addSeparator();
    trayMenu_->addAction("关闭所有贴图", this, &AppController::closeAllPins);
    trayMenu_->addAction("偏好设置...", this, &AppController::openSettings);
    trayMenu_->addSeparator();
    trayMenu_->addAction("退出 FanPin", this, &AppController::quitApp);

    tray_->setContextMenu(trayMenu_);
}

void AppController::handleCommand(const QString& rawCmd) {
    QString cmd = rawCmd.trimmed().toLower();
    if (cmd == "quit") {
        quitApp();
        return;
    }
    if (!cmdDebouncer_.allow("cmd:" + cmd.toStdString())) {
        return;
    }
    if (cmd == "record" && activeRecord_) {
        activeRecord_->stopAndSave();
        return;
    }
    if (cmd == "capture" || cmd == "record" || cmd == "ocr" || cmd == "long_capture") {
        startCaptureOverlay(cmd);
    } else if (cmd == "pin") {
        pinFromClipboard();
    } else if (cmd == "settings") {
        openSettings();
    }
}

void AppController::startCaptureOverlay(const QString& mode) {
    if (mode == "record" && recordGate_.isActive()) {
        UnifiedToast::showMessage("已有录屏任务正在进行中", theme_, "warning");
        return;
    }
    if (!captureGate_.acquire()) {
        return;
    }

    QRect geom;
    double dpr = 1.0;
    QImage snap = captureVirtualDesktop(&geom, &dpr);
    auto* overlay = new ScreenshotOverlay(geom, snap, dpr, config_, theme_, mode);
    connect(overlay, &ScreenshotOverlay::pinRequested, this, [this](const QImage& img, const QPoint& pos) {
        createPinWindow(img, pos, true);
    });
    connect(overlay, &ScreenshotOverlay::ocrRequested, this, &AppController::openOcrDialog);
    connect(overlay, &ScreenshotOverlay::qrRequested, this, &AppController::openQrDialog);
    connect(overlay, &ScreenshotOverlay::longCaptureRequested, this, &AppController::startLongCapture);
    connect(overlay, &ScreenshotOverlay::recordRequested, this, &AppController::startRecording);
    connect(overlay, &ScreenshotOverlay::overlayClosed, this, [this]() {
        activeOverlay_ = nullptr;
        captureGate_.release();
    });

    activeOverlay_ = overlay;
    if (isWaylandRuntime()) {
        // Wayland compositors clamp normal top-level windows to the work area (above panels/taskbars).
        // showFullScreen() instructs KWin to cover 100% of the output including the taskbar.
        overlay->showFullScreen();
    } else {
        overlay->show();
    }
    overlay->raise();
    overlay->activateWindow();
}

void AppController::pinFromClipboard() {
    auto payload = readClipboard();
    if (payload.kind == ClipboardPayload::Kind::Image) {
        createPinWindow(payload.image, QPoint(), false);
    } else if (payload.kind == ClipboardPayload::Kind::Color) {
        createPinWindow(renderColorCardImage(payload.color, theme_), QPoint(), false);
    } else if (payload.kind == ClipboardPayload::Kind::Text) {
        createPinWindow(renderTextCardImage(payload.text, theme_), QPoint(), false);
    } else {
        UnifiedToast::showMessage("剪贴板为空，请先复制图片、文字或色值", theme_, "info");
    }
}

void AppController::createPinWindow(const QImage& img, const QPoint& pos, bool hasPos) {
    auto* pin = new PinWindow(img, config_, theme_, ocrEngine_, pos, hasPos);
    connect(pin, &PinWindow::pinClosed, this, [this](PinWindow* p) { pinWindows_.removeAll(p); });
    connect(pin, &PinWindow::openOcrDialogRequested, this, &AppController::openOcrDialog);
    connect(pin, &PinWindow::openQrDialogRequested, this, [this](const QImage& img) {
        openQrDialog(img, decodeQrCodes(img));
    });
    pinWindows_.append(pin);
    pin->show();
}

void AppController::closeAllPins() {
    for (auto& p : pinWindows_) {
        if (p) p->close();
    }
    pinWindows_.clear();
}

void AppController::openOcrDialog(const QImage& img) {
    auto* dlg = new OcrResultDialog(img, ocrEngine_, theme_, config_.ocr.autoCopy);
    dlg->show();
}

void AppController::openQrDialog(const QImage& img, const std::vector<QrCodeResult>& preDecoded) {
    auto res = preDecoded.empty() ? decodeQrCodes(img) : preDecoded;
    auto* dlg = new QrResultDialog(img, res, theme_);
    dlg->show();
}

void AppController::startLongCapture(const QRect& region) {
    if (activeLong_) activeLong_->close();
    auto* session = new LongCaptureSession(region, config_, theme_);
    connect(session, &LongCaptureSession::finishedPin, this, [this](const QImage& img) {
        createPinWindow(img, QPoint(), false);
    });
    connect(session, &LongCaptureSession::finishedOcr, this, &AppController::openOcrDialog);
    connect(session, &LongCaptureSession::sessionClosed, this, [this]() { activeLong_ = nullptr; });
    activeLong_ = session;
    session->showPanel();
}

void AppController::startRecording(const QRect& region) {
    if (!recordGate_.acquire()) {
        UnifiedToast::showMessage("已有录屏任务正在进行中", theme_, "warning");
        return;
    }
    auto* bar = new RecordingSessionBar(region, config_, theme_);
    connect(bar, &RecordingSessionBar::sessionFinished, this, [this]() {
        activeRecord_ = nullptr;
        recordGate_.release();
        tray_->setIcon(makeVectorIcon("app_logo", "#FFFFFF", 24));
        tray_->setToolTip("FanPin — 截图 / 贴图 / OCR / 录屏");
        rebuildTrayMenu();
    });
    activeRecord_ = bar;
    tray_->setIcon(makeVectorIcon("record", "#EF4444", 24));
    tray_->setToolTip(QString("FanPin — 正在录屏 (按 %1 停止保存)").arg(config_.hotkeys.record));
    rebuildTrayMenu();
    if (bar->hasVisibleBar()) {
        bar->showBar();
    }
}

void AppController::openSettings() {
    if (settingsDialog_) {
        settingsDialog_->raise();
        settingsDialog_->activateWindow();
        return;
    }
    // Temporarily release global X11 hotkey grabs so recording new hotkeys works seamlessly
    if (hotkeys_) hotkeys_->setSuspended(true);

    auto* dlg = new SettingsDialog(config_, theme_);
    dlg->setAttribute(Qt::WA_DeleteOnClose, true);
    auto resumeHotkeys = [this]() {
        if (hotkeys_) hotkeys_->setSuspended(false);
        settingsDialog_.clear();
    };
    connect(dlg, &SettingsDialog::configSaved, this, [this](const AppConfig& newCfg) {
        configMgr_.save(newCfg);
        config_ = newCfg;
        syncAutostartDesktopEntry(config_.autoStart);
        applyTheme();
        ocrEngine_.setLanguages(newCfg.ocr.languages);
        syncHotkeys();
        rebuildTrayMenu();
        UnifiedToast::showMessage("设置已保存并生效", theme_, "success");
    });
    connect(dlg, &QDialog::finished, this, [resumeHotkeys](int) { resumeHotkeys(); });
    connect(dlg, &QObject::destroyed, this, [resumeHotkeys]() { resumeHotkeys(); });
    settingsDialog_ = dlg;
    dlg->show();
}

void AppController::quitApp() {
    closeAllPins();
    if (activeRecord_) activeRecord_->cancelRecording();
    ResourceGuard::global().cleanupAll();
    if (tray_) tray_->hide();
    app_->quit();
}

} // namespace fanpin
