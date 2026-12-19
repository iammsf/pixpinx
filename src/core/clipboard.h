#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <optional>
#include <tuple>

namespace pixpinx {

struct ClipboardPayload {
    enum class Kind { Empty, Image, Color, Text };
    Kind kind = Kind::Empty;
    QImage image;
    QString text;
    QColor color;
};

std::optional<QColor> parseColorString(const QString& text);
std::tuple<int, int, int> rgbToHsl(int r, int g, int b);
QString formatColor(const QColor& c, const QString& mode = "HEX");

ClipboardPayload readClipboard();
bool copyImageToClipboard(const QImage& img);
bool copyTextToClipboard(const QString& text);

} // namespace pixpinx
