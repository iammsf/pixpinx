#include "ui/icons.h"

#include <QColor>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QRectF>
#include <algorithm>
#include <cmath>

namespace pixpinx {

QPixmap renderVectorIcon(const QString& name, const QString& colorHex, int size, double dpr) {
    int px = std::max(12, static_cast<int>(std::lround(size * dpr)));
    QPixmap pm(px, px);
    pm.setDevicePixelRatio(dpr);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    double s = size / 24.0;
    p.scale(s, s);

    QColor c(colorHex);
    QPen pen(c, 1.85, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    if (name == "rect") {
        p.drawRoundedRect(QRectF(4, 5, 16, 14), 2.0, 2.0);
    } else if (name == "ellipse") {
        p.drawEllipse(QRectF(4, 5, 16, 14));
    } else if (name == "arrow") {
        p.drawLine(QPointF(5, 19), QPointF(19, 5));
        p.drawLine(QPointF(11, 5), QPointF(19, 5));
        p.drawLine(QPointF(19, 5), QPointF(19, 13));
    } else if (name == "line") {
        p.drawLine(QPointF(4, 19), QPointF(20, 5));
    } else if (name == "brush") {
        QPainterPath path;
        path.moveTo(4, 18);
        path.cubicTo(8, 12, 12, 16, 15, 9);
        path.cubicTo(17, 6, 19, 6, 20, 6);
        p.drawPath(path);
    } else if (name == "highlighter") {
        p.drawLine(QPointF(6, 17), QPointF(15, 8));
        p.drawLine(QPointF(12, 5), QPointF(19, 12));
        p.drawLine(QPointF(4, 20), QPointF(20, 20));
    } else if (name == "mosaic") {
        // Crisp 4x4 checkerboard mosaic icon (alternating solid & subtle translucent tiles)
        QColor lightTile = c;
        lightTile.setAlpha(68);
        for (int r = 0; r < 4; ++r) {
            for (int col = 0; col < 4; ++col) {
                QRectF cell(4.0 + col * 4.0, 4.0 + r * 4.0, 4.0, 4.0);
                p.fillRect(cell, ((r + col) % 2 == 0) ? c : lightTile);
            }
        }
        p.setPen(QPen(c, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(4.0, 4.0, 16.0, 16.0), 1.5, 1.5);
    } else if (name == "text") {
        p.drawLine(QPointF(5, 5), QPointF(19, 5));
        p.drawLine(QPointF(12, 5), QPointF(12, 19));
        p.drawLine(QPointF(9, 19), QPointF(15, 19));
    } else if (name == "step") {
        p.drawEllipse(QRectF(4, 4, 16, 16));
        p.drawLine(QPointF(12, 8.5), QPointF(12, 15.5));
        p.drawLine(QPointF(10.5, 10), QPointF(12, 8.5));
    } else if (name == "spotlight") {
        p.drawRoundedRect(QRectF(3.5, 4.5, 17, 15), 2.5, 2.5);
        p.drawEllipse(QRectF(8.5, 8.5, 7, 7));
    } else if (name == "undo") {
        p.drawLine(QPointF(9, 7), QPointF(5, 11));
        p.drawLine(QPointF(5, 11), QPointF(9, 15));
        QPainterPath path;
        path.moveTo(5, 11);
        path.lineTo(14.5, 11);
        path.arcTo(QRectF(10, 11, 9, 8), 90, -180);
        p.drawPath(path);
    } else if (name == "redo") {
        p.drawLine(QPointF(15, 7), QPointF(19, 11));
        p.drawLine(QPointF(19, 11), QPointF(15, 15));
        QPainterPath path;
        path.moveTo(19, 11);
        path.lineTo(9.5, 11);
        path.arcTo(QRectF(5, 11, 9, 8), 90, 180);
        p.drawPath(path);
    } else if (name == "long_capture") {
        p.drawRoundedRect(QRectF(6, 3.5, 12, 17), 2.0, 2.0);
        p.drawLine(QPointF(12, 7.5), QPointF(12, 16.5));
        p.drawLine(QPointF(9.5, 14), QPointF(12, 16.5));
        p.drawLine(QPointF(14.5, 14), QPointF(12, 16.5));
    } else if (name == "record") {
        p.drawEllipse(QRectF(4, 4, 16, 16));
        p.setBrush(c);
        p.setPen(Qt::NoPen);
        p.drawEllipse(QRectF(8.5, 8.5, 7, 7));
    } else if (name == "qr") {
        // Three QR finder squares + data modules
        p.drawRoundedRect(QRectF(4, 4, 6.5, 6.5), 1.0, 1.0);
        p.drawRoundedRect(QRectF(13.5, 4, 6.5, 6.5), 1.0, 1.0);
        p.drawRoundedRect(QRectF(4, 13.5, 6.5, 6.5), 1.0, 1.0);
        p.fillRect(QRectF(6.2, 6.2, 2.2, 2.2), c);
        p.fillRect(QRectF(15.7, 6.2, 2.2, 2.2), c);
        p.fillRect(QRectF(6.2, 15.7, 2.2, 2.2), c);
        p.fillRect(QRectF(13.5, 13.5, 2.6, 2.6), c);
        p.fillRect(QRectF(17.4, 13.5, 2.6, 2.6), c);
        p.fillRect(QRectF(13.5, 17.4, 2.6, 2.6), c);
        p.fillRect(QRectF(17.4, 17.4, 2.6, 2.6), c);
    } else if (name == "ocr") {
        p.drawLine(QPointF(4, 8), QPointF(4, 4));
        p.drawLine(QPointF(4, 4), QPointF(8, 4));
        p.drawLine(QPointF(16, 4), QPointF(20, 4));
        p.drawLine(QPointF(20, 4), QPointF(20, 8));
        p.drawLine(QPointF(4, 16), QPointF(4, 20));
        p.drawLine(QPointF(4, 20), QPointF(8, 20));
        p.drawLine(QPointF(16, 20), QPointF(20, 20));
        p.drawLine(QPointF(20, 20), QPointF(20, 16));
        p.drawLine(QPointF(8, 9.5), QPointF(16, 9.5));
        p.drawLine(QPointF(8, 12.5), QPointF(16, 12.5));
        p.drawLine(QPointF(8, 15.5), QPointF(13, 15.5));
    } else if (name == "pin") {
        p.drawLine(QPointF(12, 14), QPointF(12, 20.5));
        p.drawLine(QPointF(7, 14), QPointF(17, 14));
        p.drawLine(QPointF(8.5, 14), QPointF(9.5, 6));
        p.drawLine(QPointF(15.5, 14), QPointF(14.5, 6));
        p.drawLine(QPointF(8, 6), QPointF(16, 6));
    } else if (name == "save") {
        p.drawRoundedRect(QRectF(4.5, 4.5, 15, 15), 2.0, 2.0);
        p.drawRect(QRectF(8, 4.5, 8, 5));
        p.drawRect(QRectF(7.5, 13, 9, 6.5));
    } else if (name == "check") {
        p.drawLine(QPointF(5, 12.5), QPointF(10, 17.5));
        p.drawLine(QPointF(10, 17.5), QPointF(19, 6.5));
    } else if (name == "close") {
        p.drawLine(QPointF(6, 6), QPointF(18, 18));
        p.drawLine(QPointF(18, 6), QPointF(6, 18));
    } else if (name == "pause") {
        p.drawRoundedRect(QRectF(6.5, 5, 3.8, 14), 1.2, 1.2);
        p.drawRoundedRect(QRectF(13.7, 5, 3.8, 14), 1.2, 1.2);
    } else if (name == "play") {
        QPainterPath path;
        path.moveTo(7, 5);
        path.lineTo(19, 12);
        path.lineTo(7, 19);
        path.closeSubpath();
        p.setBrush(c);
        p.drawPath(path);
    } else if (name == "stop") {
        p.setBrush(c);
        p.drawRoundedRect(QRectF(6, 6, 12, 12), 2.2, 2.2);
    } else if (name == "auto_scroll") {
        p.drawLine(QPointF(12, 4), QPointF(12, 20));
        p.drawLine(QPointF(8, 8), QPointF(12, 4));
        p.drawLine(QPointF(16, 8), QPointF(12, 4));
        p.drawLine(QPointF(8, 16), QPointF(12, 20));
        p.drawLine(QPointF(16, 16), QPointF(12, 20));
    } else if (name == "crop_top") {
        p.drawLine(QPointF(4, 7), QPointF(20, 7));
        p.drawLine(QPointF(12, 10), QPointF(12, 19));
        p.drawLine(QPointF(9, 13), QPointF(12, 10));
        p.drawLine(QPointF(15, 13), QPointF(12, 10));
    } else if (name == "crop_bottom") {
        p.drawLine(QPointF(4, 17), QPointF(20, 17));
        p.drawLine(QPointF(12, 5), QPointF(12, 14));
        p.drawLine(QPointF(9, 11), QPointF(12, 14));
        p.drawLine(QPointF(15, 11), QPointF(12, 14));
    } else if (name == "app_logo") {
        p.setPen(Qt::NoPen);
        p.setBrush(QColor("#3B82F6"));
        p.drawRoundedRect(QRectF(2, 2, 20, 20), 5.5, 5.5);
        p.setPen(QPen(QColor("#FFFFFF"), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(6.5, 6.5, 11, 11), 2.2, 2.2);
        p.drawLine(QPointF(12, 12), QPointF(17.5, 17.5));
    } else {
        p.drawEllipse(QRectF(6, 6, 12, 12));
    }

    p.end();
    return pm;
}

QIcon makeVectorIcon(const QString& name, const QString& colorHex, int size) {
    return QIcon(renderVectorIcon(name, colorHex, size));
}

} // namespace pixpinx
