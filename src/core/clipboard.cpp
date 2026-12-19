#include "core/clipboard.h"

#include <QClipboard>
#include <QGuiApplication>
#include <QMimeData>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>
#include <cmath>

namespace pixpinx {

std::optional<QColor> parseColorString(const QString& text) {
    QString s = text.trimmed();
    static const QRegularExpression hexRe(R"(^#?([0-9a-fA-F]{6}|[0-9a-fA-F]{3})$)");
    auto m = hexRe.match(s);
    if (m.hasMatch()) {
        QString h = m.captured(1);
        if (h.size() == 3) {
            h = QString("%1%1%2%2%3%3").arg(h[0]).arg(h[1]).arg(h[2]);
        }
        return QColor("#" + h);
    }
    static const QRegularExpression rgbRe(R"(^rgb\(\s*(\d{1,3})\s*,\s*(\d{1,3})\s*,\s*(\d{1,3})\s*\)$)",
                                          QRegularExpression::CaseInsensitiveOption);
    auto m2 = rgbRe.match(s);
    if (m2.hasMatch()) {
        int r = m2.captured(1).toInt();
        int g = m2.captured(2).toInt();
        int b = m2.captured(3).toInt();
        if (r <= 255 && g <= 255 && b <= 255) {
            return QColor(r, g, b);
        }
    }
    return std::nullopt;
}

std::tuple<int, int, int> rgbToHsl(int r, int g, int b) {
    double rf = r / 255.0, gf = g / 255.0, bf = b / 255.0;
    double mx = std::max({rf, gf, bf});
    double mn = std::min({rf, gf, bf});
    double l = (mx + mn) / 2.0;
    double h = 0.0, s = 0.0;
    if (mx != mn) {
        double d = mx - mn;
        s = (l > 0.5) ? d / (2.0 - mx - mn) : d / (mx + mn);
        if (mx == rf) {
            h = ((gf - bf) / d + (gf < bf ? 6.0 : 0.0)) / 6.0;
        } else if (mx == gf) {
            h = ((bf - rf) / d + 2.0) / 6.0;
        } else {
            h = ((rf - gf) / d + 4.0) / 6.0;
        }
    }
    return {static_cast<int>(std::round(h * 360.0)),
            static_cast<int>(std::round(s * 100.0)),
            static_cast<int>(std::round(l * 100.0))};
}

QString formatColor(const QColor& c, const QString& mode) {
    QString u = mode.toUpper();
    if (u == "RGB") {
        return QString("rgb(%1, %2, %3)").arg(c.red()).arg(c.green()).arg(c.blue());
    }
    if (u == "HSL") {
        auto [h, s, l] = rgbToHsl(c.red(), c.green(), c.blue());
        return QString("hsl(%1, %2%, %3%)").arg(h).arg(s).arg(l);
    }
    return QString("#%1%2%3")
        .arg(c.red(), 2, 16, QChar('0'))
        .arg(c.green(), 2, 16, QChar('0'))
        .arg(c.blue(), 2, 16, QChar('0'))
        .toUpper();
}

ClipboardPayload readClipboard() {
    ClipboardPayload out;
    auto* cb = QGuiApplication::clipboard();
    if (!cb) return out;
    const QMimeData* mime = cb->mimeData();
    if (!mime) return out;

    if (mime->hasImage()) {
        QImage img = cb->image();
        if (!img.isNull()) {
            out.kind = ClipboardPayload::Kind::Image;
            out.image = img;
            return out;
        }
    }
    if (mime->hasUrls()) {
        for (const QUrl& u : mime->urls()) {
            if (u.isLocalFile()) {
                QImage img(u.toLocalFile());
                if (!img.isNull()) {
                    out.kind = ClipboardPayload::Kind::Image;
                    out.image = img;
                    out.text = u.toLocalFile();
                    return out;
                }
            }
        }
    }
    if (mime->hasText()) {
        QString txt = cb->text().trimmed();
        if (!txt.isEmpty()) {
            if (auto col = parseColorString(txt); col.has_value()) {
                out.kind = ClipboardPayload::Kind::Color;
                out.color = *col;
                out.text = txt;
                return out;
            }
            out.kind = ClipboardPayload::Kind::Text;
            out.text = txt;
            return out;
        }
    }
    return out;
}

bool copyImageToClipboard(const QImage& img) {
    if (img.isNull()) return false;
    if (auto* cb = QGuiApplication::clipboard()) {
        cb->setImage(img);
        return true;
    }
    return false;
}

bool copyTextToClipboard(const QString& text) {
    if (auto* cb = QGuiApplication::clipboard()) {
        cb->setText(text);
        return true;
    }
    return false;
}

} // namespace pixpinx
