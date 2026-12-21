#include "recorder/screen_recorder.h"
#include "core/platform.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QProcess>
#include <QScreen>
#include <QStandardPaths>
#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <X11/Xlib.h>
#undef Bool
#undef None
#undef Status
#include <vector>

#include "core/reliability.h"

namespace fanpin {

QString resolveSystemMonitorSource() {
    QString pactl = QStandardPaths::findExecutable("pactl");
    if (pactl.isEmpty()) {
        return "default";
    }
    // Primary: get default sink name and append .monitor (works on both PulseAudio & PipeWire-Pulse)
    {
        QProcess p;
        p.start(pactl, {"get-default-sink"});
        if (p.waitForFinished(1000) && p.exitCode() == 0) {
            QString sink = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
            if (!sink.isEmpty() && sink != "@DEFAULT_SINK@") {
                return sink + ".monitor";
            }
        }
    }
    // Fallback: inspect `pactl list short sources` for any active/idle .monitor source
    {
        QProcess p;
        p.start(pactl, {"list", "short", "sources"});
        if (p.waitForFinished(1000) && p.exitCode() == 0) {
            QString firstMonitor;
            const QStringList lines = QString::fromUtf8(p.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts);
            for (const QString& line : lines) {
                const QStringList cols = line.split('\t', Qt::SkipEmptyParts);
                if (cols.size() >= 2 && cols[1].endsWith(".monitor")) {
                    if (line.contains("RUNNING")) return cols[1];
                    if (firstMonitor.isEmpty()) firstMonitor = cols[1];
                }
            }
            if (!firstMonitor.isEmpty()) return firstMonitor;
        }
    }
    return "default";
}

QString resolveMicrophoneSource() {
    QString pactl = QStandardPaths::findExecutable("pactl");
    if (pactl.isEmpty()) {
        return "default";
    }
    // Primary: get default source name and ensure it is not a .monitor loopback
    {
        QProcess p;
        p.start(pactl, {"get-default-source"});
        if (p.waitForFinished(1000) && p.exitCode() == 0) {
            QString src = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
            if (!src.isEmpty() && src != "@DEFAULT_SOURCE@" && !src.endsWith(".monitor")) {
                return src;
            }
        }
    }
    // Fallback: inspect `pactl list short sources` for any non-.monitor physical input
    {
        QProcess p;
        p.start(pactl, {"list", "short", "sources"});
        if (p.waitForFinished(1000) && p.exitCode() == 0) {
            QString firstMic;
            const QStringList lines = QString::fromUtf8(p.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts);
            for (const QString& line : lines) {
                const QStringList cols = line.split('\t', Qt::SkipEmptyParts);
                if (cols.size() >= 2 && !cols[1].endsWith(".monitor")) {
                    if (line.contains("RUNNING")) return cols[1];
                    if (firstMic.isEmpty()) firstMic = cols[1];
                }
            }
            if (!firstMic.isEmpty()) return firstMic;
        }
    }
    return "default";
}

QRect alignEvenRegion(const QRect& region) {
    int x = std::max(0, region.x());
    int y = std::max(0, region.y());
    int w = std::max(16, region.width());
    int h = std::max(16, region.height());

    // Clamp strictly inside physical root screen bounds so x11grab/Wayland never fails by 1px on HiDPI rounding!
    if (!isWaylandRuntime()) {
        if (Display* dpy = XOpenDisplay(nullptr)) {
            int scr = DefaultScreen(dpy);
            int maxW = DisplayWidth(dpy, scr);
            int maxH = DisplayHeight(dpy, scr);
            XCloseDisplay(dpy);
            if (maxW >= 32 && maxH >= 32) {
                x = std::clamp(x, 0, maxW - 16);
                y = std::clamp(y, 0, maxH - 16);
                w = std::min(w, maxW - x);
                h = std::min(h, maxH - y);
            }
        }
    } else if (auto* screen = QGuiApplication::primaryScreen()) {
        const QSize sz = screen->size();
        const double dpr = screen->devicePixelRatio() > 0.1 ? screen->devicePixelRatio() : 1.0;
        const int maxW = static_cast<int>(sz.width() * dpr);
        const int maxH = static_cast<int>(sz.height() * dpr);
        if (maxW >= 32 && maxH >= 32) {
            x = std::clamp(x, 0, maxW - 16);
            y = std::clamp(y, 0, maxH - 16);
            w = std::min(w, maxW - x);
            h = std::min(h, maxH - y);
        }
    }

    w = std::max(16, w - (w % 2));
    h = std::max(16, h - (h % 2));
    return QRect(x, y, w, h);
}

QStringList buildFfmpegX11Args(const QRect& region,
                               const QString& outputPath,
                               const RecorderConfig& cfg,
                               const QString& displayEnv,
                               bool intermediateForGif) {
    QRect reg = alignEvenRegion(region);
    QString disp = displayEnv;
    if (disp.isEmpty()) {
        const char* envDisp = std::getenv("DISPLAY");
        disp = envDisp ? QString::fromLocal8Bit(envDisp) : ":0";
    }

    QString fmt = intermediateForGif ? "mkv" : cfg.format.toLower();
    int fps = (cfg.format.toLower() == "gif") ? cfg.gifFps : cfg.fps;

    QStringList args = {
        "-y", "-hide_banner", "-loglevel", "warning",
        "-thread_queue_size", "1024",
        "-f", "x11grab",
        "-framerate", QString::number(std::max(5, fps)),
        "-draw_mouse", cfg.drawMouse ? "1" : "0",
        "-video_size", QString("%1x%2").arg(reg.width()).arg(reg.height()),
        "-i", QString("%1+%2,%3").arg(disp).arg(reg.x()).arg(reg.y()),
    };

    const bool wantAudio = cfg.recordAudio && (fmt == "mp4" || fmt == "mkv") && !intermediateForGif;
    const QString srcMode = cfg.audioSource.trimmed().isEmpty() ? "monitor" : cfg.audioSource.trimmed();
    bool dualAudio = false;
    bool multiTrack = false;

    if (wantAudio) {
        if (srcMode == "multi") {
            QString mon = resolveSystemMonitorSource();
            QString mic = resolveMicrophoneSource();
            args << "-thread_queue_size" << "1024" << "-f" << "pulse" << "-i" << mon;
            args << "-thread_queue_size" << "1024" << "-f" << "pulse" << "-i" << mic;
            multiTrack = true;
        } else if (srcMode == "both") {
            QString mon = resolveSystemMonitorSource();
            QString mic = resolveMicrophoneSource();
            args << "-thread_queue_size" << "1024" << "-f" << "pulse" << "-i" << mon;
            args << "-thread_queue_size" << "1024" << "-f" << "pulse" << "-i" << mic;
            dualAudio = true;
        } else if (srcMode == "mic" || srcMode == "default") {
            QString mic = resolveMicrophoneSource();
            args << "-thread_queue_size" << "1024" << "-f" << "pulse" << "-i" << mic;
        } else if (srcMode == "monitor") {
            QString mon = resolveSystemMonitorSource();
            args << "-thread_queue_size" << "1024" << "-f" << "pulse" << "-i" << mon;
        } else {
            args << "-thread_queue_size" << "1024" << "-f" << "pulse" << "-i" << srcMode;
        }
    }

    if (wantAudio && multiTrack) {
        // Track 0: Mixed (default playback), Track 1: System Audio, Track 2: Microphone
        args << "-filter_complex"
             << "[1:a]aresample=async=1:first_pts=0,asplit=2[sys_mix][sys_iso];"
                "[2:a]aresample=async=1:first_pts=0,asplit=2[mic_mix][mic_iso];"
                "[sys_mix][mic_mix]amix=inputs=2:duration=longest:dropout_transition=0:normalize=0,alimiter=limit=0.95[a_mix]"
             << "-map" << "0:v" << "-map" << "[a_mix]" << "-map" << "[sys_iso]" << "-map" << "[mic_iso]"
             << "-metadata:s:a:0" << "title=Mixed" << "-metadata:s:a:0" << "handler_name=Mixed"
             << "-metadata:s:a:1" << "title=System Audio" << "-metadata:s:a:1" << "handler_name=System Audio"
             << "-metadata:s:a:2" << "title=Microphone" << "-metadata:s:a:2" << "handler_name=Microphone"
             << "-disposition:a:0" << "default" << "-disposition:a:1" << "0" << "-disposition:a:2" << "0";
    } else if (wantAudio && dualAudio) {
        args << "-filter_complex" << "[1:a][2:a]amix=inputs=2:duration=longest:dropout_transition=0[aout]"
             << "-map" << "0:v" << "-map" << "[aout]";
    } else if (wantAudio) {
        args << "-map" << "0:v" << "-map" << "1:a";
    }

    if (fmt == "mp4") {
        args << "-c:v" << "libx264" << "-preset" << "veryfast"
             << "-crf" << QString::number(cfg.crf)
             << "-pix_fmt" << "yuv420p" << "-movflags" << "+faststart";
        if (wantAudio) args << "-c:a" << "aac" << "-b:a" << "192k" << "-ac" << "2" << "-ar" << "48000";
    } else if (fmt == "mkv") {
        args << "-c:v" << "libx264" << "-preset" << "ultrafast"
             << "-crf" << QString::number(intermediateForGif ? 16 : cfg.crf)
             << "-pix_fmt" << "yuv420p";
        if (wantAudio) args << "-c:a" << "aac" << "-b:a" << "192k" << "-ac" << "2" << "-ar" << "48000";
    } else if (fmt == "webp") {
        args << "-c:v" << "libwebp" << "-lossless" << "0" << "-q:v" << "75"
             << "-loop" << "0" << "-preset" << "default" << "-an";
    } else {
        args << "-c:v" << "libx264" << "-preset" << "veryfast" << "-pix_fmt" << "yuv420p";
    }

    args << outputPath;
    return args;
}

bool convertVideoToGif(const QString& srcVideo, const QString& dstGif, int fps, QString* errOut) {
    QString ffmpeg = QStandardPaths::findExecutable("ffmpeg");
    if (ffmpeg.isEmpty()) {
        if (errOut) *errOut = "未找到 ffmpeg";
        return false;
    }
    QString vf = QString("fps=%1,split[s0][s1];[s0]palettegen=stats_mode=diff[p];[s1][p]paletteuse=dither=bayer:bayer_scale=3")
                     .arg(std::max(5, fps));
    QProcess proc;
    proc.start(ffmpeg, {"-y", "-hide_banner", "-loglevel", "warning", "-i", srcVideo, "-vf", vf, "-loop", "0", dstGif});
    if (!proc.waitForFinished(120000) || proc.exitCode() != 0) {
        if (errOut) *errOut = QString::fromUtf8(proc.readAllStandardError());
        return false;
    }
    return QFile::exists(dstGif);
}

X11ScreenRecorder::X11ScreenRecorder(const RecorderConfig& cfg) : cfg_(cfg) {}

X11ScreenRecorder::~X11ScreenRecorder() {
    forceCleanup();
}

RecorderState X11ScreenRecorder::state() const {
    std::signal(SIGPIPE, SIG_IGN);
    std::lock_guard<std::mutex> lock(mu_);
    return state_;
}

double X11ScreenRecorder::elapsedSeconds() const {
    std::lock_guard<std::mutex> lock(mu_);
    if (state_ == RecorderState::Idle) return 0.0;
    auto now = std::chrono::steady_clock::now();
    double paused = pausedTotalSec_;
    if (state_ == RecorderState::Paused) {
        paused += std::chrono::duration<double>(now - pauseTs_).count();
    }
    return std::max(0.0, std::chrono::duration<double>(now - startTs_).count() - paused);
}

QString X11ScreenRecorder::start(const QRect& region, QString* errOut) {
    if (isWaylandRuntime() && !std::getenv("DISPLAY")) {
        if (errOut) {
            *errOut = "当前 Wayland 会话无 XWayland (DISPLAY 未设置)，FFmpeg x11grab 不可用（需 PipeWire Portal 或 wf-recorder）";
        }
        return {};
    }
    QString ffmpeg = QStandardPaths::findExecutable("ffmpeg");
    if (ffmpeg.isEmpty()) {
        if (errOut) *errOut = "未找到 ffmpeg，请先运行: sudo apt install ffmpeg";
        return {};
    }

    std::lock_guard<std::mutex> lock(mu_);
    if (state_ != RecorderState::Idle) {
        if (errOut) *errOut = "已有录屏任务正在进行中";
        return {};
    }

    QDir().mkpath(cfg_.saveDir);
    QString ext = cfg_.format.toLower();
    QString stamp = QDateTime::currentDateTime().toString("yyyyMMdd_HHmmss");
    finalOutput_ = cfg_.saveDir + "/FanPin_Rec_" + stamp + "." + ext;

    bool isGif = (ext == "gif");
    QString targetPath = finalOutput_;
    if (isGif) {
        tempCapture_ = QDir::tempPath() + "/fanpin_rec_" + stamp + ".mkv";
        targetPath = tempCapture_;
    } else {
        tempCapture_.clear();
    }

    QStringList args = buildFfmpegX11Args(region, targetPath, cfg_, {}, isGif);

    int pipeIn[2] = {-1, -1};
    if (::pipe(pipeIn) != 0) {
        if (errOut) *errOut = "创建管道失败";
        return {};
    }

    std::vector<std::string> argStrs;
    argStrs.reserve(args.size() + 1);
    argStrs.push_back(ffmpeg.toStdString());
    for (const QString& a : args) {
        argStrs.push_back(a.toStdString());
    }
    std::vector<char*> argv;
    argv.reserve(argStrs.size() + 1);
    for (auto& s : argStrs) {
        argv.push_back(const_cast<char*>(s.c_str()));
    }
    argv.push_back(nullptr);

    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipeIn[0]);
        ::close(pipeIn[1]);
        if (errOut) *errOut = "fork 启动 FFmpeg 失败";
        return {};
    }

    if (pid == 0) {
        // Child process: isolate process group so signals don't leak, redirect stdin/stdout/stderr
        ::setsid();
        ::dup2(pipeIn[0], STDIN_FILENO);
        ::close(pipeIn[0]);
        ::close(pipeIn[1]);
        int devNull = ::open("/dev/null", O_WRONLY);
        if (devNull >= 0) {
            ::dup2(devNull, STDOUT_FILENO);
            ::close(devNull);
        }
        int logFd = ::open("/tmp/fanpin_ffmpeg.log", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (logFd >= 0) {
            ::dup2(logFd, STDERR_FILENO);
            ::close(logFd);
        }
        ::execvp(argv[0], argv.data());
        ::_exit(127);
    }

    // Parent process
    ::close(pipeIn[0]);
    pid_ = pid;
    stdinFd_ = pipeIn[1];
    state_ = RecorderState::Recording;
    startTs_ = std::chrono::steady_clock::now();
    pausedTotalSec_ = 0.0;

    ResourceGuard::global().registerCleanup("ffmpeg_recorder", [this]() { this->forceCleanup(); });
    return finalOutput_;
}

bool X11ScreenRecorder::pause() {
    std::lock_guard<std::mutex> lock(mu_);
    if (state_ != RecorderState::Recording || pid_ <= 0) return false;
    if (::kill(pid_, SIGSTOP) == 0) {
        state_ = RecorderState::Paused;
        pauseTs_ = std::chrono::steady_clock::now();
        return true;
    }
    return false;
}

bool X11ScreenRecorder::resume() {
    std::lock_guard<std::mutex> lock(mu_);
    if (state_ != RecorderState::Paused || pid_ <= 0) return false;
    if (::kill(pid_, SIGCONT) == 0) {
        pausedTotalSec_ += std::max(0.0, std::chrono::duration<double>(std::chrono::steady_clock::now() - pauseTs_).count());
        state_ = RecorderState::Recording;
        return true;
    }
    return false;
}

QString X11ScreenRecorder::stop(QString* errOut) {
    pid_t pid = -1;
    int stdinFd = -1;
    QString finalOut;
    QString tempCap;
    bool wasPaused = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (state_ == RecorderState::Idle || state_ == RecorderState::Finalizing) {
            return {};
        }
        wasPaused = (state_ == RecorderState::Paused);
        state_ = RecorderState::Finalizing;
        pid = pid_;
        stdinFd = stdinFd_;
        pid_ = -1;
        stdinFd_ = -1;
        finalOut = finalOutput_;
        tempCap = tempCapture_;
    }

    if (pid > 0) {
        if (wasPaused) {
            ::kill(pid, SIGCONT);
        }
        gracefulTerminate(pid, stdinFd, false);
    } else if (stdinFd >= 0) {
        ::close(stdinFd);
    }

    if (!tempCap.isEmpty() && QFile::exists(tempCap)) {
        bool ok = convertVideoToGif(tempCap, finalOut, cfg_.gifFps, errOut);
        QFile::remove(tempCap);
        if (!ok) {
            resetState();
            return {};
        }
    }

    resetState();
    return QFile::exists(finalOut) ? finalOut : QString();
}

void X11ScreenRecorder::cancel() {
    pid_t pid = -1;
    int stdinFd = -1;
    QString finalOut;
    QString tempCap;
    {
        std::lock_guard<std::mutex> lock(mu_);
        pid = pid_;
        stdinFd = stdinFd_;
        pid_ = -1;
        stdinFd_ = -1;
        finalOut = finalOutput_;
        tempCap = tempCapture_;
        state_ = RecorderState::Finalizing;
    }
    if (pid > 0) {
        ::kill(pid, SIGCONT);
        gracefulTerminate(pid, stdinFd, true);
    } else if (stdinFd >= 0) {
        ::close(stdinFd);
    }
    if (!tempCap.isEmpty()) QFile::remove(tempCap);
    if (!finalOut.isEmpty()) QFile::remove(finalOut);
    resetState();
}

void X11ScreenRecorder::forceCleanup() {
    pid_t pid = -1;
    int stdinFd = -1;
    QString tempCap;
    {
        std::lock_guard<std::mutex> lock(mu_);
        pid = pid_;
        stdinFd = stdinFd_;
        pid_ = -1;
        stdinFd_ = -1;
        tempCap = tempCapture_;
        tempCapture_.clear();
        state_ = RecorderState::Idle;
    }
    if (stdinFd >= 0) {
        ::close(stdinFd);
    }
    if (pid > 0) {
        ::kill(pid, SIGKILL);
        int status = 0;
        ::waitpid(pid, &status, 0);
    }
    if (!tempCap.isEmpty()) QFile::remove(tempCap);
}

void X11ScreenRecorder::gracefulTerminate(pid_t pid, int stdinFd, bool fast) {
    auto waitExitMs = [&](int ms) -> bool {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < deadline) {
            int status = 0;
            pid_t r = ::waitpid(pid, &status, WNOHANG);
            if (r == pid || r < 0) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        return false;
    };

    if (!fast && stdinFd >= 0) {
        ssize_t n = ::write(stdinFd, "q\n", 2);
        (void)n;
        ::close(stdinFd);
        stdinFd = -1;
        if (waitExitMs(4000)) return;
    } else if (stdinFd >= 0) {
        ::close(stdinFd);
        stdinFd = -1;
    }

    ::kill(pid, SIGINT);
    if (waitExitMs(3000)) return;

    ::kill(pid, SIGTERM);
    if (waitExitMs(2000)) return;

    ::kill(pid, SIGKILL);
    int status = 0;
    ::waitpid(pid, &status, 0);
}

void X11ScreenRecorder::resetState() {
    std::lock_guard<std::mutex> lock(mu_);
    pid_ = -1;
    stdinFd_ = -1;
    tempCapture_.clear();
    state_ = RecorderState::Idle;
    ResourceGuard::global().unregisterCleanup("ffmpeg_recorder");
}

} // namespace fanpin
