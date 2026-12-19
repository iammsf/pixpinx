#pragma once

#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRectF>
#include <QWidget>
#include <vector>

#include "ocr/qr_decoder.h"
#include "ui/components.h"

namespace pixpinx {

class QrPreviewWidget : public QWidget {
    Q_OBJECT
public:
    QrPreviewWidget(const QImage& image,
                    const std::vector<QrCodeResult>& results,
                    const ThemeTokens& theme,
                    QWidget* parent = nullptr);

    void setSelectedIndex(int idx);

signals:
    void qrClicked(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    QRectF imageDisplayRect() const;
    QRectF qrToWidgetRect(const QRect& qrRect, const QRectF& dispRect) const;
    int hitQrAt(const QPoint& pos) const;

    QImage image_;
    std::vector<QrCodeResult> results_;
    ThemeTokens theme_;
    int selectedIdx_ = 0;
};

class QrResultDialog : public UnifiedDialog {
    Q_OBJECT
public:
    QrResultDialog(const QImage& image,
                   const std::vector<QrCodeResult>& results,
                   const ThemeTokens& theme,
                   QWidget* parent = nullptr);

private:
    void selectIndex(int idx);
    void openCurrentUrl();
    void copyCurrent();
    void copyAll();

    std::vector<QrCodeResult> results_;
    int currentIdx_ = 0;

    QrPreviewWidget* preview_ = nullptr;
    QListWidget* listWidget_ = nullptr;
    QLabel* typeBadge_ = nullptr;
    QPlainTextEdit* contentEdit_ = nullptr;
    QPushButton* btnOpenUrl_ = nullptr;
    QPushButton* btnCopy_ = nullptr;
};

} // namespace pixpinx
