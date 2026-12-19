#include "core/reliability.h"

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdlib>
#include <iostream>

namespace pixpinx {

double computeBackoffWithJitter(int attempt, double baseDelaySec, double maxDelaySec, double jitterRatio) {
    thread_local std::mt19937 rng(std::random_device{}());
    double expDelay = std::min(maxDelaySec, baseDelaySec * std::pow(2.0, std::max(0, attempt)));
    std::uniform_real_distribution<double> dist(0.0, expDelay * std::max(0.0, jitterRatio));
    double val = expDelay * (1.0 - jitterRatio * 0.5) + dist(rng);
    return std::clamp(val, 0.0, maxDelaySec);
}

Debouncer::Debouncer(double intervalSec, double jitterSec)
    : intervalSec_(std::max(0.0, intervalSec)),
      jitterSec_(std::max(0.0, jitterSec)),
      rng_(std::random_device{}()) {}

bool Debouncer::allow(const std::string& key) {
    auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(mu_);
    double threshold = intervalSec_;
    if (jitterSec_ > 0.0) {
        std::uniform_real_distribution<double> dist(0.0, jitterSec_);
        threshold += dist(rng_);
    }
    auto it = lastTs_.find(key);
    if (it != lastTs_.end()) {
        double elapsed = std::chrono::duration<double>(now - it->second).count();
        if (elapsed < threshold) {
            return false;
        }
    }
    lastTs_[key] = now;
    return true;
}

void Debouncer::reset(const std::string& key) {
    std::lock_guard<std::mutex> lock(mu_);
    if (key.empty()) {
        lastTs_.clear();
    } else {
        lastTs_.erase(key);
    }
}

bool IdempotentGate::acquire() {
    bool expected = false;
    return active_.compare_exchange_strong(expected, true, std::memory_order_acq_rel);
}

void IdempotentGate::release() {
    active_.store(false, std::memory_order_release);
}

bool IdempotentGate::isActive() const {
    return active_.load(std::memory_order_acquire);
}

void ResourceGuard::registerCleanup(const std::string& name, std::function<void()> cb) {
    std::lock_guard<std::mutex> lock(mu_);
    callbacks_.erase(
        std::remove_if(callbacks_.begin(), callbacks_.end(),
                       [&](const auto& kv) { return kv.first == name; }),
        callbacks_.end());
    callbacks_.emplace_back(name, std::move(cb));
    cleaned_ = false;
}

void ResourceGuard::unregisterCleanup(const std::string& name) {
    std::lock_guard<std::mutex> lock(mu_);
    callbacks_.erase(
        std::remove_if(callbacks_.begin(), callbacks_.end(),
                       [&](const auto& kv) { return kv.first == name; }),
        callbacks_.end());
}

void ResourceGuard::cleanupAll() {
    std::vector<std::pair<std::string, std::function<void()>>> toRun;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (cleaned_) {
            return;
        }
        cleaned_ = true;
        toRun.swap(callbacks_);
    }
    for (auto it = toRun.rbegin(); it != toRun.rend(); ++it) {
        try {
            if (it->second) {
                it->second();
            }
        } catch (const std::exception& ex) {
            std::cerr << "[PixPinX] ResourceGuard error (" << it->first << "): " << ex.what() << "\n";
        } catch (...) {
        }
    }
}

ResourceGuard& ResourceGuard::global() {
    static ResourceGuard instance;
    return instance;
}

namespace {
std::atomic<bool> gSignalsInstalled{false};

void handleTerminationSignal(int) {
    ResourceGuard::global().cleanupAll();
    std::_Exit(0);
}
} // namespace

void ResourceGuard::installSignalHandlers() {
    bool expected = false;
    if (!gSignalsInstalled.compare_exchange_strong(expected, true)) {
        return;
    }
    std::atexit([]() { ResourceGuard::global().cleanupAll(); });
    std::signal(SIGINT, handleTerminationSignal);
    std::signal(SIGTERM, handleTerminationSignal);
}

} // namespace pixpinx
