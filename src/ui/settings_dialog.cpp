#include "ui/settings_dialog.h"

#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <algorithm>

#include "ocr/ocr_engine.h"

namespace pixpinx {

SettingsDialog::SettingsDialog(const AppConfig& config, const ThemeTokens& theme, QWidget* parent)
    : UnifiedDialog("PixPinX 偏好设置", theme, parent), config_(config) {
    setMinimumSize(540, 470);
    resize(560, 495);

    tabs_ = new QTabWidget(body_);
    bodyLayout_->addWidget(tabs_, 1);

    buildGeneralTab();
    buildHotkeysTab();
    buildCapturePinTab();
    buildRecorderTab();

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);

    auto* btnCancel = new QPushButton("取消", body_);
    connect(btnCancel, &QPushButton::clicked, this, &QDialog::reject);
    btnRow->addWidget(btnCancel);

    auto* btnSave = new QPushButton("保存并应用", body_);
    btnSave->setProperty("variant", "primary");
    connect(btnSave, &QPushButton::clicked, this, &SettingsDialog::onSave);
    btnRow->addWidget(btnSave);

    bodyLayout_->addLayout(btnRow);
}

void SettingsDialog::populateOcrLanguages() {
    ocrLangCombo_->clear();
    auto opts = buildOcrLanguageOptions();
    for (const auto& opt : opts) {
        ocrLangCombo_->addItem(opt.displayName, opt.code);
    }
    int idx = ocrLangCombo_->findData(config_.ocr.languages);
    if (idx < 0 && !config_.ocr.languages.isEmpty()) {
        ocrLangCombo_->addItem(config_.ocr.languages, config_.ocr.languages);
        idx = ocrLangCombo_->count() - 1;
    }
    ocrLangCombo_->setCurrentIndex(std::max(0, idx));

    if (isPpOcrV4Available()) {
        ocrHintLbl_->setText("PP-OCRv4 本地高精度中英文 ONNX 模型已就绪 (免联网)");
        ocrHintLbl_->setStyleSheet(QString("color: %1; font-size: 11.5px;").arg(theme_.success));
    } else {
        ocrHintLbl_->setText("未检测到 PP-OCRv4 模型，请重新运行 ./build_and_install.sh 下载");
        ocrHintLbl_->setStyleSheet(QString("color: %1; font-size: 11.5px;").arg(theme_.warning));
    }
}

void SettingsDialog::buildGeneralTab() {
    auto* tab = new QWidget();
    auto* form = new QFormLayout(tab);
    form->setContentsMargins(16, 16, 16, 16);
    form->setSpacing(12);

    themeCombo_ = new QComboBox(tab);
    themeCombo_->addItem("跟随系统 (System)", "system");
    themeCombo_->addItem("深色模式 (Dark)", "dark");
    themeCombo_->addItem("浅色模式 (Light)", "light");
    themeCombo_->setCurrentIndex(std::max(0, themeCombo_->findData(config_.theme)));
    form->addRow("界面主题:", themeCombo_);

    auto* ocrRow = new QHBoxLayout();
    ocrLangCombo_ = new QComboBox(tab);
    auto* btnRefresh = new QPushButton("刷新", tab);
    btnRefresh->setFixedWidth(64);
    connect(btnRefresh, &QPushButton::clicked, this, &SettingsDialog::populateOcrLanguages);
    ocrRow->addWidget(ocrLangCombo_, 1);
    ocrRow->addWidget(btnRefresh);
    form->addRow("OCR 引擎:", ocrRow);

    ocrHintLbl_ = new QLabel(tab);
    ocrHintLbl_->setWordWrap(true);
    form->addRow("", ocrHintLbl_);
    populateOcrLanguages();

    ocrAutoCopy_ = new QCheckBox("OCR 识别完成后自动复制全部文字", tab);
    ocrAutoCopy_->setChecked(config_.ocr.autoCopy);
    form->addRow("", ocrAutoCopy_);

    autoStartCheck_ = new QCheckBox("开机自动启动 (登录 X11 桌面时后台常驻)", tab);
    autoStartCheck_->setChecked(config_.autoStart);
    form->addRow("", autoStartCheck_);

    tabs_->addTab(tab, "常规与 OCR");
}

void SettingsDialog::buildHotkeysTab() {
    auto* tab = new QWidget();
    auto* form = new QFormLayout(tab);
    form->setContentsMargins(16, 16, 16, 16);
    form->setSpacing(12);

    auto* tip = new QLabel("点击输入框后直接按下快捷键组合即可录制（按 Backspace 清除，Esc 取消）", tab);
    tip->setWordWrap(true);
    tip->setStyleSheet(QString("color: %1; font-size: 12px;").arg(theme_.textSecondary));
    form->addRow(tip);

    hkCapture_ = new HotkeyEdit(config_.hotkeys.capture, theme_, tab);
    hkPin_ = new HotkeyEdit(config_.hotkeys.pin, theme_, tab);
    hkRecord_ = new HotkeyEdit(config_.hotkeys.record, theme_, tab);
    hkOcr_ = new HotkeyEdit(config_.hotkeys.ocr, theme_, tab);
    hkLong_ = new HotkeyEdit(config_.hotkeys.longCapture, theme_, tab);

    form->addRow("截图:", hkCapture_);
    form->addRow("剪贴板贴图:", hkPin_);
    form->addRow("区域录屏:", hkRecord_);
    form->addRow("快捷 OCR:", hkOcr_);
    form->addRow("滚动长截图:", hkLong_);

    tabs_->addTab(tab, "全局快捷键");
}

void SettingsDialog::buildCapturePinTab() {
    auto* tab = new QWidget();
    auto* form = new QFormLayout(tab);
    form->setContentsMargins(16, 16, 16, 16);
    form->setSpacing(10);

    auto* dirRow = new QHBoxLayout();
    capDir_ = new QLineEdit(config_.capture.saveDir, tab);
    auto* btnBrowse = new QPushButton("浏览", tab);
    connect(btnBrowse, &QPushButton::clicked, this, [this]() {
        QString d = QFileDialog::getExistingDirectory(this, "选择截图保存目录", capDir_->text());
        if (!d.isEmpty()) capDir_->setText(d);
    });
    dirRow->addWidget(capDir_, 1);
    dirRow->addWidget(btnBrowse);
    form->addRow("截图保存目录:", dirRow);

    capFmt_ = new QComboBox(tab);
    for (const QString& fmt : {"png", "jpg", "webp"}) capFmt_->addItem(fmt.toUpper(), fmt);
    capFmt_->setCurrentIndex(std::max(0, capFmt_->findData(config_.capture.imageFormat)));
    form->addRow("默认图片格式:", capFmt_);

    autoWin_ = new QCheckBox("截图时自动识别 X11 窗口边界", tab);
    autoWin_->setChecked(config_.capture.autoDetectWindows);
    form->addRow("", autoWin_);

    showMag_ = new QCheckBox("显示像素放大镜与取色器", tab);
    showMag_->setChecked(config_.capture.showMagnifier);
    form->addRow("", showMag_);

    pinAutoOcr_ = new QCheckBox("贴图后自动后台 OCR (默认关闭，右键或按 E 开启)", tab);
    pinAutoOcr_->setChecked(config_.pin.autoOcrOnPin);
    form->addRow("", pinAutoOcr_);

    pinOpacity_ = new QDoubleSpinBox(tab);
    pinOpacity_->setRange(0.2, 1.0);
    pinOpacity_->setSingleStep(0.05);
    pinOpacity_->setValue(config_.pin.defaultOpacity);
    form->addRow("贴图默认透明度:", pinOpacity_);

    tabs_->addTab(tab, "截图与贴图");
}

void SettingsDialog::buildRecorderTab() {
    auto* tab = new QWidget();
    auto* form = new QFormLayout(tab);
    form->setContentsMargins(16, 16, 16, 16);
    form->setSpacing(10);

    auto* dirRow = new QHBoxLayout();
    recDir_ = new QLineEdit(config_.recorder.saveDir, tab);
    auto* btnBrowse = new QPushButton("浏览", tab);
    connect(btnBrowse, &QPushButton::clicked, this, [this]() {
        QString d = QFileDialog::getExistingDirectory(this, "选择录屏保存目录", recDir_->text());
        if (!d.isEmpty()) recDir_->setText(d);
    });
    dirRow->addWidget(recDir_, 1);
    dirRow->addWidget(btnBrowse);
    form->addRow("录屏保存目录:", dirRow);

    recFmt_ = new QComboBox(tab);
    recFmt_->addItem("MP4 (H.264 推荐)", "mp4");
    recFmt_->addItem("GIF (双通道调色板)", "gif");
    recFmt_->addItem("WebP (动图)", "webp");
    recFmt_->addItem("MKV (无损封装)", "mkv");
    recFmt_->setCurrentIndex(std::max(0, recFmt_->findData(config_.recorder.format)));
    form->addRow("输出格式:", recFmt_);

    recFps_ = new QSpinBox(tab);
    recFps_->setRange(5, 60);
    recFps_->setValue(config_.recorder.fps);
    form->addRow("视频帧率 (FPS):", recFps_);

    recGifFps_ = new QSpinBox(tab);
    recGifFps_->setRange(5, 30);
    recGifFps_->setValue(config_.recorder.gifFps);
    form->addRow("GIF 帧率 (FPS):", recGifFps_);

    recCrf_ = new QSpinBox(tab);
    recCrf_->setRange(10, 35);
    recCrf_->setValue(config_.recorder.crf);
    form->addRow("画质 CRF (越小越清晰):", recCrf_);

    recMouse_ = new QCheckBox("录制鼠标光标", tab);
    recMouse_->setChecked(config_.recorder.drawMouse);
    form->addRow("", recMouse_);

    recAudio_ = new QCheckBox("同时录制音频 (PulseAudio / PipeWire)", tab);
    recAudio_->setChecked(config_.recorder.recordAudio);
    form->addRow("", recAudio_);

    recAudioSrc_ = new QComboBox(tab);
    recAudioSrc_->addItem("系统声音 (桌面内录 · 推荐)", "monitor");
    recAudioSrc_->addItem("麦克风输入", "mic");
    recAudioSrc_->addItem("系统声音 + 麦克风混音 (单轨)", "both");
    recAudioSrc_->addItem("系统 + 麦克风三音轨 (混音/系统/麦)", "multi");
    recAudioSrc_->setCurrentIndex(std::max(0, recAudioSrc_->findData(config_.recorder.audioSource)));
    recAudioSrc_->setEnabled(config_.recorder.recordAudio);
    connect(recAudio_, &QCheckBox::toggled, recAudioSrc_, &QWidget::setEnabled);
    form->addRow("音频来源:", recAudioSrc_);

    tabs_->addTab(tab, "屏幕录制");
}

void SettingsDialog::onSave() {
    config_.theme = themeCombo_->currentData().toString();
    QString selectedLang = ocrLangCombo_->currentData().toString().trimmed();
    config_.ocr.languages = selectedLang.isEmpty() ? "ppocr_v4" : selectedLang;
    config_.ocr.autoCopy = ocrAutoCopy_->isChecked();
    config_.autoStart = autoStartCheck_->isChecked();

    config_.hotkeys.capture = hkCapture_->hotkey();
    config_.hotkeys.pin = hkPin_->hotkey();
    config_.hotkeys.record = hkRecord_->hotkey();
    config_.hotkeys.ocr = hkOcr_->hotkey();
    config_.hotkeys.longCapture = hkLong_->hotkey();

    config_.capture.saveDir = capDir_->text().trimmed();
    config_.capture.imageFormat = capFmt_->currentData().toString();
    config_.capture.autoDetectWindows = autoWin_->isChecked();
    config_.capture.showMagnifier = showMag_->isChecked();
    config_.pin.autoOcrOnPin = pinAutoOcr_->isChecked();
    config_.pin.defaultOpacity = pinOpacity_->value();

    config_.recorder.saveDir = recDir_->text().trimmed();
    config_.recorder.format = recFmt_->currentData().toString();
    config_.recorder.fps = recFps_->value();
    config_.recorder.gifFps = recGifFps_->value();
    config_.recorder.crf = recCrf_->value();
    config_.recorder.drawMouse = recMouse_->isChecked();
    config_.recorder.recordAudio = recAudio_->isChecked();
    config_.recorder.audioSource = recAudioSrc_->currentData().toString();

    emit configSaved(config_);
    accept();
}

} // namespace pixpinx
