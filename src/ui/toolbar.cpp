#include "ui/toolbar.h"

#include <QColor>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <utility>
#include <vector>

namespace pixpinx {

CaptureToolbar::CaptureToolbar(const ThemeTokens& theme, QWidget* parent)
    : QFrame(parent), theme_(theme) {
    setObjectName("CaptureToolbar");
    setStyleSheet(QString(R"(
        QFrame#CaptureToolbar {
            background-color: %1;
            border: 1px solid %2;
            border-radius: 10px;
        }
    )")
                      .arg(theme.bgSurface, theme.borderStrong));

    auto* shadow = new QGraphicsDropShadowEffect(this);
    shadow->setBlurRadius(18);
    shadow->setOffset(0, 4);
    shadow->setColor(QColor(0, 0, 0, theme.name == "dark" ? 100 : 40));
    setGraphicsEffect(shadow);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 5, 6, 5);
    layout->setSpacing(2);

    const std::vector<std::pair<QString, QString>> annotSpecs = {
        {"rect", "矩形 (1)"},
        {"ellipse", "椭圆 (2)"},
        {"arrow", "箭头 (3)"},
        {"line", "直线 (4)"},
        {"brush", "画笔 (5)"},
        {"highlighter", "荧光笔 (6)"},
        {"mosaic", "马赛克 (7)"},
        {"text", "文字 (8)"},
        {"step", "序号 (9)"},
        {"spotlight", "聚光灯"},
    };
    for (const auto& [key, tip] : annotSpecs) {
        auto* btn = new IconToolButton(key, tip, theme, true, {}, 30, 17, this);
        connect(btn, &QToolButton::clicked, this, [this, key](bool checked) {
            selectTool(checked ? key : "none");
        });
        layout->addWidget(btn);
        toolButtons_[key] = btn;
    }

    layout->addWidget(makeSep());

    auto* btnUndo = new IconToolButton("undo", "撤销 (Ctrl+Z)", theme, false, {}, 30, 17, this);
    connect(btnUndo, &QToolButton::clicked, this, &CaptureToolbar::undoClicked);
    layout->addWidget(btnUndo);

    auto* btnRedo = new IconToolButton("redo", "重做 (Ctrl+Y)", theme, false, {}, 30, 17, this);
    connect(btnRedo, &QToolButton::clicked, this, &CaptureToolbar::redoClicked);
    layout->addWidget(btnRedo);

    layout->addWidget(makeSep());

    auto* btnLong = new IconToolButton("long_capture", "滚动长截图 (L)", theme, false, {}, 30, 17, this);
    connect(btnLong, &QToolButton::clicked, this, &CaptureToolbar::longCaptureClicked);
    layout->addWidget(btnLong);

    auto* btnRec = new IconToolButton("record", "录制选区 (R)", theme, false, theme.danger, 30, 17, this);
    connect(btnRec, &QToolButton::clicked, this, &CaptureToolbar::recordClicked);
    layout->addWidget(btnRec);

    auto* btnOcr = new IconToolButton("ocr", "离线文字识别 (Shift+C)", theme, false, {}, 30, 17, this);
    connect(btnOcr, &QToolButton::clicked, this, &CaptureToolbar::ocrClicked);
    layout->addWidget(btnOcr);

    btnQr_ = new IconToolButton("qr", "识别二维码 (Q)", theme, false, {}, 30, 17, this);
    connect(btnQr_, &QToolButton::clicked, this, &CaptureToolbar::qrClicked);
    layout->addWidget(btnQr_);

    auto* btnPin = new IconToolButton("pin", "贴图到屏幕 (Ctrl+T)", theme, false, theme.accent, 30, 17, this);
    connect(btnPin, &QToolButton::clicked, this, &CaptureToolbar::pinClicked);
    layout->addWidget(btnPin);

    auto* btnSave = new IconToolButton("save", "保存图片 (Ctrl+S)", theme, false, {}, 30, 17, this);
    connect(btnSave, &QToolButton::clicked, this, &CaptureToolbar::saveClicked);
    layout->addWidget(btnSave);

    layout->addWidget(makeSep());

    auto* btnClose = new IconToolButton("close", "取消 (Esc)", theme, false, {}, 30, 16, this);
    connect(btnClose, &QToolButton::clicked, this, &CaptureToolbar::closeClicked);
    layout->addWidget(btnClose);

    auto* btnCopy = new IconToolButton("check", "复制到剪贴板 (Enter / 双击)", theme, false, theme.success, 30, 18, this);
    connect(btnCopy, &QToolButton::clicked, this, &CaptureToolbar::copyClicked);
    layout->addWidget(btnCopy);

    adjustSize();
}

QFrame* CaptureToolbar::makeSep() {
    auto* sep = new QFrame(this);
    sep->setFixedSize(1, 20);
    sep->setStyleSheet(QString("background-color: %1; margin: 0 3px;").arg(theme_.border));
    return sep;
}

void CaptureToolbar::selectTool(const QString& toolKey) {
    for (auto it = toolButtons_.begin(); it != toolButtons_.end(); ++it) {
        it.value()->blockSignals(true);
        it.value()->setChecked(it.key() == toolKey);
        it.value()->blockSignals(false);
    }
    emit toolSelected(toolKey);
}


void CaptureToolbar::setQrCount(int count) {
    if (!btnQr_) return;
    if (count > 0) {
        btnQr_->setToolTip(QString("检测到 %1 个二维码 — 点击解析/打开链接 (Q)").arg(count));
        btnQr_->setStyleSheet(QString(R"(
            QToolButton {
                background-color: %1;
                border: 1px solid %2;
                border-radius: 7px;
            }
            QToolButton:hover { background-color: %3; }
        )").arg(theme_.accentSoft, theme_.success, theme_.bgHover));
    } else {
        btnQr_->setToolTip("识别二维码 (Q)");
        btnQr_->setIconName("qr");
    }
}

AnnotationSubBar::AnnotationSubBar(const ThemeTokens& theme, QWidget* parent)
    : QFrame(parent), theme_(theme) {
    setObjectName("AnnotationSubBar");
    setStyleSheet(QString(R"(
        QFrame#AnnotationSubBar {
            background-color: %1;
            border: 1px solid %2;
            border-radius: 9px;
        }
    )")
                      .arg(theme.bgSurface, theme.borderStrong));

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(8, 5, 8, 5);
    layout->setSpacing(6);

    for (int sw : {2, 4, 7}) {
        auto* btn = new QPushButton(this);
        btn->setFixedSize(24, 24);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(QString("线宽 %1px").arg(sw));
        connect(btn, &QPushButton::clicked, this, [this, sw]() {
            activeStroke_ = sw;
            refreshStyles();
            emit strokeChanged(sw);
        });
        strokeBtns_[sw] = btn;
        layout->addWidget(btn);
    }

    auto* sep = new QFrame(this);
    sep->setFixedSize(1, 18);
    sep->setStyleSheet(QString("background-color: %1;").arg(theme.border));
    layout->addWidget(sep);

    for (const QString& hex : kAnnotationColors) {
        auto* btn = new QPushButton(this);
        btn->setFixedSize(20, 20);
        btn->setCursor(Qt::PointingHandCursor);
        btn->setToolTip(hex);
        connect(btn, &QPushButton::clicked, this, [this, hex]() {
            activeColor_ = hex;
            refreshStyles();
            emit colorChanged(hex);
        });
        colorBtns_[hex] = btn;
        layout->addWidget(btn);
    }

    refreshStyles();
    adjustSize();
}

void AnnotationSubBar::refreshStyles() {
    for (auto it = strokeBtns_.begin(); it != strokeBtns_.end(); ++it) {
        int sw = it.key();
        bool active = (sw == activeStroke_);
        it.value()->setText(sw == 2 ? "S" : (sw == 4 ? "M" : "L"));
        it.value()->setStyleSheet(QString(R"(
            QPushButton {
                background-color: %1;
                color: %2;
                border: 1px solid %3;
                border-radius: 5px;
                padding: 0px;
                font-size: 11px;
                font-weight: 600;
            }
            QPushButton:hover { background-color: %4; }
        )")
                                      .arg(active ? theme_.accentSoft : "transparent",
                                           theme_.textPrimary,
                                           active ? theme_.accent : "transparent",
                                           theme_.bgHover));
    }
    for (auto it = colorBtns_.begin(); it != colorBtns_.end(); ++it) {
        bool active = (it.key() == activeColor_);
        it.value()->setStyleSheet(QString(R"(
            QPushButton {
                background-color: %1;
                border: %2px solid %3;
                border-radius: 10px;
                padding: 0px;
            }
        )")
                                      .arg(it.key())
                                      .arg(active ? 2 : 1)
                                      .arg(active ? theme_.accent : theme_.borderStrong));
    }
}

} // namespace pixpinx
