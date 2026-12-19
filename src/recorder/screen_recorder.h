#pragma once

#include <QRect>
#include <QString>
#include <QStringList>
#include <chrono>
#include <mutex>
#include <sys/types.h>

#include "core/config.h"

namespace pixpinx {

enum class RecorderState { Idle, Recording, Paused, Finalizing };

QRect alignEvenRegion(const QRect& region);
QString resolveSystemMonitorSource();
QString resolveMicrophoneSource();

QStringList buildFfmpegX11Args(const QRect& region,
                               const QString& outputPath,
                               const RecorderConfig& cfg,
                               const QString& displayEnv = {},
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
    void gracefulTerminate(pid_t pid, int stdinFd, bool fast);
    void resetState();

    RecorderConfig cfg_;
    mutable std::mutex mu_;
    RecorderState state_ = RecorderState::Idle;
    pid_t pid_ = -1;
    int stdinFd_ = -1;
    QString finalOutput_;
    QString tempCapture_;
    std::chrono::steady_clock::time_point startTs_;
    std::chrono::steady_clock::time_point pauseTs_;
    double pausedTotalSec_ = 0.0;
};

} // namespace pixpinx
