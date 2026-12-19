#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

namespace pixpinx {

double computeBackoffWithJitter(int attempt, double baseDelaySec = 0.15, double maxDelaySec = 4.0, double jitterRatio = 0.5);

template <typename Fn>
auto retryWithJitter(Fn&& fn, int maxAttempts = 3, double baseDelaySec = 0.15, double maxDelaySec = 4.0)
    -> decltype(fn()) {
    int attempts = std::max(1, maxAttempts);
    for (int i = 0; i < attempts; ++i) {
        try {
            return fn();
        } catch (...) {
            if (i >= attempts - 1) {
                throw;
            }
            double delay = computeBackoffWithJitter(i, baseDelaySec, maxDelaySec);
            std::this_thread::sleep_for(std::chrono::duration<double>(delay));
        }
    }
    return fn();
}

class Debouncer {
public:
    explicit Debouncer(double intervalSec = 0.25, double jitterSec = 0.03);
    bool allow(const std::string& key = "default");
    void reset(const std::string& key = "");

private:
    double intervalSec_;
    double jitterSec_;
    std::mutex mu_;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> lastTs_;
    std::mt19937 rng_;
};

class IdempotentGate {
public:
    bool acquire();
    void release();
    bool isActive() const;

private:
    std::atomic<bool> active_{false};
};

class ResourceGuard {
public:
    void registerCleanup(const std::string& name, std::function<void()> cb);
    void unregisterCleanup(const std::string& name);
    void cleanupAll();

    static ResourceGuard& global();
    static void installSignalHandlers();

private:
    std::mutex mu_;
    std::vector<std::pair<std::string, std::function<void()>>> callbacks_;
    bool cleaned_{false};
};

} // namespace pixpinx
