#include "ocr/qr_dialog.h"

#include <QDesktopServices>
#include <QFont>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

#include "core/clipboard.h"

namespace pixpinx {

QrPreviewWidget::QrPreviewWidget(const QImage& image,
                                 const std::vector<QrCodeResult>& results,
                                 const ThemeTokens& theme,
                                 QWidget* parent)
    : QWidget(parent), image_(image), results_(results), theme_(theme) {
    setMinimumSize(240, 180);
    setMaximumHeight(260);
    setMouseTracking(true);
}

void QrPreviewWidget::setSelectedIndex(int idx) {
    selectedIdx_ = idx;
    update();
}

QRectF QrPreviewWidget::imageDisplayRect() const {
    if (image_.isNull() || width() <= 4 || height() <= 4) return QRectF();
    double pad = 6.0;
    double aw = width() - pad * 2.0;
    double ah = height() - pad * 2.0;
    double scale = std::min(aw / image_.width(), ah / image_.height());
    double dw = image_.width() * scale;
    double dh = image_.height() * scale;
    return QRectF((width() - dw) * 0.5, (height() - dh) * 0.5, dw, dh);
}

QRectF QrPreviewWidget::qrToWidgetRect(const QRect& qrRect, const QRectF& dispRect) const {
    if (image_.isNull() || dispRect.isEmpty()) return QRectF();
    double sx = dispRect.width() / image_.width();
    double sy = dispRect.height() / image_.height();
    return QRectF(dispRect.x() + qrRect.x() * sx,
                  dispRect.y() + qrRect.y() * sy,
                  qrRect.width() * sx,
                  qrRect.height() * sy);
}

int QrPreviewWidget::hitQrAt(const QPoint& pos) const {
    QRectF disp = imageDisplayRect();
    for (int i = 0; i < static_cast<int>(results_.size()); ++i) {
        if (qrToWidgetRect(results_[i].rect, disp).adjusted(-4, -4, 4, 4).contains(pos)) {
            return i;
        }
    }
    return -1;
}

void QrPreviewWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);

    p.setPen(QPen(QColor(theme_.border), 1));
    p.setBrush(QColor(theme_.bgInput));
    p.drawRoundedRect(rect().adjusted(0, 0, -1, -1), 8, 8);

    QRectF disp = imageDisplayRect();
    if (!disp.isEmpty()) {
        p.drawImage(disp, image_);

        for (int i = 0; i < static_cast<int>(results_.size()); ++i) {
            QRectF r = qrToWidgetRect(results_[i].rect, disp);
            bool active = (i == selectedIdx_);
            QColor col(active ? theme_.accent : theme_.success);

            QColor fill = col;
            fill.setAlpha(active ? 55 : 28);
            p.setPen(QPen(col, active ? 2.4 : 1.6));
            p.setBrush(fill);
            p.drawRoundedRect(r, 4, 4);

            // Numbered badge on top-left corner of each QR code
            QRectF badge(r.left() - 2, std::max(disp.top(), r.top() - 20.0), 22, 18);
            p.setPen(Qt::NoPen);
            p.setBrush(col);
            p.drawRoundedRect(badge, 4, 4);
            p.setPen(QColor("#FFFFFF"));
            p.setFont(QFont("JetBrains Mono", 9, QFont::Bold));
            p.drawText(badge, Qt::AlignCenter, QString::number(i + 1));
        }
    }
    p.end();
}

void QrPreviewWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        int hit = hitQrAt(event->position().toPoint());
        if (hit >= 0) {
            selectedIdx_ = hit;
            update();
            emit qrClicked(hit);
            event->accept();
            return;
        }
    }
    QWidget::mousePressEvent(event);
}

void QrPreviewWidget::mouseMoveEvent(QMouseEvent* event) {
    setCursor(hitQrAt(event->position().toPoint()) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    QWidget::mouseMoveEvent(event);
}

QrResultDialog::QrResultDialog(const QImage& image,
                               const std::vector<QrCodeResult>& results,
                               const ThemeTokens& theme,
                               QWidget* parent)
    : UnifiedDialog(results.size() > 1
                        ? QString("二维码识别 · 检测到 %1 个（点击选择）").arg(results.size())
                        : QString("二维码识别"),
                    theme,
                    parent),
      results_(results) {
    setAttribute(Qt::WA_DeleteOnClose, true);
    resize(results.size() > 1 ? 620 : 520, results.size() > 1 ? 520 : 440);

    if (results_.empty()) {
        auto* emptyLbl = new QLabel("未在当前截图中检测到二维码或条形码。", body_);
        emptyLbl->setStyleSheet(QString("color: %1; padding: 24px 0;").arg(theme.textSecondary));
        emptyLbl->setAlignment(Qt::AlignCenter);
        bodyLayout_->addWidget(emptyLbl, 1);

        auto* row = new QHBoxLayout();
        row->addStretch(1);
        auto* btnClose = new QPushButton("关闭", body_);
        connect(btnClose, &QPushButton::clicked, this, &QDialog::accept);
        row->addWidget(btnClose);
        bodyLayout_->addLayout(row);
        return;
    }

    // Top preview with clickable numbered QR boxes
    preview_ = new QrPreviewWidget(image, results_, theme, body_);
    connect(preview_, &QrPreviewWidget::qrClicked, this, &QrResultDialog::selectIndex);
    bodyLayout_->addWidget(preview_);

    // Multi-QR selector list when >= 2 QR codes detected
    if (results_.size() > 1) {
        auto* hint = new QLabel("点击上方编号框或下方列表选择要转换/打开的二维码：", body_);
        hint->setStyleSheet(QString("color: %1; font-size: 12px;").arg(theme.textSecondary));
        bodyLayout_->addWidget(hint);

        listWidget_ = new QListWidget(body_);
        listWidget_->setMaximumHeight(104);
        listWidget_->setStyleSheet(QString(R"(
            QListWidget {
                background-color: %1;
                border: 1px solid %2;
                border-radius: 8px;
                padding: 4px;
                outline: none;
            }
            QListWidget::item {
                padding: 5px 8px;
                border-radius: 6px;
                color: %3;
            }
            QListWidget::item:selected {
                background-color: %4;
                color: %3;
            }
            QListWidget::item:hover:!selected {
                background-color: %5;
            }
        )")
                                       .arg(theme.bgInput, theme.border, theme.textPrimary, theme.accentSoft, theme.bgHover));

        for (int i = 0; i < static_cast<int>(results_.size()); ++i) {
            const auto& r = results_[i];
            QString tag = r.isUrl ? "[链接]" : "[文本]";
            QString snippet = r.text.simplified();
            if (snippet.size() > 64) snippet = snippet.left(64) + "...";
            listWidget_->addItem(QString("#%1  %2  %3").arg(i + 1).arg(tag, snippet));
        }
        connect(listWidget_, &QListWidget::currentRowChanged, this, [this](int row) {
            if (row >= 0) selectIndex(row);
        });
        bodyLayout_->addWidget(listWidget_);
    }

    // Type badge row
    auto* badgeRow = new QHBoxLayout();
    typeBadge_ = new QLabel(body_);
    badgeRow->addWidget(typeBadge_);
    badgeRow->addStretch(1);
    bodyLayout_->addLayout(badgeRow);

    // Content text area
    contentEdit_ = new QPlainTextEdit(body_);
    contentEdit_->setMaximumHeight(110);
    bodyLayout_->addWidget(contentEdit_, 1);

    // Action buttons
    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(8);

    if (results_.size() > 1) {
        auto* btnCopyAll = new QPushButton("复制全部", body_);
        connect(btnCopyAll, &QPushButton::clicked, this, &QrResultDialog::copyAll);
        btnRow->addWidget(btnCopyAll);
    }

    btnRow->addStretch(1);

    btnCopy_ = new QPushButton("复制内容", body_);
    connect(btnCopy_, &QPushButton::clicked, this, &QrResultDialog::copyCurrent);
    btnRow->addWidget(btnCopy_);

    btnOpenUrl_ = new QPushButton("打开链接", body_);
    btnOpenUrl_->setProperty("variant", "primary");
    connect(btnOpenUrl_, &QPushButton::clicked, this, &QrResultDialog::openCurrentUrl);
    btnRow->addWidget(btnOpenUrl_);

    auto* btnClose = new QPushButton("关闭", body_);
    connect(btnClose, &QPushButton::clicked, this, &QDialog::accept);
    btnRow->addWidget(btnClose);

    bodyLayout_->addLayout(btnRow);

    selectIndex(0);
}

void QrResultDialog::selectIndex(int idx) {
    if (idx < 0 || idx >= static_cast<int>(results_.size())) return;
    currentIdx_ = idx;
    const auto& r = results_[idx];

    if (preview_) preview_->setSelectedIndex(idx);
    if (listWidget_ && listWidget_->currentRow() != idx) {
        listWidget_->blockSignals(true);
        listWidget_->setCurrentRow(idx);
        listWidget_->blockSignals(false);
    }

    QString kindTxt = r.isUrl ? "网页链接 (支持直接打开)" : "纯文本内容";
    QString badgeColor = r.isUrl ? theme_.accent : theme_.success;
    typeBadge_->setText(QString("当前选中 #%1 · %2 · %3").arg(idx + 1).arg(kindTxt, r.format));
    typeBadge_->setStyleSheet(QString("color: %1; font-size: 12px; font-weight: 600;").arg(badgeColor));

    contentEdit_->setPlainText(r.text);
    btnOpenUrl_->setVisible(r.isUrl);
    btnCopy_->setText(r.isUrl ? "复制链接" : "复制文本");
    btnCopy_->setProperty("variant", r.isUrl ? "" : "primary");
    btnCopy_->style()->unpolish(btnCopy_);
    btnCopy_->style()->polish(btnCopy_);
}

void QrResultDialog::openCurrentUrl() {
    if (currentIdx_ < 0 || currentIdx_ >= static_cast<int>(results_.size())) return;
    const auto& r = results_[currentIdx_];
    if (!r.isUrl || r.openUrl.isEmpty()) return;
    if (QDesktopServices::openUrl(QUrl(r.openUrl))) {
        UnifiedToast::showMessage("已在默认浏览器打开链接", theme_, "success", 1600);
    } else {
        UnifiedToast::showMessage("无法打开链接，已复制到剪贴板", theme_, "warning", 2000);
        copyTextToClipboard(r.openUrl);
    }
}

void QrResultDialog::copyCurrent() {
    QString txt = contentEdit_->toPlainText();
    if (!txt.isEmpty()) {
        copyTextToClipboard(txt);
        UnifiedToast::showMessage("已复制二维码内容", theme_, "success", 1500);
    }
}

void QrResultDialog::copyAll() {
    QStringList all;
    for (int i = 0; i < static_cast<int>(results_.size()); ++i) {
        all << QString("#%1: %2").arg(i + 1).arg(results_[i].text);
    }
    copyTextToClipboard(all.join('\n'));
    UnifiedToast::showMessage(QString("已复制全部 %1 个二维码内容").arg(results_.size()), theme_, "success", 1600);
}

} // namespace pixpinx
