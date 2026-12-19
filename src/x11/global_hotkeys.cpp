#include "x11/global_hotkeys.h"

#include <QStringList>
#include <chrono>
#include <sys/select.h>

#include <X11/Xlib.h>
#include <X11/keysym.h>
#undef Bool
#undef None
#undef Status

namespace pixpinx {

namespace {
int ignoreGrabError(Display*, XErrorEvent*) {
    return 0;
}
} // namespace

std::optional<ParsedHotkey> parseHotkeyString(const QString& shortcut) {
    QString trimmed = shortcut.trimmed();
    if (trimmed.isEmpty()) return std::nullopt;
    QStringList parts = trimmed.split('+', Qt::SkipEmptyParts);
    if (parts.isEmpty()) return std::nullopt;

    ParsedHotkey out;
    for (int i = 0; i < parts.size() - 1; ++i) {
        QString low = parts[i].trimmed().toLower();
        if (low == "ctrl" || low == "control") {
            out.modifiers |= ControlMask;
        } else if (low == "shift") {
            out.modifiers |= ShiftMask;
        } else if (low == "alt") {
            out.modifiers |= Mod1Mask;
        } else if (low == "super" || low == "meta" || low == "win") {
            out.modifiers |= Mod4Mask;
        } else {
            return std::nullopt;
        }
    }

    QString key = parts.last().trimmed();
    if (key.size() == 1) {
        key = key.toLower();
    } else if (key.size() >= 2 && (key[0] == 'f' || key[0] == 'F') && key.mid(1).toInt() > 0) {
        key = "F" + key.mid(1);
    } else if (key.compare("esc", Qt::CaseInsensitive) == 0 || key.compare("escape", Qt::CaseInsensitive) == 0) {
        key = "Escape";
    } else if (key.compare("space", Qt::CaseInsensitive) == 0) {
        key = "space";
    } else if (key.compare("print", Qt::CaseInsensitive) == 0 || key.compare("prtsc", Qt::CaseInsensitive) == 0) {
        key = "Print";
    }
    out.keySymName = key;
    return out;
}

X11GlobalHotkeyManager::X11GlobalHotkeyManager(QObject* parent) : QObject(parent) {}

X11GlobalHotkeyManager::~X11GlobalHotkeyManager() {
    stop();
}

void X11GlobalHotkeyManager::setBindings(const QMap<QString, QString>& actionToShortcut) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        bindings_ = actionToShortcut;
    }
    reloadFlag_.store(true, std::memory_order_release);
}

void X11GlobalHotkeyManager::setSuspended(bool suspended) {
    suspended_.store(suspended, std::memory_order_release);
    reloadFlag_.store(true, std::memory_order_release);
}

void X11GlobalHotkeyManager::start() {
    if (worker_.joinable()) {
        return;
    }
    stopFlag_.store(false, std::memory_order_release);
    reloadFlag_.store(false, std::memory_order_release);
    worker_ = std::thread(&X11GlobalHotkeyManager::runLoop, this);
}

void X11GlobalHotkeyManager::stop() {
    stopFlag_.store(true, std::memory_order_release);
    reloadFlag_.store(true, std::memory_order_release);
    if (worker_.joinable()) {
        worker_.join();
    }
}

void X11GlobalHotkeyManager::runLoop() {
    int attempt = 0;
    const unsigned int ignoredMasks[4] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};

    while (!stopFlag_.load(std::memory_order_acquire)) {
        if (suspended_.load(std::memory_order_acquire)) {
            reloadFlag_.store(false, std::memory_order_release);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        Display* dpy = XOpenDisplay(nullptr);
        if (!dpy) {
            double delay = computeBackoffWithJitter(attempt++, 0.5, 8.0);
            std::this_thread::sleep_for(std::chrono::duration<double>(delay));
            continue;
        }

        auto prevHandler = XSetErrorHandler(ignoreGrabError);
        Window root = DefaultRootWindow(dpy);
        XSelectInput(dpy, root, KeyPressMask);

        QMap<QString, QString> current;
        {
            std::lock_guard<std::mutex> lock(mu_);
            current = bindings_;
        }
        reloadFlag_.store(false, std::memory_order_release);

        struct GrabEntry {
            int keycode;
            unsigned int mask;
        };
        std::vector<GrabEntry> grabbed;
        struct LookupEntry {
            int keycode;
            unsigned int cleanMask;
            QString action;
        };
        std::vector<LookupEntry> lookup;

        for (auto it = current.constBegin(); it != current.constEnd(); ++it) {
            auto parsed = parseHotkeyString(it.value());
            if (!parsed.has_value()) continue;
            KeySym ks = XStringToKeysym(parsed->keySymName.toUtf8().constData());
            if (ks == NoSymbol) {
                ks = XStringToKeysym(parsed->keySymName.toUpper().toUtf8().constData());
            }
            if (ks == NoSymbol) continue;
            int kc = XKeysymToKeycode(dpy, ks);
            if (kc == 0) continue;

            for (unsigned int extra : ignoredMasks) {
                unsigned int mask = parsed->modifiers | extra;
                XGrabKey(dpy, kc, mask, root, True, GrabModeAsync, GrabModeAsync);
                grabbed.push_back({kc, mask});
            }
            lookup.push_back({kc, parsed->modifiers, it.key()});
        }
        XSync(dpy, False);
        attempt = 0;

        int xfd = ConnectionNumber(dpy);
        while (!stopFlag_.load(std::memory_order_acquire) && !reloadFlag_.load(std::memory_order_acquire)) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(xfd, &fds);
            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 150000;
            int ready = select(xfd + 1, &fds, nullptr, nullptr, &tv);
            if (ready <= 0) continue;

            while (XPending(dpy) > 0) {
                XEvent ev{};
                XNextEvent(dpy, &ev);
                if (ev.type == KeyPress) {
                    unsigned int cleanState = ev.xkey.state & ~(LockMask | Mod2Mask);
                    for (const auto& entry : lookup) {
                        if (entry.keycode == static_cast<int>(ev.xkey.keycode) && entry.cleanMask == cleanState) {
                            if (debouncer_.allow(entry.action.toStdString())) {
                                emit hotkeyTriggered(entry.action);
                            }
                            break;
                        }
                    }
                }
            }
        }

        for (const auto& g : grabbed) {
            XUngrabKey(dpy, g.keycode, g.mask, root);
        }
        XSync(dpy, False);
        XSetErrorHandler(prevHandler);
        XCloseDisplay(dpy);
    }
}

} // namespace pixpinx
