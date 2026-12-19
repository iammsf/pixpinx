#pragma once

#include <QMap>
#include <QObject>
#include <QString>
#include <atomic>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "core/reliability.h"

namespace pixpinx {

struct ParsedHotkey {
    unsigned int modifiers = 0;
    QString keySymName;
};

std::optional<ParsedHotkey> parseHotkeyString(const QString& shortcut);

class X11GlobalHotkeyManager : public QObject {
    Q_OBJECT
public:
    explicit X11GlobalHotkeyManager(QObject* parent = nullptr);
    ~X11GlobalHotkeyManager() override;

    void setBindings(const QMap<QString, QString>& actionToShortcut);
    void setSuspended(bool suspended);
    void start();
    void stop();

signals:
    void hotkeyTriggered(const QString& action);

private:
    void runLoop();

    std::mutex mu_;
    QMap<QString, QString> bindings_;
    Debouncer debouncer_{0.25, 0.04};
    std::atomic<bool> stopFlag_{false};
    std::atomic<bool> reloadFlag_{false};
    std::atomic<bool> suspended_{false};
    std::thread worker_;
};

} // namespace pixpinx
