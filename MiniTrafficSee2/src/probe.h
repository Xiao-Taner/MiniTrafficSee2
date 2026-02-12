#pragma once

#include <string>
#include <vector>
#include <deque>
#include <mutex>
#include <atomic>
#include <thread>
#include <chrono>
#include "config.h"

struct ProbeResult {
    int rtt_ms = -1;
    double loss_percent = 0.0;
    std::wstring status;
};

class ProbeManager {
public:
    ProbeManager();
    ~ProbeManager();

    void Start(const AppConfig& cfg);
    void Stop();

    std::vector<ProbeTarget> GetTargets() const;
    ProbeResult GetResult(size_t i) const;

private:
    void ThreadMain();
    void ProbeOne(size_t i, const ProbeTarget& t);
    int ProbeIcmp(const ProbeTarget& t);
    int ProbeTcp(const ProbeTarget& t);
    int ProbeHttps(const ProbeTarget& t);

    mutable std::mutex mu_;
    std::wstring proxy_;  // 非空时 HTTPS 探测走此代理
    std::vector<ProbeTarget> targets_;
    std::vector<ProbeResult> results_;
    std::vector<std::deque<int>> samples_;
    int loss_window_samples_ = 20;
    std::vector<std::chrono::steady_clock::time_point> next_due_;
    std::atomic<bool> stop_{false};
    std::thread thread_;
};
