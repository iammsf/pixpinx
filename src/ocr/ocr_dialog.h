#pragma once

#include <QImage>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QThread>

#include "ocr/ocr_engine.h"
#include "ui/components.h"

namespace pixpinx {

class OcrWorker : public QThread {
    Q_OBJECT
public:
    OcrWorker(const OfflineOcrEngine& engine, const QImage& image, QObject* parent = nullptr);

signals:
    void finishedOcr(const pixpinx::OcrResult& result);

protected:
    void run() override;

private:
    OfflineOcrEngine engine_;
    QImage image_;
};

class OcrResultDialog : public UnifiedDialog {
    Q_OBJECT
public:
    OcrResultDialog(const QImage& image,
                    const OfflineOcrEngine& engine,
                    const ThemeTokens& theme,
                    bool autoCopy = false,
                    QWidget* parent = nullptr);
    ~OcrResultDialog() override;

private:
    void startOcr();
    void onOcrDone(const OcrResult& res);

    OfflineOcrEngine engine_;
    QImage image_;
    bool autoCopy_;
    OcrWorker* worker_ = nullptr;
    QLabel* statusLbl_ = nullptr;
    QPlainTextEdit* editor_ = nullptr;
    QPushButton* btnRerun_ = nullptr;
};

} // namespace pixpinx

Q_DECLARE_METATYPE(pixpinx::OcrResult)
