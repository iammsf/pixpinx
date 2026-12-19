#include "annotation/annotation_engine.h"

#include <QBrush>
#include <QFont>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPen>
#include <QPolygonF>
#include <algorithm>
#include <cmath>

namespace pixpinx {

double mosaicBrushDiameter(int strokeWidth) {
    return std::max(14.0, strokeWidth * 8.0);
}

namespace {

// True area-averaged pixel mosaic aligned to global tile coordinates so tiles never
// suffer nearest-neighbor black/white dropout holes or edge jitter during brushing.
QImage buildMosaicPatch(const QImage& baseImage, const QRect& valid, int blockSize) {
    if (valid.width() <= 0 || valid.height() <= 0) return {};

    const int blk = std::max(4, blockSize);
    const auto fmt = baseImage.format();
    const bool direct32 = (fmt == QImage::Format_RGB32 ||
                           fmt == QImage::Format_ARGB32 ||
                           fmt == QImage::Format_ARGB32_Premultiplied);
    QImage converted;
    const QImage* srcImg = &baseImage;
    int baseOffX = valid.x();
    int baseOffY = valid.y();
    if (!direct32) {
        converted = baseImage.copy(valid).convertToFormat(QImage::Format_RGB32);
        converted.setDevicePixelRatio(1.0);
        srcImg = &converted;
        baseOffX = 0;
        baseOffY = 0;
    }

    const int w = valid.width();
    const int h = valid.height();
    QImage out(w, h, QImage::Format_RGB32);
    out.setDevicePixelRatio(1.0);

    const int xPhase = valid.x() % blk;
    const int yPhase = valid.y() % blk;

    for (int ty = -yPhase; ty < h; ty += blk) {
        const int y0 = std::max(0, ty);
        const int y1 = std::min(h, ty + blk);
        if (y1 <= y0) continue;

        for (int tx = -xPhase; tx < w; tx += blk) {
            const int x0 = std::max(0, tx);
            const int x1 = std::min(w, tx + blk);
            if (x1 <= x0) continue;

            uint64_t rSum = 0, gSum = 0, bSum = 0;
            uint64_t count = 0;
            for (int y = y0; y < y1; ++y) {
                const QRgb* row = reinterpret_cast<const QRgb*>(srcImg->constScanLine(baseOffY + y)) + baseOffX;
                for (int x = x0; x < x1; ++x) {
                    QRgb px = row[x];
                    rSum += static_cast<uint64_t>(qRed(px));
                    gSum += static_cast<uint64_t>(qGreen(px));
                    bSum += static_cast<uint64_t>(qBlue(px));
                    ++count;
                }
            }
            if (count == 0) continue;
            const QRgb avg = qRgb(static_cast<int>(rSum / count),
                                  static_cast<int>(gSum / count),
                                  static_cast<int>(bSum / count));
            for (int y = y0; y < y1; ++y) {
                QRgb* dstRow = reinterpret_cast<QRgb*>(out.scanLine(y));
                for (int x = x0; x < x1; ++x) {
                    dstRow[x] = avg;
                }
            }
        }
    }
    return out;
}

} // namespace

void AnnotationStack::push(const AnnotationItem& item) {
    items_.push_back(item);
    redo_.clear();
}

bool AnnotationStack::undo() {
    if (items_.empty()) return false;
    redo_.push_back(std::move(items_.back()));
    items_.pop_back();
    return true;
}

bool AnnotationStack::redo() {
    if (redo_.empty()) return false;
    items_.push_back(std::move(redo_.back()));
    redo_.pop_back();
    return true;
}

void AnnotationStack::clear() {
    items_.clear();
    redo_.clear();
}

int AnnotationStack::nextStepNumber() const {
    int maxStep = 0;
    for (const auto& it : items_) {
        if (it.tool == "step") {
            maxStep = std::max(maxStep, it.stepNum);
        }
    }
    return maxStep + 1;
}

void renderAnnotations(QPainter& painter,
                       const std::vector<AnnotationItem>& items,
                       const QImage* baseImage,
                       double offsetX,
                       double offsetY,
                       const QRect* clipRect,
                       double baseDpr) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (clipRect) {
        painter.setClipRect(*clipRect);
    }
    const double dpr = (baseDpr > 0.1) ? baseDpr : 1.0;

    for (const auto& item : items) {
        if (item.points.empty()) continue;
        std::vector<QPointF> pts;
        pts.reserve(item.points.size());
        for (const auto& pt : item.points) {
            pts.emplace_back(pt.x() - offsetX, pt.y() - offsetY);
        }
        QColor col(item.color);

        if (item.tool == "rect" && pts.size() >= 2) {
            painter.setPen(QPen(col, item.strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::MiterJoin));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(QRectF(pts.front(), pts.back()).normalized());
        } else if (item.tool == "ellipse" && pts.size() >= 2) {
            painter.setPen(QPen(col, item.strokeWidth, Qt::SolidLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawEllipse(QRectF(pts.front(), pts.back()).normalized());
        } else if (item.tool == "line" && pts.size() >= 2) {
            painter.setPen(QPen(col, item.strokeWidth, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(pts.front(), pts.back());
        } else if (item.tool == "arrow" && pts.size() >= 2) {
            QPointF p1 = pts.front();
            QPointF p2 = pts.back();
            double dx = p2.x() - p1.x();
            double dy = p2.y() - p1.y();
            double len = std::hypot(dx, dy);
            if (len < 2.0) continue;
            double angle = std::atan2(dy, dx);
            double headLen = std::max(12.0, item.strokeWidth * 4.2);
            double headAngle = 28.0 * M_PI / 180.0;

            QPointF shaftEnd(p2.x() - std::cos(angle) * headLen * 0.65,
                             p2.y() - std::sin(angle) * headLen * 0.65);
            painter.setPen(QPen(col, item.strokeWidth, Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(p1, shaftEnd);

            QPointF w1(p2.x() - headLen * std::cos(angle - headAngle),
                       p2.y() - headLen * std::sin(angle - headAngle));
            QPointF w2(p2.x() - headLen * std::cos(angle + headAngle),
                       p2.y() - headLen * std::sin(angle + headAngle));
            painter.setPen(Qt::NoPen);
            painter.setBrush(col);
            painter.drawPolygon(QPolygonF({p2, w1, w2}));
        } else if (item.tool == "brush" && pts.size() >= 2) {
            painter.setPen(QPen(col, item.strokeWidth, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            QPainterPath path(pts[0]);
            for (size_t i = 1; i < pts.size(); ++i) path.lineTo(pts[i]);
            painter.drawPath(path);
        } else if (item.tool == "highlighter" && pts.size() >= 2) {
            QColor hl = col;
            hl.setAlpha(95);
            painter.setPen(QPen(hl, std::max(12, item.strokeWidth * 4), Qt::SolidLine, Qt::FlatCap, Qt::RoundJoin));
            painter.setBrush(Qt::NoBrush);
            QPainterPath path(pts[0]);
            for (size_t i = 1; i < pts.size(); ++i) path.lineTo(pts[i]);
            painter.drawPath(path);
        } else if (item.tool == "mosaic" && !pts.empty()) {
            const double brushDia = mosaicBrushDiameter(item.strokeWidth);
            const double brushRad = brushDia * 0.5;
            QPainterPath strokeRegion;
            double totalLen = 0.0;
            for (size_t i = 1; i < pts.size(); ++i) {
                totalLen += std::hypot(pts[i].x() - pts[i - 1].x(), pts[i].y() - pts[i - 1].y());
            }
            if (pts.size() == 1 || totalLen < 0.5) {
                strokeRegion.addEllipse(pts[0], brushRad, brushRad);
            } else {
                QPainterPath centerline(pts[0]);
                for (size_t i = 1; i < pts.size(); ++i) centerline.lineTo(pts[i]);
                QPainterPathStroker stroker;
                stroker.setWidth(brushDia);
                stroker.setCapStyle(Qt::RoundCap);
                stroker.setJoinStyle(Qt::RoundJoin);
                strokeRegion = stroker.createStroke(centerline);
            }

            QRect bounds = strokeRegion.boundingRect().toAlignedRect();
            if (clipRect) bounds = bounds.intersected(*clipRect);
            if (!bounds.isEmpty()) {
                painter.save();
                painter.setClipPath(strokeRegion, Qt::IntersectClip);
                if (baseImage && !baseImage->isNull()) {
                    const int physBlock = std::max(6, static_cast<int>(std::lround(item.strokeWidth * dpr * 3.0)));
                    const int sx = static_cast<int>(std::floor((bounds.left() + offsetX) * dpr));
                    const int sy = static_cast<int>(std::floor((bounds.top() + offsetY) * dpr));
                    const int ex = static_cast<int>(std::ceil((bounds.right() + 1 + offsetX) * dpr));
                    const int ey = static_cast<int>(std::ceil((bounds.bottom() + 1 + offsetY) * dpr));

                    const int alignedX0 = (sx >= 0) ? (sx / physBlock) * physBlock : 0;
                    const int alignedY0 = (sy >= 0) ? (sy / physBlock) * physBlock : 0;
                    const int alignedX1 = ((std::max(0, ex) + physBlock - 1) / physBlock) * physBlock;
                    const int alignedY1 = ((std::max(0, ey) + physBlock - 1) / physBlock) * physBlock;

                    QRect valid = QRect(alignedX0, alignedY0,
                                        std::max(0, alignedX1 - alignedX0),
                                        std::max(0, alignedY1 - alignedY0))
                                      .intersected(QRect(0, 0, baseImage->width(), baseImage->height()));
                    if (!valid.isEmpty()) {
                        QImage pix = buildMosaicPatch(*baseImage, valid, physBlock);
                        if (!pix.isNull()) {
                            QRectF targetRect(valid.x() / dpr - offsetX,
                                              valid.y() / dpr - offsetY,
                                              valid.width() / dpr,
                                              valid.height() / dpr);
                            painter.drawImage(targetRect, pix);
                        }
                    }
                } else {
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(QColor(120, 120, 120, 210));
                    painter.drawPath(strokeRegion);
                }
                painter.restore();
            }
        } else if (item.tool == "spotlight" && pts.size() >= 2) {
            QRectF spot = QRectF(pts.front(), pts.back()).normalized();
            QRectF bounds = clipRect ? QRectF(*clipRect) : QRectF(painter.viewport());
            QPainterPath outer;
            outer.addRect(bounds);
            QPainterPath inner;
            inner.addRoundedRect(spot, 6.0, 6.0);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 130));
            painter.drawPath(outer.subtracted(inner));
            painter.setPen(QPen(QColor(255, 255, 255, 190), 1.5));
            painter.setBrush(Qt::NoBrush);
            painter.drawRoundedRect(spot, 6.0, 6.0);
        } else if (item.tool == "step") {
            QPointF center = pts[0];
            double radius = std::max(12.0, 10.0 + item.strokeWidth * 1.2);
            painter.setPen(QPen(QColor("#FFFFFF"), 1.5));
            painter.setBrush(col);
            painter.drawEllipse(center, radius, radius);
            QFont f("Noto Sans CJK SC", std::max(10, static_cast<int>(radius * 0.9)), QFont::Bold);
            painter.setFont(f);
            painter.setPen(QColor("#FFFFFF"));
            painter.drawText(QRectF(center.x() - radius, center.y() - radius, radius * 2, radius * 2),
                             Qt::AlignCenter, QString::number(item.stepNum));
        } else if (item.tool == "text" && !item.text.isEmpty()) {
            QFont f("Noto Sans CJK SC", std::max(12, item.fontSize + item.strokeWidth * 2), QFont::Medium);
            painter.setFont(f);
            painter.setPen(QColor(0, 0, 0, 150));
            painter.drawText(QPointF(pts[0].x() + 1, pts[0].y() + 1), item.text);
            painter.setPen(col);
            painter.drawText(pts[0], item.text);
        }
    }

    painter.restore();
}

} // namespace pixpinx
