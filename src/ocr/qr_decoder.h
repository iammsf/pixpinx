#pragma once

#include <QImage>
#include <QRect>
#include <QString>
#include <vector>

namespace pixpinx {

struct QrCodeResult {
    QString text;
    QString format;   // e.g. "QR-Code"
    QRect rect;       // Bounding box in input image coordinates
    bool isUrl = false;
    QString openUrl;  // Normalized URL ready for QDesktopServices::openUrl
};

bool classifyQrUrl(const QString& text, QString* normalizedUrlOut = nullptr);
std::vector<QrCodeResult> decodeQrCodes(const QImage& image);

} // namespace pixpinx
