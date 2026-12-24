#include "recorder/screen_recorder.h"
#include "core/platform.h"

#include <QByteArray>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusInterface>
#include <QDBusPendingCall>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QProcess>
#include <QScreen>
#include <QStandardPaths>
#include <QUuid>
#include <QVariantMap>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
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

namespace {

void appendAudioInputArgs(QStringList& args, const RecorderConfig& cfg, bool wantAudio, bool& dualAudio, bool& multiTrack) {
    dualAudio = false;
    multiTrack = false;
    if (!wantAudio) return;

    const QString srcMode = cfg.audioSource.trimmed().isEmpty() ? "monitor" : cfg.audioSource.trimmed();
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

void appendAudioMapAndOutputArgs(QStringList& args,
                                 const RecorderConfig& cfg,
                                 const QString& fmt,
                                 bool intermediateForGif,
                                 bool wantAudio,
                                 bool dualAudio,
                                 bool multiTrack,
                                 bool shortest) {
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

    if (shortest && wantAudio) {
        args << "-shortest";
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
}

bool writeAllBytes(int fd, const uchar* data, size_t totalBytes, const std::atomic<bool>& stopFlag, int timeoutMs = 2000) {
    size_t written = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (written < totalBytes) {
        if (stopFlag.load(std::memory_order_relaxed)) {
            return false;
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return false;
        }
        const int waitMs = static_cast<int>(std::min<int64_t>(
            50, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count()));
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        const int pr = ::poll(&pfd, 1, std::max(1, waitMs));
        if (pr < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (pr == 0) {
            continue;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
            return false;
        }
        const ssize_t n = ::write(fd, data + written, totalBytes - written);
        if (n > 0) {
            written += static_cast<size_t>(n);
        } else if (n < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

double currentPrimaryDpr() {
    if (auto* s = QGuiApplication::primaryScreen()) {
        double dpr = s->devicePixelRatio();
        if (dpr > 0.1) return dpr;
    }
    return 1.0;
}

// Captures a single region frame via org.kde.KWin.ScreenShot2 into BGRA bytes.
// logicalRect is passed directly to KWin CaptureArea with native-resolution: true, so KWin
// itself applies the true compositor scale (e.g. 1.3x) without relying on Qt's integer DPR (2.0).
// If targetSize is empty on probe frame 0, it is filled with KWin's native size aligned down to even.
bool captureKWinFrameBgra(QDBusInterface& kwin,
                          const QRect& logicalRect,
                          QSize& targetSize,
                          bool includeCursor,
                          bool& useWorkspaceFallback,
                          std::vector<uchar>& rawScratch,
                          std::vector<uchar>& outBgra,
                          const std::atomic<bool>& stopFlag,
                          int timeoutMs,
                          QString* errOut) {
    if (!kwin.isValid()) {
        if (errOut) *errOut = "org.kde.KWin.ScreenShot2 D-Bus 接口不可用";
        return false;
    }

    int pipeFds[2] = {-1, -1};
    if (::pipe2(pipeFds, O_CLOEXEC | O_NONBLOCK) != 0) {
        if (errOut) *errOut = "pipe2 创建失败";
        return false;
    }

    QVariantMap options;
    options["native-resolution"] = true;
    options["include-cursor"] = includeCursor;

    QDBusUnixFileDescriptor fdArg(pipeFds[1]);
    ::close(pipeFds[1]);

    QDBusPendingCall pending = useWorkspaceFallback
        ? kwin.asyncCall("CaptureWorkspace", options, QVariant::fromValue(fdArg))
        : kwin.asyncCall("CaptureArea",
                         static_cast<qint32>(logicalRect.x()),
                         static_cast<qint32>(logicalRect.y()),
                         static_cast<quint32>(std::max(1, logicalRect.width())),
                         static_cast<quint32>(std::max(1, logicalRect.height())),
                         options,
                         QVariant::fromValue(fdArg));

    // Drop our duplicate fd so the read loop observes EOF immediately when KWin closes its end
    fdArg = QDBusUnixFileDescriptor();

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(200, timeoutMs));
    bool timedOut = false;
    bool aborted = false;

    rawScratch.clear();
    uchar chunk[65536];
    for (;;) {
        if (stopFlag.load(std::memory_order_relaxed)) {
            aborted = true;
            break;
        }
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
            if (pending.isFinished() && !rawScratch.empty()) {
                // Drain remaining bytes non-blockingly and exit
                for (;;) {
                    const ssize_t n = ::read(pipeFds[0], chunk, sizeof(chunk));
                    if (n > 0) {
                        rawScratch.insert(rawScratch.end(), chunk, chunk + n);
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
            const ssize_t n = ::read(pipeFds[0], chunk, sizeof(chunk));
            if (n > 0) {
                rawScratch.insert(rawScratch.end(), chunk, chunk + n);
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

    if (aborted) {
        if (errOut) *errOut = "录屏已停止，中断帧捕获";
        return false;
    }

    while (!pending.isFinished()) {
        if (stopFlag.load(std::memory_order_relaxed)) {
            if (errOut) *errOut = "录屏已停止，中断 D-Bus 等待";
            return false;
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            timedOut = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    if (timedOut && !pending.isFinished()) {
        if (errOut) *errOut = "KWin ScreenShot2 响应超时";
        return false;
    }

    QDBusPendingReply<QVariantMap> reply = pending;
    if (!reply.isValid()) {
        const QString errName = reply.error().name();
        const QString errMsg = reply.error().message();
        if (!useWorkspaceFallback && (errName.contains("UnknownMethod") || errName.contains("InvalidArgs"))) {
            useWorkspaceFallback = true;
            return captureKWinFrameBgra(kwin, logicalRect, targetSize, includeCursor,
                                        useWorkspaceFallback, rawScratch, outBgra, stopFlag, timeoutMs, errOut);
        }
        if (errOut) {
            if (errName.contains("NoAuthorized")) {
                *errOut = "KWin ScreenShot2 未授权：请通过应用菜单或桌面图标启动 FanPin，不要直接从终端运行";
            } else {
                *errOut = QString("KWin ScreenShot2 失败 (%1): %2").arg(errName, errMsg);
            }
        }
        return false;
    }

    const QVariantMap meta = reply.value();
    const int w = meta.value("width").toInt();
    const int h = meta.value("height").toInt();
    const int stride = meta.value("stride").toInt();
    const int qtFmt = meta.value("format").toInt();
    if (w <= 0 || h <= 0 || stride <= 0 || rawScratch.size() < static_cast<size_t>(stride) * static_cast<size_t>(h)) {
        if (errOut) *errOut = "KWin ScreenShot2 返回了无效帧数据";
        return false;
    }

    QImage::Format fmt = static_cast<QImage::Format>(qtFmt);
    if (fmt <= QImage::Format_Invalid || fmt >= QImage::NImageFormats) {
        fmt = QImage::Format_ARGB32_Premultiplied;
    }

    QRect wsCrop;
    if (useWorkspaceFallback) {
        QRect deskLogical(0, 0, 1920, 1080);
        if (const auto screens = QGuiApplication::screens(); !screens.isEmpty()) {
            deskLogical = QRect();
            for (auto* s : screens) deskLogical = deskLogical.united(s->geometry());
        }
        const double scaleX = deskLogical.width() > 0 ? static_cast<double>(w) / deskLogical.width() : 1.0;
        const double scaleY = deskLogical.height() > 0 ? static_cast<double>(h) / deskLogical.height() : 1.0;
        const QRect local = logicalRect.translated(-deskLogical.topLeft());
        wsCrop = QRect(static_cast<int>(std::lround(local.x() * scaleX)),
                       static_cast<int>(std::lround(local.y() * scaleY)),
                       std::max(16, static_cast<int>(std::lround(local.width() * scaleX))),
                       std::max(16, static_cast<int>(std::lround(local.height() * scaleY))))
                     .intersected(QRect(0, 0, w, h));
    }

    if (targetSize.isEmpty()) {
        const int srcW = useWorkspaceFallback && !wsCrop.isEmpty() ? wsCrop.width() : w;
        const int srcH = useWorkspaceFallback && !wsCrop.isEmpty() ? wsCrop.height() : h;
        targetSize = QSize(std::max(16, srcW - (srcW % 2)),
                           std::max(16, srcH - (srcH % 2)));
    }

    const int targetW = targetSize.width();
    const int targetH = targetSize.height();
    const size_t expectedBytes = static_cast<size_t>(targetW) * static_cast<size_t>(targetH) * 4u;
    if (outBgra.size() != expectedBytes) {
        outBgra.resize(expectedBytes);
    }

    // Fast path: exact dimensions & native little-endian BGRA layout
    const bool isNativeBgra = (fmt == QImage::Format_ARGB32_Premultiplied ||
                               fmt == QImage::Format_ARGB32 ||
                               fmt == QImage::Format_RGB32);
    if (!useWorkspaceFallback && isNativeBgra && w == targetW && h == targetH && stride == targetW * 4) {
        std::memcpy(outBgra.data(), rawScratch.data(), expectedBytes);
        return true;
    }

    QImage view(rawScratch.data(), w, h, stride, fmt);
    QImage cropped = (useWorkspaceFallback && !wsCrop.isEmpty()) ? view.copy(wsCrop) : view;

    if (cropped.width() != targetW || cropped.height() != targetH) {
        if (cropped.width() >= targetW && cropped.height() >= targetH &&
            cropped.width() <= targetW + 4 && cropped.height() <= targetH + 4) {
            cropped = cropped.copy(0, 0, targetW, targetH);
        } else {
            cropped = cropped.scaled(targetW, targetH, Qt::IgnoreAspectRatio, Qt::FastTransformation);
        }
    }

    QImage bgra = cropped.convertToFormat(QImage::Format_ARGB32);
    const size_t rowBytes = static_cast<size_t>(targetW) * 4u;
    for (int y = 0; y < targetH; ++y) {
        std::memcpy(outBgra.data() + static_cast<size_t>(y) * rowBytes, bgra.constScanLine(y), rowBytes);
    }
    return true;
}

} // namespace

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
        const int maxW = static_cast<int>(std::lround(sz.width() * dpr));
        const int maxH = static_cast<int>(std::lround(sz.height() * dpr));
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
    bool dualAudio = false;
    bool multiTrack = false;
    appendAudioInputArgs(args, cfg, wantAudio, dualAudio, multiTrack);
    appendAudioMapAndOutputArgs(args, cfg, fmt, intermediateForGif, wantAudio, dualAudio, multiTrack, false);
    args << outputPath;
    return args;
}

QStringList buildFfmpegRawVideoArgs(const QSize& frameSize,
                                    const QString& pixFmt,
                                    const QString& outputPath,
                                    const RecorderConfig& cfg,
                                    bool intermediateForGif) {
    const int w = std::max(16, frameSize.width() - (frameSize.width() % 2));
    const int h = std::max(16, frameSize.height() - (frameSize.height() % 2));
    const QString fmt = intermediateForGif ? "mkv" : cfg.format.toLower();
    const int fps = std::max(5, (cfg.format.toLower() == "gif") ? cfg.gifFps : cfg.fps);

    QStringList args = {
        "-y", "-hide_banner", "-loglevel", "warning",
        "-thread_queue_size", "64",
        "-f", "rawvideo",
        "-pixel_format", pixFmt.isEmpty() ? "bgra" : pixFmt,
        "-video_size", QString("%1x%2").arg(w).arg(h),
        "-framerate", QString::number(fps),
        "-i", "pipe:0",
    };

    const bool wantAudio = cfg.recordAudio && (fmt == "mp4" || fmt == "mkv") && !intermediateForGif;
    bool dualAudio = false;
    bool multiTrack = false;
    appendAudioInputArgs(args, cfg, wantAudio, dualAudio, multiTrack);
    appendAudioMapAndOutputArgs(args, cfg, fmt, intermediateForGif, wantAudio, dualAudio, multiTrack, true);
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

QString X11ScreenRecorder::startWaylandKWin(const QRect& region,
                                            const QString& ffmpeg,
                                            const QString& targetPath,
                                            bool isGif,
                                            QString* errOut) {
    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected() || !bus.interface() || !bus.interface()->isServiceRegistered("org.kde.KWin")) {
        if (errOut) {
            *errOut = "当前 Wayland 会话不支持 KWin ScreenShot2，且未安装 wf-recorder/PipeWire 录屏后端；已阻止使用会录出黑屏的 x11grab";
        }
        return {};
    }

    // region is already in global Wayland logical coordinates — pass it straight to KWin CaptureArea!
    // Never divide by QScreen::devicePixelRatio() (Qt 6 Wayland reports integer 2.0 on 1.3x fractional scale).
    const QRect logicalRect(std::max(0, region.x()),
                            std::max(0, region.y()),
                            std::max(16, region.width()),
                            std::max(16, region.height()));

    // Probe frame 0 BEFORE spawning FFmpeg so permission/DBus errors fail immediately & cleanly
    // and KWin itself tells us the exact native physical resolution (e.g. 1.3x scaled).
    bool useWorkspaceFallback = false;
    QSize targetSize;
    std::vector<uchar> rawScratch;
    std::vector<uchar> firstFrame;
    {
        QDBusInterface kwinProbe("org.kde.KWin",
                                 "/org/kde/KWin/ScreenShot2",
                                 "org.kde.KWin.ScreenShot2",
                                 bus);
        QString probeErr;
        std::atomic<bool> probeAbort{false};
        if (!captureKWinFrameBgra(kwinProbe, logicalRect, targetSize, cfg_.drawMouse,
                                  useWorkspaceFallback, rawScratch, firstFrame, probeAbort, 3000, &probeErr)) {
            qWarning().noquote() << "[recorder] Wayland KWin ScreenShot2 probe failed:" << probeErr;
            if (errOut) *errOut = probeErr;
            return {};
        }
    }

    const int fps = std::max(5, isGif ? cfg_.gifFps : cfg_.fps);
    QStringList args = buildFfmpegRawVideoArgs(targetSize, "bgra", targetPath, cfg_, isGif);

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

    ::close(pipeIn[0]);
    const int writeFd = pipeIn[1];
    // Make ffmpeg stdin write end non-blocking so writeAllBytes() with poll() can always abort on stop
    const int fl = ::fcntl(writeFd, F_GETFL, 0);
    if (fl >= 0) {
        ::fcntl(writeFd, F_SETFL, fl | O_NONBLOCK);
    }

    waylandMode_ = true;
    pid_ = pid;
    stdinFd_ = writeFd;
    state_ = RecorderState::Recording;
    startTs_ = std::chrono::steady_clock::now();
    pausedTotalSec_ = 0.0;
    stopCapture_.store(false);
    pausedCapture_.store(false);

    const bool drawMouse = cfg_.drawMouse;
    captureThread_ = std::thread([this, writeFd, logicalRect, targetSize, drawMouse, fps,
                                  useWorkspaceFallback, firstFrame = std::move(firstFrame)]() mutable {
        const QString connName = "fanpin_rec_kwin_" + QUuid::createUuid().toString(QUuid::Id128);
        {
            QDBusConnection threadBus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, connName);
            QDBusInterface kwin("org.kde.KWin",
                                "/org/kde/KWin/ScreenShot2",
                                "org.kde.KWin.ScreenShot2",
                                threadBus);

            const auto frameInterval = std::chrono::duration<double>(1.0 / static_cast<double>(fps));
            std::vector<uchar> scratch;
            std::vector<uchar> frame = std::move(firstFrame);
            int64_t framesWritten = 0;

            auto recStart = std::chrono::steady_clock::now();
            // Immediately push frame 0 so FFmpeg starts encoding without waiting
            if (!writeAllBytes(writeFd, frame.data(), frame.size(), stopCapture_)) {
                return;
            }
            framesWritten = 1;

            while (!stopCapture_.load(std::memory_order_relaxed)) {
                if (pausedCapture_.load(std::memory_order_relaxed)) {
                    auto pStart = std::chrono::steady_clock::now();
                    while (pausedCapture_.load(std::memory_order_relaxed) &&
                           !stopCapture_.load(std::memory_order_relaxed)) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(15));
                    }
                    recStart += (std::chrono::steady_clock::now() - pStart);
                    continue;
                }

                // Wait until next scheduled frame slot if we are ahead of real time
                const auto nextTarget = recStart + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                                       frameInterval * static_cast<double>(framesWritten));
                const auto nowBefore = std::chrono::steady_clock::now();
                if (nextTarget > nowBefore) {
                    const auto waitDur = nextTarget - nowBefore;
                    if (waitDur > std::chrono::milliseconds(1)) {
                        std::this_thread::sleep_for(waitDur);
                    }
                }
                if (stopCapture_.load(std::memory_order_relaxed) ||
                    pausedCapture_.load(std::memory_order_relaxed)) {
                    continue;
                }

                QString frameErr;
                if (!captureKWinFrameBgra(kwin, logicalRect, targetSize, drawMouse,
                                          useWorkspaceFallback, scratch, frame, stopCapture_, 1500, &frameErr)) {
                    if (!stopCapture_.load(std::memory_order_relaxed)) {
                        qWarning().noquote() << "[recorder] KWin capture frame error:" << frameErr;
                        std::this_thread::sleep_for(std::chrono::milliseconds(15));
                    }
                    continue;
                }

                // Pace video PTS strictly to wall-clock elapsed time by duplicating the latest frame if capture lags
                const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - recStart).count();
                const int64_t expectedFrames = std::max<int64_t>(framesWritten + 1, static_cast<int64_t>(std::llround(elapsed * fps)));
                const int64_t emitCount = std::clamp<int64_t>(expectedFrames - framesWritten, 1, 6);

                for (int64_t i = 0; i < emitCount; ++i) {
                    if (!writeAllBytes(writeFd, frame.data(), frame.size(), stopCapture_)) {
                        return;
                    }
                    ++framesWritten;
                }
            }
        }
        QDBusConnection::disconnectFromBus(connName);
    });

    qInfo().noquote() << QString("[recorder] Wayland KWin ScreenShot2 backend started: logical=%1x%2@%3,%4 native=%5x%6 fps=%7 cursor=%8 fallbackWorkspace=%9")
                             .arg(logicalRect.width()).arg(logicalRect.height()).arg(logicalRect.x()).arg(logicalRect.y())
                             .arg(targetSize.width()).arg(targetSize.height())
                             .arg(fps).arg(cfg_.drawMouse ? 1 : 0).arg(useWorkspaceFallback ? 1 : 0);

    ResourceGuard::global().registerCleanup("ffmpeg_recorder", [this]() { this->forceCleanup(); });
    return finalOutput_;
}

QString X11ScreenRecorder::start(const QRect& region, QString* errOut) {
    std::signal(SIGPIPE, SIG_IGN);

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

    // On native Wayland (including KDE Plasma 6 with XWayland DISPLAY=:0), NEVER use x11grab
    // because x11grab records solid black for all native Wayland windows!
    if (isWaylandRuntime()) {
        return startWaylandKWin(region, ffmpeg, targetPath, isGif, errOut);
    }

    // On X11, convert the incoming logical region to physical pixels once for x11grab.
    const double x11Dpr = currentPrimaryDpr();
    const QRect physRegion(static_cast<int>(std::lround(region.x() * x11Dpr)),
                           static_cast<int>(std::lround(region.y() * x11Dpr)),
                           std::max(16, static_cast<int>(std::lround(region.width() * x11Dpr))),
                           std::max(16, static_cast<int>(std::lround(region.height() * x11Dpr))));
    QStringList args = buildFfmpegX11Args(physRegion, targetPath, cfg_, {}, isGif);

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
    waylandMode_ = false;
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
    if (waylandMode_) {
        pausedCapture_.store(true);
    }
    if (::kill(pid_, SIGSTOP) == 0) {
        state_ = RecorderState::Paused;
        pauseTs_ = std::chrono::steady_clock::now();
        return true;
    }
    if (waylandMode_) {
        pausedCapture_.store(false);
    }
    return false;
}

bool X11ScreenRecorder::resume() {
    std::lock_guard<std::mutex> lock(mu_);
    if (state_ != RecorderState::Paused || pid_ <= 0) return false;
    if (::kill(pid_, SIGCONT) == 0) {
        pausedTotalSec_ += std::max(0.0, std::chrono::duration<double>(std::chrono::steady_clock::now() - pauseTs_).count());
        state_ = RecorderState::Recording;
        if (waylandMode_) {
            pausedCapture_.store(false);
        }
        return true;
    }
    return false;
}

void X11ScreenRecorder::stopCaptureThread() {
    stopCapture_.store(true);
    pausedCapture_.store(false);
    if (captureThread_.joinable()) {
        captureThread_.join();
    }
}

QString X11ScreenRecorder::stop(QString* errOut) {
    pid_t pid = -1;
    int stdinFd = -1;
    bool isRawPipe = false;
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
        isRawPipe = waylandMode_;
        pid_ = -1;
        stdinFd_ = -1;
        finalOut = finalOutput_;
        tempCap = tempCapture_;
    }

    if (isRawPipe) {
        stopCaptureThread();
    }

    if (pid > 0) {
        if (wasPaused) {
            ::kill(pid, SIGCONT);
        }
        gracefulTerminate(pid, stdinFd, false, isRawPipe);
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
    bool isRawPipe = false;
    QString finalOut;
    QString tempCap;
    {
        std::lock_guard<std::mutex> lock(mu_);
        pid = pid_;
        stdinFd = stdinFd_;
        isRawPipe = waylandMode_;
        pid_ = -1;
        stdinFd_ = -1;
        finalOut = finalOutput_;
        tempCap = tempCapture_;
        state_ = RecorderState::Finalizing;
    }
    if (isRawPipe) {
        stopCaptureThread();
    }
    if (pid > 0) {
        ::kill(pid, SIGCONT);
        gracefulTerminate(pid, stdinFd, true, isRawPipe);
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
    bool isRawPipe = false;
    QString tempCap;
    {
        std::lock_guard<std::mutex> lock(mu_);
        pid = pid_;
        stdinFd = stdinFd_;
        isRawPipe = waylandMode_;
        pid_ = -1;
        stdinFd_ = -1;
        tempCap = tempCapture_;
        tempCapture_.clear();
        state_ = RecorderState::Idle;
    }
    if (isRawPipe) {
        stopCapture_.store(true);
        pausedCapture_.store(false);
    }
    if (stdinFd >= 0) {
        ::close(stdinFd);
    }
    if (pid > 0) {
        ::kill(-pid, SIGKILL);
        ::kill(pid, SIGKILL);
        int status = 0;
        ::waitpid(pid, &status, 0);
    }
    if (captureThread_.joinable()) {
        captureThread_.join();
    }
    if (!tempCap.isEmpty()) QFile::remove(tempCap);
}

void X11ScreenRecorder::gracefulTerminate(pid_t pid, int stdinFd, bool fast, bool isRawPipe) {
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
        if (!isRawPipe) {
            ssize_t n = ::write(stdinFd, "q\n", 2);
            (void)n;
        }
        // For rawvideo pipe:0, closing stdin sends EOF so FFmpeg cleanly flushes video + moov atom
        ::close(stdinFd);
        stdinFd = -1;
        if (waitExitMs(isRawPipe ? 6000 : 4000)) return;
    } else if (stdinFd >= 0) {
        ::close(stdinFd);
        stdinFd = -1;
    }

    ::kill(-pid, SIGINT);
    ::kill(pid, SIGINT);
    if (waitExitMs(3000)) return;

    ::kill(-pid, SIGTERM);
    ::kill(pid, SIGTERM);
    if (waitExitMs(2000)) return;

    ::kill(-pid, SIGKILL);
    ::kill(pid, SIGKILL);
    int status = 0;
    ::waitpid(pid, &status, 0);
}

void X11ScreenRecorder::resetState() {
    std::lock_guard<std::mutex> lock(mu_);
    pid_ = -1;
    stdinFd_ = -1;
    waylandMode_ = false;
    tempCapture_.clear();
    state_ = RecorderState::Idle;
    ResourceGuard::global().unregisterCleanup("ffmpeg_recorder");
}

} // namespace fanpin
