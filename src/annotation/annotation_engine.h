#pragma once

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QPointF>
#include <QRect>
#include <QString>
#include <vector>

namespace pixpinx {

struct AnnotationItem {
    QString tool; // rect | ellipse | arrow | line | brush | highlighter | mosaic | text | step | spotlight
    QString color = "#EF4444";
    int strokeWidth = 3;
    std::vector<QPointF> points;
    QString text;
    int stepNum = 1;
    int fontSize = 15;
};

class AnnotationStack {
public:
    void push(const AnnotationItem& item);
    bool undo();
    bool redo();
    void clear();
    int nextStepNumber() const;
    const std::vector<AnnotationItem>& items() const { return items_; }

private:
    std::vector<AnnotationItem> items_;
    std::vector<AnnotationItem> redo_;
};

double mosaicBrushDiameter(int strokeWidth);

void renderAnnotations(QPainter& painter,
                       const std::vector<AnnotationItem>& items,
                       const QImage* baseImage = nullptr,
                       double offsetX = 0.0,
                       double offsetY = 0.0,
                       const QRect* clipRect = nullptr,
                       double baseDpr = 1.0);

} // namespace pixpinx
