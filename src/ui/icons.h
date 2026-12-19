#pragma once

#include <QIcon>
#include <QPixmap>
#include <QString>

namespace pixpinx {

QPixmap renderVectorIcon(const QString& name, const QString& colorHex = "#F1F4F9", int size = 20, double dpr = 2.0);
QIcon makeVectorIcon(const QString& name, const QString& colorHex = "#F1F4F9", int size = 20);

} // namespace pixpinx
