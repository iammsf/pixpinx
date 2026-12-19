#include "ui/components.h"

#include <QColor>
#include <QFocusEvent>
#include <QGraphicsDropShadowEffect>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QScreen>
#include <QStringList>
#include <QTimer>

#include "ui/icons.h"

namespace pixpinx {

IconToolButton::IconToolButton(const QString& iconName,
                               const QString& tooltip,
                               const ThemeTokens& theme,
                               bool checkable,
                               const QString& accentColor,
                               int size,
                               int iconSize,
                               QWidget* parent)
    : QToolButton(parent),
      iconName_(iconName),
      theme_(theme),
      accentColor_(accentColor),
      iconSize_(iconSize) {
    setToolTip(tooltip);
    setCheckable(checkable);
    setFixedSize(size, size);
    setIconSize(QSize(iconSize, iconSize));
    setCursor(Qt::PointingHandCursor);
    applyStyle();
}

void IconToolButton::setIconName(const QString& name) {
    iconName_ = name;
    applyStyle();
}

void IconToolButton::applyStyle() {
    QString iconCol = accentColor_.isEmpty() ? theme_.textPrimary : accentColor_;
    setIcon(makeVectorIcon(iconName_, iconCol, iconSize_));
    setStyleSheet(QString(R"(
        QToolButton {
            background-color: transparent;
            border: 1px solid transparent;
            border-radius: 7px;
        }
        QToolButton:hover {
            background-color: %1;
        }
        QToolButton:checked {
            background-color: %2;
            border: 1px solid %3;
        }
        QToolButton:pressed {
            background-color: %4;
        }
    )")
                      .arg(theme_.bgHover, theme_.accentSoft, theme_.accent, theme_.bgActive));
}

HotkeyEdit::HotkeyEdit(const QString& initialHotkey, const ThemeTokens& theme, QWidget* parent)
    : QLineEdit(parent), theme_(theme), hotkey_(initialHotkey.trimmed()) {
    setReadOnly(true);
    setFocusPolicy(Qt::ClickFocus);
    setCursor(Qt::PointingHandCursor);
    setPlaceholderText("点击此处，直接按下快捷键组合...");
    setToolTip("点击后直接按下快捷键组合；按 Backspace 清除，按 Esc 取消");
    setText(hotkey_);
}

void HotkeyEdit::setHotkey(const QString& hk) {
    hotkey_ = hk.trimmed();
    setText(hotkey_);
}

void HotkeyEdit::mousePressEvent(QMouseEvent* event) {
    QLineEdit::mousePressEvent(event);
    recording_ = true;
    setText("请按下快捷键组合... (Backspace 清除 / Esc 取消)");
}

void HotkeyEdit::focusOutEvent(QFocusEvent* event) {
    QLineEdit::focusOutEvent(event);
    recording_ = false;
    setText(hotkey_);
}

QString HotkeyEdit::keyToName(int qtKey) {
    if (qtKey >= Qt::Key_A && qtKey <= Qt::Key_Z) {
        return QString(QChar('A' + (qtKey - Qt::Key_A)));
    }
    if (qtKey >= Qt::Key_0 && qtKey <= Qt::Key_9) {
        return QString::number(qtKey - Qt::Key_0);
    }
    if (qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F12) {
        return QString("F%1").arg(qtKey - Qt::Key_F1 + 1);
    }
    switch (qtKey) {
        case Qt::Key_Print: return "Print";
        case Qt::Key_Space: return "Space";
        case Qt::Key_Tab: return "Tab";
        case Qt::Key_Insert: return "Insert";
        case Qt::Key_Home: return "Home";
        case Qt::Key_End: return "End";
        case Qt::Key_PageUp: return "Prior";
        case Qt::Key_PageDown: return "Next";
        case Qt::Key_Minus: return "minus";
        case Qt::Key_Equal: return "equal";
        case Qt::Key_BracketLeft: return "bracketleft";
        case Qt::Key_BracketRight: return "bracketright";
        default: return {};
    }
}

void HotkeyEdit::keyPressEvent(QKeyEvent* event) {
    if (!recording_) { event->ignore(); return; }
    int k = event->key();
    if (k == Qt::Key_Escape) {
        clearFocus();
        event->accept();
        return;
    }
    if (k == Qt::Key_Backspace || k == Qt::Key_Delete) {
        hotkey_.clear();
        setText("");
        clearFocus();
        event->accept();
        return;
    }
    // Ignore bare modifier presses until a primary key is pressed
    if (k == Qt::Key_Control || k == Qt::Key_Shift || k == Qt::Key_Alt ||
        k == Qt::Key_Meta || k == Qt::Key_Super_L || k == Qt::Key_Super_R) {
        QStringList preview;
        auto mods = event->modifiers();
        if (mods.testFlag(Qt::ControlModifier)) preview << "Ctrl";
        if (mods.testFlag(Qt::ShiftModifier)) preview << "Shift";
        if (mods.testFlag(Qt::AltModifier)) preview << "Alt";
        if (mods.testFlag(Qt::MetaModifier)) preview << "Super";
        if (!preview.isEmpty()) setText(preview.join('+') + "+...");
        event->accept();
        return;
    }

    QString keyName = keyToName(k);
    if (keyName.isEmpty()) {
        event->accept();
        return;
    }

    QStringList parts;
    auto mods = event->modifiers();
    if (mods.testFlag(Qt::ControlModifier)) parts << "Ctrl";
    if (mods.testFlag(Qt::ShiftModifier)) parts << "Shift";
    if (mods.testFlag(Qt::AltModifier)) parts << "Alt";
    if (mods.testFlag(Qt::MetaModifier)) parts << "Super";

    // Allow single-key F1..F12 / Print without modifiers; require at least one modifier for regular letters/digits
    bool isFunctionOrPrint = (k >= Qt::Key_F1 && k <= Qt::Key_F12) || k == Qt::Key_Print;
    if (parts.isEmpty() && !isFunctionOrPrint) {
        setText("请搭配 Ctrl / Alt / Shift 或使用 F1-F12");
        event->accept();
        return;
    }

    parts << keyName;
    hotkey_ = parts.join('+');
    recording_ = false;
    setText(hotkey_);
    clearFocus();
    event->accept();
}

UnifiedDialog::UnifiedDialog(const QString& title, const ThemeTokens& theme, QWidget* parent)
    : QDialog(parent), theme_(theme) {
    setWindowFlags(Qt::Dialog | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setAttribute(Qt::WA_TranslucentBackground, true);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(14, 14, 14, 14);

    auto* container = new QFrame(this);
    container->setObjectName("UnifiedDialogContainer");
    container->setStyleSheet(QString(R"(
        QFrame#UnifiedDialogContainer {
            background-color: %1;
            border: 1px solid %2;
            border-radius: 12px;
        }
    )")
                                 .arg(theme.bgSurface, theme.border));

    auto* shadow = new QGraphicsDropShadowEffect(container);
    shadow->setBlurRadius(24);
    shadow->setOffset(0, 6);
    shadow->setColor(QColor(0, 0, 0, theme.name == "dark" ? 110 : 45));
    container->setGraphicsEffect(shadow);
    outer->addWidget(container);

    auto* rootLayout = new QVBoxLayout(container);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto* header = new QFrame(container);
    header->setFixedHeight(44);
    header->setStyleSheet(QString(R"(
        QFrame {
            background-color: %1;
            border-bottom: 1px solid %2;
            border-top-left-radius: 12px;
            border-top-right-radius: 12px;
        }
    )")
                              .arg(theme.bgElevated, theme.border));
    auto* hLayout = new QHBoxLayout(header);
    hLayout->setContentsMargins(14, 0, 8, 0);

    auto* logo = new QLabel(header);
    logo->setPixmap(renderVectorIcon("app_logo", "#FFFFFF", 18));
    logo->setStyleSheet("border: none; background: transparent;");
    hLayout->addWidget(logo);

    auto* titleLbl = new QLabel(title, header);
    titleLbl->setStyleSheet(QString("font-size: 14px; font-weight: 600; color: %1; border: none; background: transparent;")
                                .arg(theme.textPrimary));
    hLayout->addWidget(titleLbl);
    hLayout->addStretch(1);

    auto* closeBtn = new IconToolButton("close", "关闭", theme, false, {}, 28, 14, header);
    connect(closeBtn, &QToolButton::clicked, this, &QDialog::reject);
    hLayout->addWidget(closeBtn);
    rootLayout->addWidget(header);

    body_ = new QWidget(container);
    bodyLayout_ = new QVBoxLayout(body_);
    bodyLayout_->setContentsMargins(16, 14, 16, 16);
    bodyLayout_->setSpacing(12);
    rootLayout->addWidget(body_);
}

void UnifiedDialog::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && event->position().y() <= 58) {
        dragging_ = true;
        dragOffset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
        event->accept();
        return;
    }
    QDialog::mousePressEvent(event);
}

void UnifiedDialog::mouseMoveEvent(QMouseEvent* event) {
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        move(event->globalPosition().toPoint() - dragOffset_);
        event->accept();
        return;
    }
    QDialog::mouseMoveEvent(event);
}

void UnifiedDialog::mouseReleaseEvent(QMouseEvent* event) {
    dragging_ = false;
    QDialog::mouseReleaseEvent(event);
}

UnifiedToast::UnifiedToast(const QString& message, const ThemeTokens& theme, const QString& kind)
    : QFrame(nullptr) {
    setWindowFlags(Qt::ToolTip | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput);
    setAttribute(Qt::WA_DeleteOnClose, true);

    QString dotCol = theme.accent;
    if (kind == "success") dotCol = theme.success;
    else if (kind == "danger") dotCol = theme.danger;
    else if (kind == "warning") dotCol = theme.warning;

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(14, 9, 16, 9);
    layout->setSpacing(8);

    auto* dot = new QFrame(this);
    dot->setFixedSize(8, 8);
    dot->setStyleSheet(QString("background-color: %1; border-radius: 4px;").arg(dotCol));
    layout->addWidget(dot);

    auto* lbl = new QLabel(message, this);
    lbl->setStyleSheet(QString("color: %1; font-size: 13px; font-weight: 500;").arg(theme.textPrimary));
    layout->addWidget(lbl);

    setStyleSheet(QString(R"(
        QFrame {
            background-color: %1;
            border: 1px solid %2;
            border-radius: 10px;
        }
    )")
                      .arg(theme.bgSurface, theme.borderStrong));
}

void UnifiedToast::showMessage(const QString& message, const ThemeTokens& theme, const QString& kind, int durationMs) {
    auto* toast = new UnifiedToast(message, theme, kind);
    toast->adjustSize();
    if (auto* screen = QGuiApplication::primaryScreen()) {
        QRect geo = screen->availableGeometry();
        toast->move(geo.x() + (geo.width() - toast->width()) / 2,
                    geo.y() + geo.height() - toast->height() - 48);
    }
    toast->show();
    QTimer::singleShot(durationMs, toast, &QWidget::close);
}

} // namespace pixpinx
