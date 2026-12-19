#pragma once

#include <QString>

namespace pixpinx {

struct HotkeyConfig {
    QString capture = "Ctrl+1";
    QString pin = "Ctrl+2";
    QString record = "Ctrl+Shift+R";
    QString ocr = "Ctrl+Shift+O";
    QString longCapture = "Ctrl+Shift+L";
};

struct CaptureConfig {
    QString saveDir;
    QString imageFormat = "png";
    int jpgQuality = 92;
    bool autoDetectWindows = true;
    bool showMagnifier = true;
    QString colorFormat = "HEX";
    int longScrollIntervalMs = 280;
    int longScrollSteps = 3;
};

struct PinConfig {
    double defaultOpacity = 1.0;
    bool autoOcrOnPin = false;
    bool textSelectableDefault = false;
    int borderWidth = 1;
    double wheelZoomStep = 0.1;
};

struct OcrConfig {
    QString languages = "ppocr_v4";
    bool autoCopy = false;
};

struct RecorderConfig {
    QString saveDir;
    QString format = "mp4"; // mp4 | gif | webp | mkv
    int fps = 30;
    int gifFps = 12;
    int crf = 20;
    bool drawMouse = true;
    bool recordAudio = false;
    QString audioSource = "monitor"; // monitor | mic | both | multi
    int maxDurationSec = 3600;
};

struct AppConfig {
    QString theme = "system"; // system | dark | light
    bool autoStart = true;
    HotkeyConfig hotkeys;
    CaptureConfig capture;
    PinConfig pin;
    OcrConfig ocr;
    RecorderConfig recorder;

    static AppConfig defaults();
};

bool syncAutostartDesktopEntry(bool enabled, const QString& execPath = {});

class ConfigManager {
public:
    explicit ConfigManager(const QString& customPath = {});
    AppConfig load();
    bool save(const AppConfig& cfg);
    const AppConfig& current() const { return config_; }
    QString path() const { return path_; }

private:
    QString path_;
    AppConfig config_;
};

} // namespace pixpinx
