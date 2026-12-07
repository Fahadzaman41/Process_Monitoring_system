#pragma once
// =============================================================================
//  MonitorService.h - background sampling thread (real-time monitoring)
//
//  Own thread, ~1 Hz:
//    - SystemMonitor::update()  every tick          (cheap /proc reads)
//    - ProcessMonitor::scan()   every 2nd tick      (full /proc scan)
//    - appends CPU/RAM to an in-memory ring buffer (feeds live charts)
//    - writes a snapshot row to SQLite every sample_interval_sec seconds
//      (interval + enable flag come from the application_settings table)
//
//  Thread safety: ring buffer guarded by its own mutex; shutdown via atomic
//  flag so the thread exits within ~1s of stop().
// =============================================================================
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class SystemMonitor;
class ProcessMonitor;
class DatabaseManager;

class MonitorService {
public:
    struct LivePoint {
        long long timestampMs = 0;
        double cpuPercent = 0.0;
        double memoryPercent = 0.0;
    };

    MonitorService(std::shared_ptr<SystemMonitor> system,
                   std::shared_ptr<ProcessMonitor> processes,
                   std::shared_ptr<DatabaseManager> database);
    ~MonitorService();

    void start();
    void stop();

    // Thread-safe copy of the newest maxPoints ring-buffer samples.
    std::vector<LivePoint> recentPoints(size_t maxPoints) const;

private:
    void loop();
    void writeHistoryPoint();

    std::shared_ptr<SystemMonitor> system_;
    std::shared_ptr<ProcessMonitor> processes_;
    std::shared_ptr<DatabaseManager> database_;
    std::thread worker_;
    std::atomic<bool> running_{false};
    mutable std::mutex ringMutex_;
    std::deque<LivePoint> ring_;
    static constexpr size_t kRingCapacity = 900;  // 15 minutes at 1 Hz
    long long tick_ = 0;
    long long lastHistoryWrite_ = 0;
};
