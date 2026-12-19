#pragma once

#include <QDialog>
#include <QFrame>
#include <QLineEdit>
#include <QPoint>
#include <QString>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/theme.h"

namespace pixpinx {

class IconToolButton : public QToolButton {
    Q_OBJECT
public:
    IconToolButton(const QString& iconName,
                   const QString& tooltip,
                   const ThemeTokens& theme,
                   bool checkable = false,
                   const QString& accentColor = {},
                   int size = 32,
                   int iconSize = 18,
                   QWidget* parent = nullptr);

    void setIconName(const QString& name);

private:
    void applyStyle();

    QString iconName_;
    ThemeTokens theme_;
    QString accentColor_;
    int iconSize_;
};

class HotkeyEdit : public QLineEdit {
    Q_OBJECT
public:
    HotkeyEdit(const QString& initialHotkey, const ThemeTokens& theme, QWidget* parent = nullptr);
    QString hotkey() const { return hotkey_; }
    void setHotkey(const QString& hk);

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    static QString keyToName(int qtKey);

    ThemeTokens theme_;
    QString hotkey_;
    bool recording_ = false;
};

class UnifiedDialog : public QDialog {
    Q_OBJECT
public:
    UnifiedDialog(const QString& title, const ThemeTokens& theme, QWidget* parent = nullptr);

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

    ThemeTokens theme_;
    QWidget* body_ = nullptr;
    QVBoxLayout* bodyLayout_ = nullptr;

private:
    bool dragging_ = false;
    QPoint dragOffset_;
};

class UnifiedToast : public QFrame {
    Q_OBJECT
public:
    UnifiedToast(const QString& message, const ThemeTokens& theme, const QString& kind = "info");
    static void showMessage(const QString& message, const ThemeTokens& theme, const QString& kind = "info", int durationMs = 2000);
};

} // namespace pixpinx
