#pragma once

#include <QFrame>
#include <QMap>
#include <QPushButton>
#include <QString>
#include <QStringList>

#include "ui/components.h"
#include "ui/theme.h"

namespace pixpinx {

inline const QStringList kAnnotationColors = {
    "#EF4444", "#F59E0B", "#22C55E", "#3B82F6", "#A855F7", "#FFFFFF", "#181A20"
};

class CaptureToolbar : public QFrame {
    Q_OBJECT
public:
    explicit CaptureToolbar(const ThemeTokens& theme, QWidget* parent = nullptr);
    void selectTool(const QString& toolKey);
    void setQrCount(int count);

signals:
    void toolSelected(const QString& toolKey);
    void undoClicked();
    void redoClicked();
    void longCaptureClicked();
    void recordClicked();
    void ocrClicked();
    void qrClicked();
    void pinClicked();
    void saveClicked();
    void closeClicked();
    void copyClicked();

private:
    QFrame* makeSep();

    ThemeTokens theme_;
    QMap<QString, IconToolButton*> toolButtons_;
    IconToolButton* btnQr_ = nullptr;
};

class AnnotationSubBar : public QFrame {
    Q_OBJECT
public:
    explicit AnnotationSubBar(const ThemeTokens& theme, QWidget* parent = nullptr);

signals:
    void colorChanged(const QString& hexColor);
    void strokeChanged(int width);

private:
    void refreshStyles();

    ThemeTokens theme_;
    QString activeColor_ = "#EF4444";
    int activeStroke_ = 3;
    QMap<QString, QPushButton*> colorBtns_;
    QMap<int, QPushButton*> strokeBtns_;
};

} // namespace pixpinx
