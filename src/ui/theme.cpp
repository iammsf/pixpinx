#include "ui/theme.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QPalette>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleHints>

namespace pixpinx {

QString detectSystemThemeName() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    if (auto* hints = QGuiApplication::styleHints()) {
        auto cs = hints->colorScheme();
        if (cs == Qt::ColorScheme::Dark) return "dark";
        if (cs == Qt::ColorScheme::Light) return "light";
    }
#endif

    // Check GNOME / XDG gsettings color-scheme
    QString gsettings = QStandardPaths::findExecutable("gsettings");
    if (!gsettings.isEmpty()) {
        QProcess p;
        p.start(gsettings, {"get", "org.gnome.desktop.interface", "color-scheme"});
        if (p.waitForFinished(400) && p.exitCode() == 0) {
            QString out = QString::fromUtf8(p.readAllStandardOutput()).toLower();
            if (out.contains("prefer-dark")) return "dark";
            if (out.contains("prefer-light")) return "light";
        }
        QProcess p2;
        p2.start(gsettings, {"get", "org.gnome.desktop.interface", "gtk-theme"});
        if (p2.waitForFinished(400) && p2.exitCode() == 0) {
            QString out = QString::fromUtf8(p2.readAllStandardOutput()).toLower();
            if (out.contains("dark")) return "dark";
        }
    }

    // Check KDE Plasma kdeglobals
    QString kdeCfg = QDir::homePath() + "/.config/kdeglobals";
    if (QFile::exists(kdeCfg)) {
        QSettings kde(kdeCfg, QSettings::IniFormat);
        QString scheme = kde.value("General/ColorScheme").toString().toLower();
        if (scheme.contains("dark")) return "dark";
        if (scheme.contains("light")) return "light";
    }

    // Fallback to current Qt application palette window lightness
    if (qApp) {
        QColor bg = QGuiApplication::palette().color(QPalette::Window);
        return (bg.lightness() < 128) ? "dark" : "light";
    }
    return "dark";
}

ThemeTokens getTheme(const QString& name) {
    QString resolved = (name == "system" || name.isEmpty()) ? detectSystemThemeName() : name;
    if (resolved == "light") {
        return ThemeTokens{
            "light",
            "#FFFFFF",
            "#F5F7FA",
            "#EAEFF6",
            "#DCE6F7",
            "#F8FAFC",
            "#DDE3EE",
            "#C3CDDE",
            "#161922",
            "#525E75",
            "#8A95A9",
            "#2563EB",
            "#1D4ED8",
            "rgba(37, 99, 235, 0.14)",
            "#DC2626",
            "#B91C1C",
            "#16A34A",
            "#D97706",
        };
    }
    return ThemeTokens{
        "dark",
        "#1D1F25",
        "#262932",
        "#313542",
        "#3B4254",
        "#15171C",
        "#343846",
        "#4A5064",
        "#F1F4F9",
        "#A6B0C3",
        "#737D91",
        "#3B82F6",
        "#2563EB",
        "rgba(59, 130, 246, 0.22)",
        "#EF4444",
        "#DC2626",
        "#22C55E",
        "#F59E0B",
    };
}

QString buildGlobalQss(const ThemeTokens& t) {
    QString suf = (t.name == "light") ? "light" : "dark";
    QString chevDown = QString(":/ui_assets/chevron_down_%1.png").arg(suf);
    QString chevUp = QString(":/ui_assets/chevron_up_%1.png").arg(suf);

    return QString(R"(
        QWidget {
            font-family: %1;
            font-size: 13px;
            color: %2;
        }
        QToolTip {
            background-color: %3;
            color: %2;
            border: 1px solid %4;
            border-radius: 6px;
            padding: 5px 8px;
            font-size: 12px;
        }
        QMenu {
            background-color: %3;
            color: %2;
            border: 1px solid %5;
            border-radius: 10px;
            padding: 6px;
        }
        QMenu::item {
            padding: 7px 24px 7px 12px;
            border-radius: 6px;
            margin: 1px 0;
        }
        QMenu::item:selected {
            background-color: %6;
            color: %2;
        }
        QMenu::separator {
            height: 1px;
            background-color: %5;
            margin: 5px 8px;
        }
        QLineEdit, QPlainTextEdit, QSpinBox, QDoubleSpinBox, QComboBox {
            background-color: %7;
            color: %2;
            border: 1px solid %5;
            border-radius: 8px;
            padding: 6px 10px;
            min-height: 20px;
            selection-background-color: %8;
            selection-color: #FFFFFF;
        }
        QLineEdit:hover, QSpinBox:hover, QDoubleSpinBox:hover, QComboBox:hover {
            border-color: %4;
        }
        QLineEdit:focus, QPlainTextEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus {
            border: 1.5px solid %8;
        }
        QComboBox {
            padding-right: 30px;
        }
        QComboBox::drop-down {
            subcontrol-origin: padding;
            subcontrol-position: top right;
            width: 28px;
            border: none;
            background: transparent;
            border-top-right-radius: 8px;
            border-bottom-right-radius: 8px;
        }
        QComboBox::down-arrow {
            image: url(%13);
            width: 13px;
            height: 13px;
        }
        QComboBox QAbstractItemView {
            background-color: %3;
            color: %2;
            border: 1px solid %5;
            border-radius: 8px;
            padding: 4px;
            outline: none;
            selection-background-color: %6;
            selection-color: %2;
        }
        QSpinBox, QDoubleSpinBox {
            padding-right: 26px;
            min-width: 88px;
        }
        QSpinBox::up-button, QDoubleSpinBox::up-button {
            subcontrol-origin: border;
            subcontrol-position: top right;
            width: 22px;
            border: none;
            background: transparent;
            border-top-right-radius: 7px;
            margin-top: 2px;
            margin-right: 2px;
        }
        QSpinBox::down-button, QDoubleSpinBox::down-button {
            subcontrol-origin: border;
            subcontrol-position: bottom right;
            width: 22px;
            border: none;
            background: transparent;
            border-bottom-right-radius: 7px;
            margin-bottom: 2px;
            margin-right: 2px;
        }
        QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover,
        QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover {
            background-color: %6;
        }
        QSpinBox::up-arrow, QDoubleSpinBox::up-arrow {
            image: url(%14);
            width: 10px;
            height: 10px;
        }
        QSpinBox::down-arrow, QDoubleSpinBox::down-arrow {
            image: url(%13);
            width: 10px;
            height: 10px;
        }
        QPushButton {
            background-color: %9;
            color: %2;
            border: 1px solid %5;
            border-radius: 8px;
            padding: 7px 14px;
            font-weight: 500;
        }
        QPushButton:hover {
            background-color: %6;
            border-color: %4;
        }
        QPushButton[variant="primary"] {
            background-color: %8;
            color: #FFFFFF;
            border: 1px solid %8;
        }
        QPushButton[variant="primary"]:hover {
            background-color: %10;
            border-color: %10;
        }
        QPushButton[variant="danger"] {
            background-color: %11;
            color: #FFFFFF;
            border: 1px solid %11;
        }
        QCheckBox {
            spacing: 8px;
            color: %2;
        }
        QCheckBox::indicator {
            width: 17px;
            height: 17px;
            border-radius: 5px;
            border: 1.5px solid %4;
            background-color: %7;
        }
        QCheckBox::indicator:hover {
            border-color: %8;
        }
        QCheckBox::indicator:checked {
            background-color: %8;
            border-color: %8;
            image: url(:/ui_assets/check_white.png);
        }
        QTabWidget::pane {
            border: 1px solid %5;
            border-radius: 10px;
            background-color: %9;
            top: -1px;
        }
        QTabBar::tab {
            background-color: transparent;
            color: %12;
            padding: 8px 16px;
            margin-right: 4px;
            border-top-left-radius: 8px;
            border-top-right-radius: 8px;
            font-weight: 500;
        }
        QTabBar::tab:selected {
            background-color: %9;
            color: %2;
            border: 1px solid %5;
            border-bottom-color: %9;
        }
        QScrollBar:vertical {
            background: transparent;
            width: 8px;
            margin: 2px;
        }
        QScrollBar::handle:vertical {
            background: %4;
            border-radius: 4px;
            min-height: 24px;
        }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
            height: 0px;
        }
    )")
        .arg(t.fontSans, t.textPrimary, t.bgSurface, t.borderStrong, t.border,
             t.bgHover, t.bgInput, t.accent, t.bgElevated, t.accentHover,
             t.danger, t.textSecondary, chevDown, chevUp);
}

} // namespace pixpinx
