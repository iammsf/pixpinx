#pragma once

#include <QString>

namespace pixpinx {

struct ThemeTokens {
    QString name;
    QString bgSurface;
    QString bgElevated;
    QString bgHover;
    QString bgActive;
    QString bgInput;
    QString border;
    QString borderStrong;
    QString textPrimary;
    QString textSecondary;
    QString textMuted;
    QString accent;
    QString accentHover;
    QString accentSoft;
    QString danger;
    QString dangerHover;
    QString success;
    QString warning;
    QString fontSans = "\"Noto Sans CJK SC\", \"Inter\", \"Ubuntu\", \"DejaVu Sans\", sans-serif";
    QString fontMono = "\"JetBrains Mono\", \"DejaVu Sans Mono\", monospace";
};

QString detectSystemThemeName();
ThemeTokens getTheme(const QString& name);
QString buildGlobalQss(const ThemeTokens& t);

} // namespace pixpinx
