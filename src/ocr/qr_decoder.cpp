#include "ocr/qr_decoder.h"

#include <QRegularExpression>
#include <QUrl>
#include <algorithm>
#include <limits>

#ifdef PIXPINX_USE_ZBAR
#include <zbar.h>
#endif

namespace pixpinx {

bool classifyQrUrl(const QString& rawText, QString* normalizedUrlOut) {
    QString s = rawText.trimmed();
    if (s.isEmpty() || s.contains('\n') || s.contains('\r') || s.contains(' ')) {
        return false;
    }

    static const QRegularExpression schemeRe(R"(^(https?|ftp|mailto)://\S+$)", QRegularExpression::CaseInsensitiveOption);
    if (schemeRe.match(s).hasMatch()) {
        QUrl u(s);
        if (u.isValid() && !u.scheme().isEmpty()) {
            if (normalizedUrlOut) *normalizedUrlOut = u.toString();
            return true;
        }
    }

    if (s.startsWith("mailto:", Qt::CaseInsensitive) && s.contains('@')) {
        if (normalizedUrlOut) *normalizedUrlOut = s;
        return true;
    }

    static const QRegularExpression wwwRe(R"(^www\.[a-zA-Z0-9-]+(\.[a-zA-Z0-9-]+)+(/.*)?$)",
                                          QRegularExpression::CaseInsensitiveOption);
    if (wwwRe.match(s).hasMatch()) {
        if (normalizedUrlOut) *normalizedUrlOut = "https://" + s;
        return true;
    }

    return false;
}

#ifdef PIXPINX_USE_ZBAR
namespace {
std::vector<QrCodeResult> scanGrayscaleWithZbar(const QImage& gray) {
    std::vector<QrCodeResult> found;
    if (gray.isNull() || gray.width() < 16 || gray.height() < 16) return found;

    // Pack contiguous Y800 buffer (QImage scanlines may have 4-byte alignment padding)
    const int w = gray.width();
    const int h = gray.height();
    std::vector<uchar> buf(static_cast<size_t>(w) * static_cast<size_t>(h));
    for (int y = 0; y < h; ++y) {
        const uchar* src = gray.constScanLine(y);
        std::copy(src, src + w, buf.data() + static_cast<size_t>(y) * w);
    }

    zbar::ImageScanner scanner;
    scanner.set_config(zbar::ZBAR_NONE, zbar::ZBAR_CFG_ENABLE, 0);
    scanner.set_config(zbar::ZBAR_QRCODE, zbar::ZBAR_CFG_ENABLE, 1);
    scanner.set_config(zbar::ZBAR_CODE128, zbar::ZBAR_CFG_ENABLE, 1);
    scanner.set_config(zbar::ZBAR_EAN13, zbar::ZBAR_CFG_ENABLE, 1);

    zbar::Image zimg(static_cast<unsigned int>(w), static_cast<unsigned int>(h), "Y800", buf.data(), buf.size());
    int n = scanner.scan(zimg);
    if (n <= 0) {
        zimg.set_data(nullptr, 0);
        return found;
    }

    for (auto sym = zimg.symbol_begin(); sym != zimg.symbol_end(); ++sym) {
        QString payload = QString::fromUtf8(sym->get_data().c_str(), static_cast<qsizetype>(sym->get_data().size()));
        if (payload.isEmpty()) continue;

        int minX = std::numeric_limits<int>::max();
        int minY = std::numeric_limits<int>::max();
        int maxX = std::numeric_limits<int>::min();
        int maxY = std::numeric_limits<int>::min();
        int locSize = sym->get_location_size();
        for (int i = 0; i < locSize; ++i) {
            int lx = sym->get_location_x(i);
            int ly = sym->get_location_y(i);
            minX = std::min(minX, lx);
            minY = std::min(minY, ly);
            maxX = std::max(maxX, lx);
            maxY = std::max(maxY, ly);
        }
        QRect box = (locSize > 0 && maxX >= minX && maxY >= minY)
                        ? QRect(minX, minY, std::max(1, maxX - minX + 1), std::max(1, maxY - minY + 1))
                        : QRect(0, 0, w, h);

        QrCodeResult item;
        item.text = payload;
        item.format = QString::fromUtf8(sym->get_type_name().c_str());
        item.rect = box.intersected(QRect(0, 0, w, h));
        item.isUrl = classifyQrUrl(payload, &item.openUrl);
        found.push_back(std::move(item));
    }

    zimg.set_data(nullptr, 0);
    return found;
}
} // namespace
#endif

std::vector<QrCodeResult> decodeQrCodes(const QImage& image) {
    std::vector<QrCodeResult> results;
    if (image.isNull() || image.width() < 16 || image.height() < 16) {
        return results;
    }

#ifdef PIXPINX_USE_ZBAR
    QImage gray = image.convertToFormat(QImage::Format_Grayscale8);
    results = scanGrayscaleWithZbar(gray);

    // Second pass on inverted grayscale for dark-mode white-on-black QR codes
    if (results.empty()) {
        QImage inv = gray;
        inv.invertPixels(QImage::InvertRgb);
        results = scanGrayscaleWithZbar(inv);
    }

    // Deduplicate identical payloads with overlapping bounding rects
    std::vector<QrCodeResult> deduped;
    for (const auto& r : results) {
        bool dup = false;
        for (const auto& existing : deduped) {
            if (existing.text == r.text && existing.rect.intersects(r.rect)) {
                dup = true;
                break;
            }
        }
        if (!dup) deduped.push_back(r);
    }
    results = std::move(deduped);

    // Stable visual reading order: top-to-bottom row band, then left-to-right
    std::sort(results.begin(), results.end(), [](const QrCodeResult& a, const QrCodeResult& b) {
        int bandA = a.rect.center().y() / 48;
        int bandB = b.rect.center().y() / 48;
        if (bandA != bandB) return bandA < bandB;
        return a.rect.left() < b.rect.left();
    });
#endif

    return results;
}

} // namespace pixpinx
