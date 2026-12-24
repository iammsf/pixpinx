#pragma once

#include <QImage>
#include <QRect>
#include <QString>
#include <QStringList>
#include <memory>
#include <vector>

namespace fanpin {

struct OcrBox {
    QString text;
    QRect rect;
    double confidence = 1.0;
};

struct OcrResult {
    std::vector<OcrBox> boxes;
    QString fullText;
    QString backend;
    int elapsedMs = 0;
    QString error;
};

struct OcrLanguageOption {
    QString code;        // "ppocr_v4" | "chi_sim+eng" | "eng" ...
    QString displayName;
};

QString defaultModelsDir();
bool isPpOcrV4Available(const QString& modelsDir = {});
std::vector<OcrBox> parseTesseractTsv(const QString& tsvText);
QString normalizeCjkPunctuation(const QString& text);
QStringList detectInstalledTesseractLangs();
std::vector<OcrLanguageOption> buildOcrLanguageOptions(const QString& modelsDir = {});

class OfflineOcrEngine {
public:
    explicit OfflineOcrEngine(const QString& engineOrLang = "ppocr_v4", const QString& customModelsDir = {});
    void setLanguages(const QString& engineOrLang);
    void setModelsDir(const QString& dir);
    OcrResult recognize(const QImage& image) const;

private:
    OcrResult recognizePpOcrV4(const QImage& image) const;
    OcrResult recognizeTesseract(const QImage& image) const;

    QString engineOrLang_;
    QString modelsDir_;
};

} // namespace fanpin
