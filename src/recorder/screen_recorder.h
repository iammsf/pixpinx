#pragma once

#include <QRect>
#include <QSize>
#include <QString>
#include <QStringList>
#include <atomic>
#include <chrono>
#include <mutex>
#include <sys/types.h>
#include <thread>

#include "core/config.h"

namespace fanpin {

enum class RecorderState { Idle, Recording, Paused, Finalizing };

QRect alignEvenRegion(const QRect& region);
QString resolveSystemMonitorSource();
QString resolveMicrophoneSource();

QStringList buildFfmpegX11Args(const QRect& region,
                               const QString& outputPath,
                               const RecorderConfig& cfg,
                               const QString& displayEnv = {},
                               bool intermediateForGif = false);

QStringList buildFfmpegRawVideoArgs(const QSize& frameSize,
                                    const QString& pixFmt,
                                    const QString& outputPath,
                                    const RecorderConfig& cfg,
                                    bool intermediateForGif = false);

bool convertVideoToGif(const QString& srcVideo, const QString& dstGif, int fps = 12, QString* errOut = nullptr);

class X11ScreenRecorder {
public:
    explicit X11ScreenRecorder(const RecorderConfig& cfg);
    ~X11ScreenRecorder();

    QString start(const QRect& region, QString* errOut = nullptr);
    bool pause();
    bool resume();
    QString stop(QString* errOut = nullptr);
    void cancel();
    void forceCleanup();

    RecorderState state() const;
    double elapsedSeconds() const;

private:
    QString startWaylandKWin(const QRect& region,
                             const QString& ffmpeg,
                             const QString& targetPath,
                             bool isGif,
                             QString* errOut);
    void stopCaptureThread();
    void gracefulTerminate(pid_t pid, int stdinFd, bool fast, bool isRawPipe);
    void resetState();

    RecorderConfig cfg_;
    mutable std::mutex mu_;
    RecorderState state_ = RecorderState::Idle;
    bool waylandMode_ = false;
    pid_t pid_ = -1;
    int stdinFd_ = -1;
    QString finalOutput_;
    QString tempCapture_;
    std::atomic<bool> stopCapture_{false};
    std::atomic<bool> pausedCapture_{false};
    std::thread captureThread_;
    std::chrono::steady_clock::time_point startTs_;
    std::chrono::steady_clock::time_point pauseTs_;
    double pausedTotalSec_ = 0.0;
};

} // namespace fanpin
