#pragma once

#include <QColor>
#include <QImage>
#include <QPoint>
#include <QRect>
#include <QSet>
#include <QString>
#include <QWidget>
#include <vector>

#include "core/config.h"
#include "ocr/ocr_dialog.h"
#include "ocr/ocr_engine.h"
#include "ui/theme.h"

namespace pixpinx {

QImage renderTextCardImage(const QString& text, const ThemeTokens& theme);
QImage renderColorCardImage(const QColor& col, const ThemeTokens& theme);

class PinWindow : public QWidget {
    Q_OBJECT
public:
    PinWindow(const QImage& image,
              const AppConfig& config,
              const ThemeTokens& theme,
              const OfflineOcrEngine& ocrEngine,
              const QPoint& initialPos = QPoint(),
              bool hasInitialPos = false,
              QWidget* parent = nullptr);
    ~PinWindow() override;

signals:
    void pinClosed(PinWindow* self);
    void openOcrDialogRequested(const QImage& image);
    void openQrDialogRequested(const QImage& image);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void runBackgroundOcr();
    void rebuildDisplayImage();
    void updateGeometryFromScale();
    int hitOcrBox(const QPoint& pos) const;
    void updateTextSelection();
    QString selectedText() const;
    void copyAllOcrText();
    void saveImage();
    void showContextMenu(const QPoint& globalPos);

    AppConfig config_;
    ThemeTokens theme_;
    OfflineOcrEngine ocrEngine_;

    QImage origImage_;
    QImage displayImage_;
    double scale_ = 1.0;
    double opacity_ = 1.0;
    int rotation_ = 0;
    bool flipH_ = false;
    bool flipV_ = false;

    bool draggingWindow_ = false;
    QPoint dragOffset_;

    bool textSelectEnabled_ = true;
    std::vector<OcrBox> ocrBoxes_;
    QSet<int> selectedIndices_;
    bool selectingText_ = false;
    QPoint selStart_;
    QPoint selEnd_;
    OcrWorker* ocrWorker_ = nullptr;
};

} // namespace pixpinx
