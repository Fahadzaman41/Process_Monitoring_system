#include "MonitorService.h"
#include "DatabaseManager.h"
#include "ProcessMonitor.h"
#include "SystemMonitor.h"
#include "Utils.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <thread>

MonitorService::MonitorService(std::shared_ptr<SystemMonitor> system,
                               std::shared_ptr<ProcessMonitor> processes,
                               std::shared_ptr<DatabaseManager> database)
    : system_(std::move(system)),
      processes_(std::move(processes)),
      database_(std::move(database)) {}

MonitorService::~MonitorService() { stop(); }

void MonitorService::start() {
    if (running_) return;
    running_ = true;
    worker_ = std::thread([this] { loop(); });
}

void MonitorService::stop() {
    if (!running_) return;
    running_ = false;
    if (worker_.joinable()) worker_.join();
}

void MonitorService::loop() {
    while (running_) {
        system_->update();
        if (tick_ % 2 == 0) processes_->scan();

        // push into the live ring buffer (feeds the dashboard charts)
        {
            LivePoint point;
            point.timestampMs = util::nowMillis();
            point.cpuPercent = system_->cpu().overallPercent;
            point.memoryPercent = system_->memory().usagePercent;
            std::lock_guard<std::mutex> lock(ringMutex_);
            ring_.push_back(std::move(point));
            while (ring_.size() > kRingCapacity) ring_.pop_front();
        }

        // SQLite persistence at the configured sampling interval
        long long interval = 10;
        {
            std::string raw = database_->getSetting("sample_interval_sec", "10");
            long long parsed = 0;
            if (util::parseIntSafe(raw, parsed) && parsed >= 1 && parsed <= 3600)
                interval = parsed;
        }
        std::string enabledRaw = util::toLower(database_->getSetting("history_enabled", "1"));
        bool enabled = enabledRaw == "1" || enabledRaw == "true" || enabledRaw == "yes";
        long long now = ::time(nullptr);
        if (enabled && now - lastHistoryWrite_ >= interval) {
            writeHistoryPoint();
            lastHistoryWrite_ = now;
        }

        ++tick_;

        // interruptible ~1s sleep
        for (int i = 0; i < 10 && running_; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

void MonitorService::writeHistoryPoint() {
    ProcessSnapshot snap = processes_->snapshot();
    double cpu = system_->cpu().overallPercent;
    double mem = system_->memory().usagePercent;
    bool ok = database_->insertHistory(::time(nullptr), cpu, mem, snap.total, snap.running,
                                       snap.sleeping);
    std::string error = database_->lastError();
    if (!ok && !error.empty()) {
        std::fprintf(stderr, "[MonitorService] history insert failed: %s\n",
                     error.c_str());
    }
}

std::vector<MonitorService::LivePoint> MonitorService::recentPoints(size_t maxPoints) const {
    std::lock_guard<std::mutex> lock(ringMutex_);
    size_t count = std::min(maxPoints, ring_.size());
    std::vector<LivePoint> out(ring_.end() - static_cast<long>(count), ring_.end());
    return out;
}
