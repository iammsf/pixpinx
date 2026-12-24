#include "ocr/ocr_engine.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QPainter>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTextStream>
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <queue>
#include <tuple>

#include "core/reliability.h"

#ifdef FANPIN_USE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#endif

namespace fanpin {

QString defaultModelsDir() {
    QString data = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (data.isEmpty()) data = QDir::homePath() + "/.local/share";
    return data + "/fanpin/models";
}

bool isPpOcrV4Available(const QString& modelsDir) {
#ifndef FANPIN_USE_ONNXRUNTIME
    Q_UNUSED(modelsDir);
    return false;
#else
    QString dir = modelsDir.isEmpty() ? defaultModelsDir() : modelsDir;
    return QFileInfo::exists(dir + "/ch_PP-OCRv4_det_infer.onnx") &&
           QFileInfo::exists(dir + "/ch_PP-OCRv4_rec_infer.onnx") &&
           QFileInfo::exists(dir + "/ppocr_keys_v1.txt");
#endif
}

QStringList detectInstalledTesseractLangs() {
    QString tessBin = QStandardPaths::findExecutable("tesseract");
    if (tessBin.isEmpty()) return {};
    QProcess proc;
    proc.start(tessBin, {"--list-langs"});
    if (!proc.waitForFinished(5000) || proc.exitCode() != 0) return {};

    QString out = QString::fromUtf8(proc.readAllStandardOutput()) + "\n" +
                  QString::fromUtf8(proc.readAllStandardError());
    QStringList langs;
    for (const QString& raw : out.split('\n', Qt::SkipEmptyParts)) {
        QString line = raw.trimmed();
        if (line.isEmpty() || line.startsWith("List of available", Qt::CaseInsensitive) || line == "osd") continue;
        if (!langs.contains(line)) langs << line;
    }
    return langs;
}

std::vector<OcrLanguageOption> buildOcrLanguageOptions(const QString& modelsDir) {
    std::vector<OcrLanguageOption> opts;
    if (isPpOcrV4Available(modelsDir)) {
        opts.push_back({"ppocr_v4", "PP-OCRv4 中英文高精度 (推荐 · 本地 ONNX)"});
    } else {
        opts.push_back({"ppocr_v4", "PP-OCRv4 中英文高精度 (未检测到模型)"});
    }

    QStringList tess = detectInstalledTesseractLangs();
    QSet<QString> set(tess.begin(), tess.end());
    if (set.contains("chi_sim") && set.contains("eng")) {
        opts.push_back({"chi_sim+eng", "Tesseract 备用 (中英混合)"});
    }
    if (set.contains("eng")) {
        opts.push_back({"eng", "Tesseract 备用 (仅英文)"});
    }
    return opts;
}

namespace {

// Group OcrBoxes into visual reading rows and format cleanly (preserving multi-column layout!)
QString formatReadingOrderText(std::vector<OcrBox>& boxes) {
    if (boxes.empty()) return {};

    // Sort initially by vertical center
    std::sort(boxes.begin(), boxes.end(), [](const OcrBox& a, const OcrBox& b) {
        return a.rect.center().y() < b.rect.center().y();
    });

    std::vector<std::vector<OcrBox>> rows;
    for (const auto& box : boxes) {
        bool placed = false;
        for (auto& row : rows) {
            // Check vertical overlap with the row's average vertical span
            int rowTop = row.front().rect.top();
            int rowBot = row.front().rect.bottom();
            for (const auto& rb : row) {
                rowTop = std::min(rowTop, rb.rect.top());
                rowBot = std::max(rowBot, rb.rect.bottom());
            }
            int overlap = std::min(rowBot, box.rect.bottom()) - std::max(rowTop, box.rect.top());
            int minH = std::max(1, std::min(rowBot - rowTop, box.rect.height()));
            if (overlap >= minH * 0.45) {
                row.push_back(box);
                placed = true;
                break;
            }
        }
        if (!placed) {
            rows.push_back({box});
        }
    }

    // Sort rows top-to-bottom, and within each row left-to-right
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        return a.front().rect.center().y() < b.front().rect.center().y();
    });

    boxes.clear();
    QStringList lines;
    for (auto& row : rows) {
        std::sort(row.begin(), row.end(), [](const OcrBox& a, const OcrBox& b) {
            return a.rect.left() < b.rect.left();
        });
        QStringList cols;
        for (const auto& b : row) {
            boxes.push_back(b);
            if (!b.text.trimmed().isEmpty()) {
                cols << b.text.trimmed();
            }
        }
        if (!cols.isEmpty()) {
            lines << cols.join("  ");
        }
    }
    return lines.join('\n');
}

#ifdef FANPIN_USE_ONNXRUNTIME
struct PpOcrSessionCache {
    std::mutex mu;
    QString loadedDir;
    std::unique_ptr<Ort::Env> env;
    std::unique_ptr<Ort::Session> detSession;
    std::unique_ptr<Ort::Session> recSession;
    std::vector<QString> keys;

    bool ensureLoaded(const QString& dir, QString* errOut) {
        std::lock_guard<std::mutex> lock(mu);
        if (detSession && recSession && loadedDir == dir) {
            return true;
        }
        QString detPath = dir + "/ch_PP-OCRv4_det_infer.onnx";
        QString recPath = dir + "/ch_PP-OCRv4_rec_infer.onnx";
        QString dictPath = dir + "/ppocr_keys_v1.txt";
        if (!QFileInfo::exists(detPath) || !QFileInfo::exists(recPath) || !QFileInfo::exists(dictPath)) {
            if (errOut) *errOut = "未找到 PP-OCRv4 模型文件，请运行 build_and_install.sh 下载模型";
            return false;
        }

        try {
            if (!env) {
                env = std::make_unique<Ort::Env>(ORT_LOGGING_LEVEL_WARNING, "FanPin_PPOCRv4");
            }
            Ort::SessionOptions opts;
            opts.SetIntraOpNumThreads(4);
            opts.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_EXTENDED);

            detSession = std::make_unique<Ort::Session>(*env, detPath.toStdString().c_str(), opts);
            recSession = std::make_unique<Ort::Session>(*env, recPath.toStdString().c_str(), opts);

            keys.clear();
            QFile f(dictPath);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                if (errOut) *errOut = "无法读取 ppocr_keys_v1.txt 字典";
                return false;
            }
            QTextStream in(&f);
            while (!in.atEnd()) {
                QString line = in.readLine();
                keys.push_back(line);
            }
            keys.push_back(" "); // Trailing space token in PP-OCRv4
            loadedDir = dir;
            return true;
        } catch (const std::exception& ex) {
            if (errOut) *errOut = QString("加载 PP-OCRv4 ONNX 模型失败: %1").arg(QString::fromUtf8(ex.what()));
            return false;
        }
    }
};

PpOcrSessionCache& ppocrCache() {
    static PpOcrSessionCache cache;
    return cache;
}
#endif

} // namespace

QString normalizeCjkPunctuation(const QString& text) {
    if (text.isEmpty()) return text;

    auto isCjk = [](QChar ch) -> bool {
        const ushort u = ch.unicode();
        return (u >= 0x4E00 && u <= 0x9FFF) ||
               (u >= 0x3400 && u <= 0x4DBF) ||
               (u >= 0x3040 && u <= 0x30FF) ||
               (u >= 0xAC00 && u <= 0xD7AF);
    };
    auto isAsciiAlnum = [](QChar ch) -> bool {
        const ushort u = ch.unicode();
        return (u >= '0' && u <= '9') ||
               (u >= 'A' && u <= 'Z') ||
               (u >= 'a' && u <= 'z');
    };
    auto isUrlOrPathChar = [&](QChar ch) -> bool {
        return isAsciiAlnum(ch) || ch == '/' || ch == '_' || ch == '-' || ch == '.' || ch == ':';
    };

    auto toFull = [](QChar ch) -> QChar {
        switch (ch.unicode()) {
        case ',': return QChar(u'，');
        case '.': return QChar(u'。');
        case ':': return QChar(u'：');
        case ';': return QChar(u'；');
        case '!': return QChar(u'！');
        case '?': return QChar(u'？');
        case '(': return QChar(u'（');
        case ')': return QChar(u'）');
        default: return ch;
        }
    };
    auto toHalf = [](QChar ch) -> QChar {
        switch (ch.unicode()) {
        case 0xFF0C: return QChar(',');
        case 0x3002: return QChar('.');
        case 0xFF1A: return QChar(':');
        case 0xFF1B: return QChar(';');
        case 0xFF01: return QChar('!');
        case 0xFF1F: return QChar('?');
        case 0xFF08: return QChar('(');
        case 0xFF09: return QChar(')');
        default: return ch;
        }
    };

    auto prevNonSpace = [&](int i) -> QChar {
        for (int j = i - 1; j >= 0; --j) {
            if (!text[j].isSpace() || text[j] == '\n') return text[j];
        }
        return QChar();
    };
    auto nextNonSpace = [&](int i) -> QChar {
        for (int j = i + 1; j < text.size(); ++j) {
            if (!text[j].isSpace() || text[j] == '\n') return text[j];
        }
        return QChar();
    };

    // Detect character positions belonging to URLs / paths / filenames
    std::vector<bool> inUrlOrPath(static_cast<size_t>(text.size()), false);
    for (int i = 0; i < text.size();) {
        if (text.mid(i, 7) == "http://" || text.mid(i, 8) == "https://" || text.mid(i, 4) == "www.") {
            int j = i;
            while (j < text.size() && !text[j].isSpace() && !isCjk(text[j])) {
                inUrlOrPath[static_cast<size_t>(j)] = true;
                ++j;
            }
            i = j;
            continue;
        }
        if (text[i] == '/' && i + 1 < text.size() && isUrlOrPathChar(text[i + 1])) {
            int j = i;
            while (j < text.size() && isUrlOrPathChar(text[j])) {
                inUrlOrPath[static_cast<size_t>(j)] = true;
                ++j;
            }
            i = j;
            continue;
        }
        ++i;
    }

    QString out = text;
    for (int i = 0; i < out.size(); ++i) {
        const QChar raw = out[i];
        const QChar half = toHalf(raw);
        if (half != ',' && half != '.' && half != ':' && half != ';' &&
            half != '!' && half != '?' && half != '(' && half != ')') {
            continue;
        }
        if (inUrlOrPath[static_cast<size_t>(i)]) {
            out[i] = half;
            continue;
        }
        const QChar prev = (i > 0) ? out[i - 1] : QChar();
        const QChar next = (i + 1 < out.size()) ? out[i + 1] : QChar();
        // Keep '.' and ':' half-width inside numbers / timestamps (e.g. 3.14, 12:30:45)
        if ((half == '.' || half == ':') && prev.isDigit() && next.isDigit()) {
            out[i] = half;
            continue;
        }
        // Keep '.' half-width inside filenames / domains (e.g. fanpin.log, foo.cpp)
        if (half == '.' && isAsciiAlnum(prev) && isAsciiAlnum(next)) {
            out[i] = half;
            continue;
        }
        const QChar pns = prevNonSpace(i);
        const QChar nns = nextNonSpace(i);
        const bool adjCjk = isCjk(pns) || isCjk(nns);
        const bool betweenAscii = isAsciiAlnum(prev) && isAsciiAlnum(next);
        if (adjCjk && !betweenAscii) {
            out[i] = toFull(half);
        } else if (betweenAscii) {
            out[i] = half;
        }
    }
    return out;
}

std::vector<OcrBox> parseTesseractTsv(const QString& tsvText) {
    struct WordRow {
        int x, y, w, h;
        QString text;
        double conf;
    };
    std::map<std::tuple<int, int, int>, std::vector<WordRow>> grouped;

    const QStringList lines = tsvText.split('\n', Qt::SkipEmptyParts);
    for (int i = 1; i < lines.size(); ++i) {
        const QStringList cols = lines[i].split('\t');
        if (cols.size() < 12) continue;
        QString txt = cols[11].trimmed();
        if (txt.isEmpty()) continue;

        bool ok1 = false, ok2 = false, ok3 = false;
        int blk = cols[2].toInt(&ok1);
        int par = cols[3].toInt(&ok2);
        int ln = cols[4].toInt(&ok3);
        if (!ok1 || !ok2 || !ok3) continue;

        int left = cols[6].toInt();
        int top = cols[7].toInt();
        int width = cols[8].toInt();
        int height = cols[9].toInt();
        double rawConf = cols[10].toDouble();
        double conf = (rawConf >= 0.0) ? (rawConf / 100.0) : 0.5;
        grouped[{blk, par, ln}].push_back({left, top, width, height, txt, conf});
    }

    auto isCjk = [](QChar ch) -> bool {
        ushort u = ch.unicode();
        return (u >= 0x4E00 && u <= 0x9FFF) || (u >= 0x3400 && u <= 0x4DBF) ||
               (u >= 0x3000 && u <= 0x303F) || (u >= 0xFF00 && u <= 0xFFEF);
    };

    std::vector<OcrBox> out;
    for (const auto& [key, words] : grouped) {
        int x1 = words[0].x, y1 = words[0].y;
        int x2 = words[0].x + words[0].w, y2 = words[0].y + words[0].h;
        QString joined;
        double confSum = 0.0;
        for (const auto& w : words) {
            x1 = std::min(x1, w.x);
            y1 = std::min(y1, w.y);
            x2 = std::max(x2, w.x + w.w);
            y2 = std::max(y2, w.y + w.h);
            if (!joined.isEmpty() && !w.text.isEmpty()) {
                if (!(isCjk(joined.back()) && isCjk(w.text.front()))) joined += ' ';
            }
            joined += w.text;
            confSum += w.conf;
        }
        out.push_back(OcrBox{
            joined,
            QRect(x1, y1, std::max(1, x2 - x1), std::max(1, y2 - y1)),
            confSum / words.size(),
        });
    }
    return out;
}

OfflineOcrEngine::OfflineOcrEngine(const QString& engineOrLang, const QString& customModelsDir)
    : engineOrLang_(engineOrLang.trimmed().isEmpty() ? "ppocr_v4" : engineOrLang.trimmed()),
      modelsDir_(customModelsDir.isEmpty() ? defaultModelsDir() : customModelsDir) {}

void OfflineOcrEngine::setLanguages(const QString& engineOrLang) {
    engineOrLang_ = engineOrLang.trimmed().isEmpty() ? "ppocr_v4" : engineOrLang.trimmed();
}

void OfflineOcrEngine::setModelsDir(const QString& dir) {
    modelsDir_ = dir.isEmpty() ? defaultModelsDir() : dir;
}

OcrResult OfflineOcrEngine::recognize(const QImage& image) const {
    if (image.isNull()) {
        OcrResult r;
        r.error = "输入图像为空";
        return r;
    }

    // Prefer native PP-OCRv4 ONNX unless user explicitly picked a Tesseract pack
    bool wantPpOcr = (engineOrLang_ == "ppocr_v4" || engineOrLang_ == "auto");
    if (wantPpOcr && isPpOcrV4Available(modelsDir_)) {
        return recognizePpOcrV4(image);
    }
    if (wantPpOcr && !isPpOcrV4Available(modelsDir_)) {
        // Fallback to Tesseract if PP-OCRv4 models aren't present
        auto fallback = recognizeTesseract(image);
        if (!fallback.error.isEmpty()) {
            fallback.error = "未找到 PP-OCRv4 模型，且系统 Tesseract 不可用: " + fallback.error;
        }
        return fallback;
    }
    return recognizeTesseract(image);
}

OcrResult OfflineOcrEngine::recognizePpOcrV4(const QImage& image) const {
    OcrResult res;
    QElapsedTimer timer;
    timer.start();

#ifndef FANPIN_USE_ONNXRUNTIME
    Q_UNUSED(image);
    res.error = "当前二进制未编译 ONNX Runtime 支持";
    return res;
#else
    auto& cache = ppocrCache();
    QString loadErr;
    if (!cache.ensureLoaded(modelsDir_, &loadErr)) {
        res.error = loadErr;
        return res;
    }

    QImage rgb = image.convertToFormat(QImage::Format_RGB888);
    int origW = rgb.width();
    int origH = rgb.height();

    // Pad small images slightly so edge text is cleanly detected
    constexpr int pad = 16;
    QImage padded(origW + pad * 2, origH + pad * 2, QImage::Format_RGB888);
    padded.fill(rgb.pixelColor(0, 0));
    {
        QPainter p(&padded);
        p.drawImage(pad, pad, rgb);
    }
    int pW = padded.width();
    int pH = padded.height();

    // 1. DBNet Detection resize (max side <= 2560, multiples of 32)
    double ratio = 1.0;
    int maxSide = std::max(pW, pH);
    if (maxSide > 2560) {
        ratio = 2560.0 / static_cast<double>(maxSide);
    }
    int detW = std::max(32, static_cast<int>(std::lround(pW * ratio / 32.0)) * 32);
    int detH = std::max(32, static_cast<int>(std::lround(pH * ratio / 32.0)) * 32);
    QImage detImg = padded.scaled(detW, detH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

    // Prepare CHW float32 tensor (BGR order, ImageNet mean/std used by PaddleOCR DBNet)
    constexpr float mean[3] = {0.485f, 0.456f, 0.406f};
    constexpr float invStd[3] = {1.0f / 0.229f, 1.0f / 0.224f, 1.0f / 0.225f};
    std::vector<float> detInput(3 * detH * detW);
    const int plane = detH * detW;
    for (int y = 0; y < detH; ++y) {
        const uchar* row = detImg.constScanLine(y);
        for (int x = 0; x < detW; ++x) {
            float r = row[x * 3 + 0] / 255.0f;
            float g = row[x * 3 + 1] / 255.0f;
            float b = row[x * 3 + 2] / 255.0f;
            int idx = y * detW + x;
            detInput[0 * plane + idx] = (b - mean[0]) * invStd[0];
            detInput[1 * plane + idx] = (g - mean[1]) * invStd[1];
            detInput[2 * plane + idx] = (r - mean[2]) * invStd[2];
        }
    }

    try {
        std::lock_guard<std::mutex> lock(cache.mu);
        Ort::MemoryInfo memInfo = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        Ort::AllocatorWithDefaultOptions alloc;

        auto detInName = cache.detSession->GetInputNameAllocated(0, alloc);
        auto detOutName = cache.detSession->GetOutputNameAllocated(0, alloc);
        const char* detInNames[] = {detInName.get()};
        const char* detOutNames[] = {detOutName.get()};

        int64_t detShape[4] = {1, 3, detH, detW};
        Ort::Value detTensor = Ort::Value::CreateTensor<float>(memInfo, detInput.data(), detInput.size(), detShape, 4);
        auto detOutputs = cache.detSession->Run(Ort::RunOptions{nullptr}, detInNames, &detTensor, 1, detOutNames, 1);

        const float* probMap = detOutputs[0].GetTensorData<float>();

        // 2. Connected components BFS on probMap > 0.30 to extract text boxes
        constexpr float kThresh = 0.30f;
        std::vector<uint8_t> visited(detH * detW, 0);
        std::vector<QRect> rawBoxes;

        const double scaleX = static_cast<double>(pW) / detW;
        const double scaleY = static_cast<double>(pH) / detH;

        for (int y = 0; y < detH; ++y) {
            for (int x = 0; x < detW; ++x) {
                int startIdx = y * detW + x;
                if (visited[startIdx] || probMap[startIdx] <= kThresh) continue;

                int minX = x, maxX = x, minY = y, maxY = y;
                double sumProb = 0.0;
                int count = 0;
                std::queue<std::pair<int, int>> q;
                q.push({x, y});
                visited[startIdx] = 1;

                while (!q.empty()) {
                    auto [cx, cy] = q.front();
                    q.pop();
                    minX = std::min(minX, cx);
                    maxX = std::max(maxX, cx);
                    minY = std::min(minY, cy);
                    maxY = std::max(maxY, cy);
                    sumProb += probMap[cy * detW + cx];
                    ++count;

                    static const int dx[4] = {-1, 1, 0, 0};
                    static const int dy[4] = {0, 0, -1, 1};
                    for (int d = 0; d < 4; ++d) {
                        int nx = cx + dx[d], ny = cy + dy[d];
                        if (nx >= 0 && nx < detW && ny >= 0 && ny < detH) {
                            int nIdx = ny * detW + nx;
                            if (!visited[nIdx] && probMap[nIdx] > kThresh) {
                                visited[nIdx] = 1;
                                q.push({nx, ny});
                            }
                        }
                    }
                }

                int bw = maxX - minX + 1;
                int bh = maxY - minY + 1;
                double meanProb = sumProb / std::max(1, count);
                if (count < 8 || bw < 4 || bh < 4 || meanProb < 0.45) continue;

                // Official PaddleOCR DBNet unclip expansion: d = unclip_ratio * area / perimeter
                // Using unclip_ratio=1.6 preserves top/bottom CJK strokes (e.g. '自' vs '目').
                constexpr double kUnclipRatio = 1.6;
                const double area = static_cast<double>(bw) * static_cast<double>(bh);
                const double perim = 2.0 * (static_cast<double>(bw) + static_cast<double>(bh));
                const double unclipDist = std::max(2.0, (area * kUnclipRatio) / std::max(1.0, perim));
                const double expY = unclipDist;
                const double expX = unclipDist;

                int ox1 = std::clamp(static_cast<int>(std::floor((minX - expX) * scaleX)), 0, pW - 1);
                int oy1 = std::clamp(static_cast<int>(std::floor((minY - expY) * scaleY)), 0, pH - 1);
                int ox2 = std::clamp(static_cast<int>(std::ceil((maxX + 1 + expX) * scaleX)), 0, pW);
                int oy2 = std::clamp(static_cast<int>(std::ceil((maxY + 1 + expY) * scaleY)), 0, pH);

                if (ox2 - ox1 >= 6 && oy2 - oy1 >= 6) {
                    rawBoxes.emplace_back(ox1, oy1, ox2 - ox1, oy2 - oy1);
                }
            }
        }

        // 3. SVTR-LCNet Recognition for each detected text crop
        auto recInName = cache.recSession->GetInputNameAllocated(0, alloc);
        auto recOutName = cache.recSession->GetOutputNameAllocated(0, alloc);
        const char* recInNames[] = {recInName.get()};
        const char* recOutNames[] = {recOutName.get()};

        constexpr int recH = 48;
        for (const QRect& box : rawBoxes) {
            QImage crop = padded.copy(box);
            int recW = std::clamp(static_cast<int>(std::lround(crop.width() * (static_cast<double>(recH) / crop.height()))),
                                  16, 1600);
            QImage recImg = crop.scaled(recW, recH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);

            std::vector<float> recInput(3 * recH * recW);
            const int rPlane = recH * recW;
            for (int y = 0; y < recH; ++y) {
                const uchar* row = recImg.constScanLine(y);
                for (int x = 0; x < recW; ++x) {
                    float r = (row[x * 3 + 0] / 255.0f - 0.5f) / 0.5f;
                    float g = (row[x * 3 + 1] / 255.0f - 0.5f) / 0.5f;
                    float b = (row[x * 3 + 2] / 255.0f - 0.5f) / 0.5f;
                    int idx = y * recW + x;
                    recInput[0 * rPlane + idx] = b;
                    recInput[1 * rPlane + idx] = g;
                    recInput[2 * rPlane + idx] = r;
                }
            }

            int64_t recShape[4] = {1, 3, recH, recW};
            Ort::Value recTensor = Ort::Value::CreateTensor<float>(memInfo, recInput.data(), recInput.size(), recShape, 4);
            auto recOutputs = cache.recSession->Run(Ort::RunOptions{nullptr}, recInNames, &recTensor, 1, recOutNames, 1);

            auto outInfo = recOutputs[0].GetTensorTypeAndShapeInfo();
            auto outShape = outInfo.GetShape(); // [1, T, V]
            if (outShape.size() != 3) continue;
            int64_t T = outShape[1];
            int64_t V = outShape[2];
            const float* logits = recOutputs[0].GetTensorData<float>();

            QString decoded;
            double confSum = 0.0;
            int charCount = 0;
            int64_t prevIdx = 0;

            for (int64_t t = 0; t < T; ++t) {
                const float* step = logits + t * V;
                int64_t bestIdx = 0;
                float bestVal = step[0];
                for (int64_t v = 1; v < V; ++v) {
                    if (step[v] > bestVal) {
                        bestVal = step[v];
                        bestIdx = v;
                    }
                }
                if (bestIdx > 0 && bestIdx != prevIdx) {
                    size_t dictIdx = static_cast<size_t>(bestIdx - 1);
                    if (dictIdx < cache.keys.size()) {
                        decoded += cache.keys[dictIdx];
                        confSum += static_cast<double>(bestVal);
                        ++charCount;
                    }
                }
                prevIdx = bestIdx;
            }

            QString clean = normalizeCjkPunctuation(decoded.trimmed());
            double avgConf = charCount > 0 ? (confSum / charCount) : 0.0;
            if (!clean.isEmpty() && avgConf >= 0.45) {
                QRect origRect(std::max(0, box.x() - pad),
                               std::max(0, box.y() - pad),
                               std::min(origW, box.width()),
                               std::min(origH, box.height()));
                res.boxes.push_back(OcrBox{clean, origRect, avgConf});
            }
        }

        res.fullText = normalizeCjkPunctuation(formatReadingOrderText(res.boxes));
        res.backend = "PP-OCRv4 (ONNX 本地)";
    } catch (const std::exception& ex) {
        res.error = QString("PP-OCRv4 推理失败: %1").arg(QString::fromUtf8(ex.what()));
    }

    res.elapsedMs = static_cast<int>(timer.elapsed());
    return res;
#endif
}

OcrResult OfflineOcrEngine::recognizeTesseract(const QImage& image) const {
    OcrResult res;
    QElapsedTimer timer;
    timer.start();

    QString tessBin = QStandardPaths::findExecutable("tesseract");
    if (tessBin.isEmpty()) {
        res.error = "未找到 tesseract";
        return res;
    }

    QTemporaryFile tmpFile;
    tmpFile.setFileTemplate(QDir::tempPath() + "/fanpin_ocr_XXXXXX.png");
    if (!tmpFile.open() || !image.save(&tmpFile, "PNG")) {
        res.error = "写入临时图像失败";
        return res;
    }
    QString imgPath = tmpFile.fileName();
    tmpFile.close();

    QString lang = (engineOrLang_ == "ppocr_v4" || engineOrLang_ == "auto") ? "chi_sim+eng" : engineOrLang_;
    QProcess proc;
    proc.start(tessBin, {imgPath, "stdout", "-l", lang, "--oem", "3", "--psm", "3", "tsv"});
    if (!proc.waitForFinished(30000) || proc.exitCode() != 0) {
        res.error = QString::fromUtf8(proc.readAllStandardError());
    } else {
        res.boxes = parseTesseractTsv(QString::fromUtf8(proc.readAllStandardOutput()));
        res.fullText = formatReadingOrderText(res.boxes);
        res.backend = "tesseract (" + lang + ")";
    }
    res.elapsedMs = static_cast<int>(timer.elapsed());
    return res;
}

} // namespace fanpin
