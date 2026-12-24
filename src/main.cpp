#include <QApplication>
#include <QCommandLineParser>
#include <QDateTime>
#include <QFile>
#include <QLocalSocket>
#include <QMutex>
#include <QMutexLocker>
#include <QTextStream>
#include <QTimer>
#include <csignal>
#include <cstdlib>
#include <cstdio>
#include <unistd.h>

#include "app_controller.h"
#include "core/platform.h"
#include "core/reliability.h"
#include "ui/components.h"

namespace {
QMutex g_logMutex;
void fanpinMessageHandler(QtMsgType type, const QMessageLogContext&, const QString& msg) {
    QMutexLocker lock(&g_logMutex);
    const char* level = "INFO";
    switch (type) {
    case QtDebugMsg: level = "DEBUG"; break;
    case QtInfoMsg: level = "INFO"; break;
    case QtWarningMsg: level = "WARN"; break;
    case QtCriticalMsg: level = "CRIT"; break;
    case QtFatalMsg: level = "FATAL"; break;
    }
    const QString line = QString("%1 [%2] %3\n")
                             .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs))
                             .arg(level)
                             .arg(msg);
    const QString logPath = QStringLiteral("/tmp/fanpin.log");
    QFile f(logPath);
    if (f.exists() && f.size() > 2 * 1024 * 1024) {
        f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text);
    } else {
        f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text);
    }
    if (f.isOpen()) {
        f.write(line.toUtf8());
        f.close();
    }
    const QByteArray raw = line.toUtf8();
    ::fwrite(raw.constData(), 1, static_cast<size_t>(raw.size()), stderr);
    ::fflush(stderr);
}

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
    qInstallMessageHandler(fanpinMessageHandler);
    // Auto-select X11 (xcb) or Wayland ("wayland;xcb") unless caller explicitly set QT_QPA_PLATFORM
    std::signal(SIGPIPE, SIG_IGN);
    const QByteArray qpa = fanpin::preferredQtQpaPlatform().toUtf8();
    setenv("QT_QPA_PLATFORM", qpa.constData(), 0);
    // On native Wayland, legacy X11 scaling env vars stack on top of compositor per-monitor
    // fractional scaling and corrupt Qt's reported DPR / logical geometry. Unset them dynamically
    // so Qt inherits the compositor's real scale automatically.
    if (fanpin::detectSessionBackend() == fanpin::DisplayBackend::Wayland) {
        unsetenv("QT_SCREEN_SCALE_FACTORS");
        unsetenv("QT_AUTO_SCREEN_SCALE_FACTOR");
    }

    QApplication app(argc, argv);
    app.setApplicationName("FanPin");
    app.setApplicationVersion("1.0.0");
    QGuiApplication::setDesktopFileName("fanpin");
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
