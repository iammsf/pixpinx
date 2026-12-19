#include "ocr/ocr_dialog.h"

#include <QHBoxLayout>

#include "core/clipboard.h"

namespace pixpinx {

OcrWorker::OcrWorker(const OfflineOcrEngine& engine, const QImage& image, QObject* parent)
    : QThread(parent), engine_(engine), image_(image) {}

void OcrWorker::run() {
    emit finishedOcr(engine_.recognize(image_));
}

OcrResultDialog::OcrResultDialog(const QImage& image,
                                 const OfflineOcrEngine& engine,
                                 const ThemeTokens& theme,
                                 bool autoCopy,
                                 QWidget* parent)
    : UnifiedDialog("文字识别 (本地离线 OCR)", theme, parent),
      engine_(engine),
      image_(image),
      autoCopy_(autoCopy) {
    qRegisterMetaType<pixpinx::OcrResult>("pixpinx::OcrResult");
    setAttribute(Qt::WA_DeleteOnClose, true);
    resize(540, 400);

    statusLbl_ = new QLabel("正在本地离线识别文字...", body_);
    statusLbl_->setStyleSheet(QString("color: %1; font-size: 12px;").arg(theme.textSecondary));
    bodyLayout_->addWidget(statusLbl_);

    editor_ = new QPlainTextEdit(body_);
    editor_->setPlaceholderText("识别结果将显示在此处，可直接编辑或复制...");
    bodyLayout_->addWidget(editor_, 1);

    auto* row = new QHBoxLayout();
    btnRerun_ = new QPushButton("重新识别", body_);
    connect(btnRerun_, &QPushButton::clicked, this, &OcrResultDialog::startOcr);
    row->addWidget(btnRerun_);

    row->addStretch(1);

    auto* btnCopy = new QPushButton("复制全部", body_);
    btnCopy->setProperty("variant", "primary");
    connect(btnCopy, &QPushButton::clicked, this, [this]() {
        QString txt = editor_->toPlainText();
        if (!txt.trimmed().isEmpty()) {
            copyTextToClipboard(txt);
            UnifiedToast::showMessage("已复制识别文字", theme_, "success");
        }
    });
    row->addWidget(btnCopy);

    auto* btnClose = new QPushButton("关闭", body_);
    connect(btnClose, &QPushButton::clicked, this, &QDialog::accept);
    row->addWidget(btnClose);

    bodyLayout_->addLayout(row);
    startOcr();
}

OcrResultDialog::~OcrResultDialog() {
    if (worker_ && worker_->isRunning()) {
        worker_->quit();
        worker_->wait(500);
    }
}

void OcrResultDialog::startOcr() {
    if (worker_ && worker_->isRunning()) return;
    btnRerun_->setEnabled(false);
    statusLbl_->setText("正在本地离线识别文字...");
    worker_ = new OcrWorker(engine_, image_, this);
    connect(worker_, &OcrWorker::finishedOcr, this, &OcrResultDialog::onOcrDone);
    connect(worker_, &QThread::finished, worker_, &QObject::deleteLater);
    worker_->start();
}

void OcrResultDialog::onOcrDone(const OcrResult& res) {
    worker_ = nullptr;
    btnRerun_->setEnabled(true);
    if (!res.error.isEmpty()) {
        statusLbl_->setText(res.error);
        statusLbl_->setStyleSheet(QString("color: %1; font-size: 12px;").arg(theme_.danger));
        return;
    }
    if (res.fullText.trimmed().isEmpty()) {
        statusLbl_->setText(QString("未检测到文字 (%1 · %2ms)").arg(res.backend).arg(res.elapsedMs));
        editor_->clear();
        return;
    }
    editor_->setPlainText(res.fullText);
    statusLbl_->setText(QString("识别完成 · %1 行 · 引擎: %2 · 耗时 %3ms")
                            .arg(res.boxes.size())
                            .arg(res.backend)
                            .arg(res.elapsedMs));
    statusLbl_->setStyleSheet(QString("color: %1; font-size: 12px;").arg(theme_.success));
    if (autoCopy_) {
        copyTextToClipboard(res.fullText);
        UnifiedToast::showMessage("OCR 文字已自动复制到剪贴板", theme_, "success");
    }
}

} // namespace pixpinx
