#pragma once

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QSpinBox>
#include <QTabWidget>

#include "core/config.h"
#include "ui/components.h"

namespace pixpinx {

class SettingsDialog : public UnifiedDialog {
    Q_OBJECT
public:
    SettingsDialog(const AppConfig& config, const ThemeTokens& theme, QWidget* parent = nullptr);

signals:
    void configSaved(const AppConfig& newConfig);

private:
    void buildGeneralTab();
    void buildHotkeysTab();
    void buildCapturePinTab();
    void buildRecorderTab();
    void populateOcrLanguages();
    void onSave();

    AppConfig config_;
    QTabWidget* tabs_ = nullptr;

    QComboBox* themeCombo_ = nullptr;
    QComboBox* ocrLangCombo_ = nullptr;
    QLabel* ocrHintLbl_ = nullptr;
    QCheckBox* ocrAutoCopy_ = nullptr;
    QCheckBox* autoStartCheck_ = nullptr;

    HotkeyEdit* hkCapture_ = nullptr;
    HotkeyEdit* hkPin_ = nullptr;
    HotkeyEdit* hkRecord_ = nullptr;
    HotkeyEdit* hkOcr_ = nullptr;
    HotkeyEdit* hkLong_ = nullptr;

    QLineEdit* capDir_ = nullptr;
    QComboBox* capFmt_ = nullptr;
    QCheckBox* autoWin_ = nullptr;
    QCheckBox* showMag_ = nullptr;
    QCheckBox* pinAutoOcr_ = nullptr;
    QDoubleSpinBox* pinOpacity_ = nullptr;

    QLineEdit* recDir_ = nullptr;
    QComboBox* recFmt_ = nullptr;
    QSpinBox* recFps_ = nullptr;
    QSpinBox* recGifFps_ = nullptr;
    QSpinBox* recCrf_ = nullptr;
    QCheckBox* recMouse_ = nullptr;
    QCheckBox* recAudio_ = nullptr;
    QComboBox* recAudioSrc_ = nullptr;
};

} // namespace pixpinx
