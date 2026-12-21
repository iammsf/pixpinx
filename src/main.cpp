#include <QApplication>
#include <QCommandLineParser>
#include <QLocalSocket>
#include <QTimer>
#include <csignal>
#include <cstdlib>
#include <unistd.h>

#include "app_controller.h"
#include "core/platform.h"
#include "core/reliability.h"
#include "ui/components.h"

namespace {
bool trySendIpcCommand(const QString& serverName, const QString& cmd) {
    QLocalSocket sock;
    sock.connectToServer(serverName);
    if (!sock.waitForConnected(400)) {
        return false;
    }
    sock.write((cmd + "\n").toUtf8());
    sock.flush();
    sock.waitForReadyRead(600);
    sock.disconnectFromServer();
    return true;
}
} // namespace

int main(int argc, char* argv[]) {
    // Auto-select X11 (xcb) or Wayland ("wayland;xcb") unless caller explicitly set QT_QPA_PLATFORM
    std::signal(SIGPIPE, SIG_IGN);
    const QByteArray qpa = fanpin::preferredQtQpaPlatform().toUtf8();
    setenv("QT_QPA_PLATFORM", qpa.constData(), 0);

    QApplication app(argc, argv);
    app.setApplicationName("FanPin");
    app.setApplicationVersion("1.0.0");
    std::signal(SIGPIPE, SIG_IGN);
    app.setQuitOnLastWindowClosed(false);

    QCommandLineParser parser;
    parser.setApplicationDescription("FanPin — Linux X11/Wayland Screenshot, Pin, Offline OCR & Screen Recorder");
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({"capture", "触发交互式截图"});
    parser.addOption({"pin", "将剪贴板内容贴图到屏幕"});
    parser.addOption({"record", "触发区域屏幕录制"});
    parser.addOption({"ocr", "触发快捷离线文字识别"});
    parser.addOption({"long-capture", "触发滚动长截图"});
    parser.addOption({"settings", "打开偏好设置"});
    parser.addOption({"quit", "优雅退出后台进程"});
    parser.process(app);

    QString cmd;
    if (parser.isSet("capture")) cmd = "capture";
    else if (parser.isSet("pin")) cmd = "pin";
    else if (parser.isSet("record")) cmd = "record";
    else if (parser.isSet("ocr")) cmd = "ocr";
    else if (parser.isSet("long-capture")) cmd = "long_capture";
    else if (parser.isSet("settings")) cmd = "settings";
    else if (parser.isSet("quit")) cmd = "quit";

    const QString ipcName = QString("fanpin_x11_ipc_%1").arg(static_cast<unsigned long>(::getuid()));

    // Idempotent single-instance check: forward command to running daemon if active
    if (trySendIpcCommand(ipcName, cmd.isEmpty() ? "ping" : cmd)) {
        return 0;
    }
    if (cmd == "quit") {
        return 0; // Idempotent no-op when not running
    }

    fanpin::ResourceGuard::installSignalHandlers();

    fanpin::AppController controller(&app, ipcName);
    controller.startIpcServer();

    if (!cmd.isEmpty()) {
        QTimer::singleShot(120, &controller, [&controller, cmd]() { controller.handleCommand(cmd); });
    } else {
        fanpin::UnifiedToast::showMessage("FanPin 已在后台托盘运行 (Ctrl+1 截图)",
                                           fanpin::getTheme("system"), "info", 2200);
    }

    int rc = app.exec();
    fanpin::ResourceGuard::global().cleanupAll();
    return rc;
}
