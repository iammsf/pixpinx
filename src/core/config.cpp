#include "core/config.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <algorithm>

namespace pixpinx {

bool syncAutostartDesktopEntry(bool enabled, const QString& execPath) {
    QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    if (cfgDir.isEmpty()) cfgDir = QDir::homePath() + "/.config";
    QString autoDir = cfgDir + "/autostart";
    QString desktopFile = autoDir + "/pixpinx.desktop";

    if (!enabled) {
        if (QFile::exists(desktopFile)) {
            return QFile::remove(desktopFile);
        }
        return true; // Idempotent
    }

    QDir().mkpath(autoDir);
    QString bin = execPath;
    if (bin.isEmpty()) {
        bin = QCoreApplication::applicationFilePath();
    }
    if (bin.isEmpty()) {
        bin = QDir::homePath() + "/.local/bin/pixpinx";
    }

    QString content = QString(
        "[Desktop Entry]\n"
        "Type=Application\n"
        "Name=PixPinX\n"
        "GenericName=Screenshot, Pin, OCR & Screen Recorder\n"
        "Comment=Native Linux X11 Screenshot, Pin-to-Screen, PP-OCRv4 Offline OCR & Screen Recorder\n"
        "Exec=env QT_QPA_PLATFORM=xcb %1\n"
        "Terminal=false\n"
        "Categories=Utility;Graphics;AudioVideo;\n"
        "StartupNotify=false\n"
        "X-GNOME-Autostart-enabled=true\n"
    ).arg(bin);

    QSaveFile sf(desktopFile);
    if (!sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    sf.write(content.toUtf8());
    return sf.commit();
}

AppConfig AppConfig::defaults() {
    AppConfig cfg;
    QString picDir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (picDir.isEmpty()) picDir = QDir::homePath() + "/Pictures";
    cfg.capture.saveDir = picDir + "/PixPinX";

    QString vidDir = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (vidDir.isEmpty()) vidDir = QDir::homePath() + "/Videos";
    cfg.recorder.saveDir = vidDir + "/PixPinX";
    return cfg;
}

ConfigManager::ConfigManager(const QString& customPath) {
    if (!customPath.isEmpty()) {
        path_ = customPath;
    } else {
        QString cfgDir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
        if (cfgDir.isEmpty()) cfgDir = QDir::homePath() + "/.config";
        path_ = cfgDir + "/pixpinx/config.json";
    }
    config_ = load();
}

AppConfig ConfigManager::load() {
    AppConfig cfg = AppConfig::defaults();
    QFile f(path_);
    if (!f.exists()) {
        save(cfg);
        return cfg;
    }
    if (!f.open(QIODevice::ReadOnly)) {
        return cfg;
    }
    QJsonParseError err{};
    QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    f.close();

    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        // Backup corrupted config and recover cleanly
        QFile::remove(path_ + ".bak");
        QFile::rename(path_, path_ + ".bak");
        save(cfg);
        return cfg;
    }

    QJsonObject root = doc.object();
    QString theme = root.value("theme").toString("system");
    cfg.theme = (theme == "light" || theme == "dark" || theme == "system") ? theme : "system";
    cfg.autoStart = root.value("autoStart").toBool(true);

    if (root.contains("hotkeys") && root["hotkeys"].isObject()) {
        auto o = root["hotkeys"].toObject();
        cfg.hotkeys.capture = o.value("capture").toString(cfg.hotkeys.capture);
        cfg.hotkeys.pin = o.value("pin").toString(cfg.hotkeys.pin);
        cfg.hotkeys.record = o.value("record").toString(cfg.hotkeys.record);
        cfg.hotkeys.ocr = o.value("ocr").toString(cfg.hotkeys.ocr);
        cfg.hotkeys.longCapture = o.value("longCapture").toString(cfg.hotkeys.longCapture);
    }

    if (root.contains("capture") && root["capture"].isObject()) {
        auto o = root["capture"].toObject();
        cfg.capture.saveDir = o.value("saveDir").toString(cfg.capture.saveDir);
        cfg.capture.imageFormat = o.value("imageFormat").toString(cfg.capture.imageFormat);
        cfg.capture.jpgQuality = std::clamp(o.value("jpgQuality").toInt(92), 10, 100);
        cfg.capture.autoDetectWindows = o.value("autoDetectWindows").toBool(true);
        cfg.capture.showMagnifier = o.value("showMagnifier").toBool(true);
        cfg.capture.colorFormat = o.value("colorFormat").toString("HEX");
        cfg.capture.longScrollIntervalMs = std::clamp(o.value("longScrollIntervalMs").toInt(280), 120, 2000);
        cfg.capture.longScrollSteps = std::clamp(o.value("longScrollSteps").toInt(3), 1, 15);
    }

    if (root.contains("pin") && root["pin"].isObject()) {
        auto o = root["pin"].toObject();
        cfg.pin.defaultOpacity = std::clamp(o.value("defaultOpacity").toDouble(1.0), 0.2, 1.0);
        cfg.pin.autoOcrOnPin = o.value("autoOcrOnPin").toBool(false);
        cfg.pin.textSelectableDefault = o.value("textSelectableDefault").toBool(false);
        cfg.pin.borderWidth = std::clamp(o.value("borderWidth").toInt(1), 1, 4);
        cfg.pin.wheelZoomStep = std::clamp(o.value("wheelZoomStep").toDouble(0.1), 0.02, 0.5);
    }

    int schemaVer = root.value("schemaVersion").toInt(1);
    bool needsMigrationSave = false;
    if (root.contains("ocr") && root["ocr"].isObject()) {
        auto o = root["ocr"].toObject();
        cfg.ocr.languages = o.value("languages").toString("ppocr_v4");
        cfg.ocr.autoCopy = o.value("autoCopy").toBool(false);
        if (schemaVer < 2 && cfg.ocr.languages == "chi_sim+eng") {
            cfg.ocr.languages = "ppocr_v4";
            needsMigrationSave = true;
        }
        if (schemaVer < 3) {
            cfg.pin.autoOcrOnPin = false;
            cfg.pin.textSelectableDefault = false;
            needsMigrationSave = true;
        }
        if (schemaVer < 4) {
            cfg.theme = "system";
            needsMigrationSave = true;
        }
        if (schemaVer < 5 && cfg.recorder.audioSource == "default") {
            cfg.recorder.audioSource = "monitor";
            needsMigrationSave = true;
        }
    }

    if (root.contains("recorder") && root["recorder"].isObject()) {
        auto o = root["recorder"].toObject();
        cfg.recorder.saveDir = o.value("saveDir").toString(cfg.recorder.saveDir);
        cfg.recorder.format = o.value("format").toString("mp4");
        cfg.recorder.fps = std::clamp(o.value("fps").toInt(30), 5, 60);
        cfg.recorder.gifFps = std::clamp(o.value("gifFps").toInt(12), 5, 30);
        cfg.recorder.crf = std::clamp(o.value("crf").toInt(20), 0, 51);
        cfg.recorder.drawMouse = o.value("drawMouse").toBool(true);
        cfg.recorder.recordAudio = o.value("recordAudio").toBool(false);
        cfg.recorder.audioSource = o.value("audioSource").toString("monitor");
        cfg.recorder.maxDurationSec = std::clamp(o.value("maxDurationSec").toInt(3600), 10, 86400);
    }

    if (needsMigrationSave) {
        save(cfg);
    }
    return cfg;
}

bool ConfigManager::save(const AppConfig& cfg) {
    config_ = cfg;
    QFileInfo fi(path_);
    QDir().mkpath(fi.absolutePath());

    QJsonObject hk{
        {"capture", cfg.hotkeys.capture},
        {"pin", cfg.hotkeys.pin},
        {"record", cfg.hotkeys.record},
        {"ocr", cfg.hotkeys.ocr},
        {"longCapture", cfg.hotkeys.longCapture},
    };
    QJsonObject cap{
        {"saveDir", cfg.capture.saveDir},
        {"imageFormat", cfg.capture.imageFormat},
        {"jpgQuality", cfg.capture.jpgQuality},
        {"autoDetectWindows", cfg.capture.autoDetectWindows},
        {"showMagnifier", cfg.capture.showMagnifier},
        {"colorFormat", cfg.capture.colorFormat},
        {"longScrollIntervalMs", cfg.capture.longScrollIntervalMs},
        {"longScrollSteps", cfg.capture.longScrollSteps},
    };
    QJsonObject pin{
        {"defaultOpacity", cfg.pin.defaultOpacity},
        {"autoOcrOnPin", cfg.pin.autoOcrOnPin},
        {"textSelectableDefault", cfg.pin.textSelectableDefault},
        {"borderWidth", cfg.pin.borderWidth},
        {"wheelZoomStep", cfg.pin.wheelZoomStep},
    };
    QJsonObject ocr{
        {"languages", cfg.ocr.languages},
        {"autoCopy", cfg.ocr.autoCopy},
    };
    QJsonObject rec{
        {"saveDir", cfg.recorder.saveDir},
        {"format", cfg.recorder.format},
        {"fps", cfg.recorder.fps},
        {"gifFps", cfg.recorder.gifFps},
        {"crf", cfg.recorder.crf},
        {"drawMouse", cfg.recorder.drawMouse},
        {"recordAudio", cfg.recorder.recordAudio},
        {"audioSource", cfg.recorder.audioSource},
        {"maxDurationSec", cfg.recorder.maxDurationSec},
    };
    QJsonObject root{
        {"schemaVersion", 5},
        {"theme", cfg.theme},
        {"autoStart", cfg.autoStart},
        {"hotkeys", hk},
        {"capture", cap},
        {"pin", pin},
        {"ocr", ocr},
        {"recorder", rec},
    };

    QSaveFile sf(path_);
    if (!sf.open(QIODevice::WriteOnly)) {
        return false;
    }
    sf.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
    return sf.commit();
}

} // namespace pixpinx
