#pragma once

#include <QApplication>
#include <QImage>
#include <QList>
#include <QLocalServer>
#include <QMenu>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRect>
#include <QString>
#include <QSystemTrayIcon>

#include "capture/long_capture.h"
#include "capture/overlay.h"
#include "core/config.h"
#include "core/reliability.h"
#include "ocr/ocr_engine.h"
#include "ocr/qr_decoder.h"
#include "pin/pin_window.h"
#include "recorder/recorder_overlay.h"
#include "ui/settings_dialog.h"
#include "ui/theme.h"
#include "x11/global_hotkeys.h"

namespace pixpinx {

class AppController : public QObject {
    Q_OBJECT
public:
    AppController(QApplication* app, const QString& ipcName, QObject* parent = nullptr);
    ~AppController() override;

    bool startIpcServer();
    void handleCommand(const QString& cmd);

private:
    void applyTheme();
    void syncHotkeys();
    void rebuildTrayMenu();
    void startCaptureOverlay(const QString& mode);
    void pinFromClipboard();
    void createPinWindow(const QImage& img, const QPoint& pos, bool hasPos);
    void closeAllPins();
    void openOcrDialog(const QImage& img);
    void openQrDialog(const QImage& img, const std::vector<QrCodeResult>& preDecoded);
    void startLongCapture(const QRect& region);
    void startRecording(const QRect& region);
    void openSettings();
    void quitApp();

    QApplication* app_;
    QString ipcName_;
    ConfigManager configMgr_;
    AppConfig config_;
    ThemeTokens theme_;
    OfflineOcrEngine ocrEngine_;

    IdempotentGate captureGate_;
    IdempotentGate recordGate_;
    Debouncer cmdDebouncer_{0.2, 0.03};

    QSystemTrayIcon* tray_ = nullptr;
    QMenu* trayMenu_ = nullptr;
    X11GlobalHotkeyManager* hotkeys_ = nullptr;
    QLocalServer* ipcServer_ = nullptr;

    QPointer<ScreenshotOverlay> activeOverlay_;
    QPointer<LongCaptureSession> activeLong_;
    QPointer<RecordingSessionBar> activeRecord_;
    QPointer<SettingsDialog> settingsDialog_;
    QList<QPointer<PinWindow>> pinWindows_;
};

} // namespace pixpinx
