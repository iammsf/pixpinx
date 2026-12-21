#include "x11/global_hotkeys.h"
#include "core/platform.h"

#include <QStringList>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/select.h>

#include <X11/Xlib.h>
#include <X11/keysym.h>
#undef Bool
#undef None
#undef Status

namespace fanpin {

namespace {
thread_local int g_lastGrabErrorCode = 0;

int recordGrabError(Display*, XErrorEvent* ev) {
    if (ev) {
        g_lastGrabErrorCode = ev->error_code;
    }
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
    bool prev = suspended_.exchange(suspended, std::memory_order_acq_rel);
    if (prev != suspended) {
        std::fprintf(stderr, "[hotkeys] %s global hotkeys\n", suspended ? "Suspended" : "Resumed");
        std::fflush(stderr);
        reloadFlag_.store(true, std::memory_order_release);
    }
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
    if (isWaylandRuntime()) {
        std::fprintf(stderr,
                     "[hotkeys] Wayland session detected: X11 XGrabKey is disabled. "
                     "Bind compositor shortcuts to `fanpin --capture`, `--pin`, `--ocr`, `--record`, `--long-capture`.\n");
        std::fflush(stderr);
        return;
    }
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
            std::fprintf(stderr, "[hotkeys] XOpenDisplay failed, retrying in %.2fs\n", delay);
            std::fflush(stderr);
            std::this_thread::sleep_for(std::chrono::duration<double>(delay));
            continue;
        }

        auto prevHandler = XSetErrorHandler(recordGrabError);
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
            QByteArray actionUtf8 = it.key().toUtf8();
            QByteArray shortcutUtf8 = it.value().toUtf8();
            auto parsed = parseHotkeyString(it.value());
            if (!parsed.has_value()) {
                std::fprintf(stderr, "[hotkeys] Failed to parse shortcut '%s' for action '%s'\n",
                             shortcutUtf8.constData(), actionUtf8.constData());
                std::fflush(stderr);
                continue;
            }
            KeySym ks = XStringToKeysym(parsed->keySymName.toUtf8().constData());
            if (ks == NoSymbol) {
                ks = XStringToKeysym(parsed->keySymName.toUpper().toUtf8().constData());
            }
            if (ks == NoSymbol) {
                std::fprintf(stderr, "[hotkeys] Unknown keysym '%s' for shortcut '%s' (%s)\n",
                             parsed->keySymName.toUtf8().constData(), shortcutUtf8.constData(), actionUtf8.constData());
                std::fflush(stderr);
                continue;
            }
            int kc = XKeysymToKeycode(dpy, ks);
            if (kc == 0) {
                std::fprintf(stderr, "[hotkeys] No keycode mapped for shortcut '%s' (%s)\n",
                             shortcutUtf8.constData(), actionUtf8.constData());
                std::fflush(stderr);
                continue;
            }

            bool anyOk = false;
            for (unsigned int extra : ignoredMasks) {
                unsigned int mask = parsed->modifiers | extra;
                g_lastGrabErrorCode = 0;
                XGrabKey(dpy, kc, mask, root, True, GrabModeAsync, GrabModeAsync);
                XSync(dpy, False);
                if (g_lastGrabErrorCode != 0) {
                    const char* reason = (g_lastGrabErrorCode == BadAccess)
                                             ? "BadAccess (already grabbed by another client)"
                                             : "X11 error";
                    std::fprintf(stderr,
                                 "[hotkeys] XGrabKey failed for '%s' (%s) keycode=%d mask=0x%x: %s (code=%d)\n",
                                 shortcutUtf8.constData(), actionUtf8.constData(), kc, mask, reason,
                                 g_lastGrabErrorCode);
                    std::fflush(stderr);
                } else {
                    anyOk = true;
                    grabbed.push_back({kc, mask});
                }
            }
            if (anyOk) {
                lookup.push_back({kc, parsed->modifiers, it.key()});
            }
        }
        std::fprintf(stderr, "[hotkeys] Registered %zu/%d global hotkeys\n",
                     lookup.size(), static_cast<int>(current.size()));
        std::fflush(stderr);
        attempt = 0;

        int xfd = ConnectionNumber(dpy);
        bool needsRegrab = false;
        while (!stopFlag_.load(std::memory_order_acquire) &&
               !reloadFlag_.load(std::memory_order_acquire) &&
               !needsRegrab) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(xfd, &fds);
            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 150000;
            int ready = select(xfd + 1, &fds, nullptr, nullptr, &tv);
            if (ready == 0) continue;
            if (ready < 0) {
                if (errno == EINTR) continue;
                std::fprintf(stderr, "[hotkeys] select() error on X11 fd (%d: %s), reconnecting\n",
                             errno, std::strerror(errno));
                std::fflush(stderr);
                break;
            }

            while (XPending(dpy) > 0) {
                XEvent ev{};
                XNextEvent(dpy, &ev);
                if (ev.type == MappingNotify) {
                    XRefreshKeyboardMapping(&ev.xmapping);
                    if (ev.xmapping.request == MappingKeyboard ||
                        ev.xmapping.request == MappingModifier) {
                        std::fprintf(stderr, "[hotkeys] MappingNotify (request=%d), re-grabbing hotkeys\n",
                                     ev.xmapping.request);
                        std::fflush(stderr);
                        needsRegrab = true;
                        break;
                    }
                } else if (ev.type == KeyPress) {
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

} // namespace fanpin
