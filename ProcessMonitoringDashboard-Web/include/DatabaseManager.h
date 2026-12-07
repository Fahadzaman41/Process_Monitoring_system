#pragma once
// =============================================================================
//  DatabaseManager.h - thread-safe SQLite persistence layer
//
//  Tables (created automatically on first start):
//    monitoring_history(id, timestamp, cpu_usage, memory_usage,
//                       total_processes, running_processes, sleeping_processes)
//    application_settings(id, setting_name UNIQUE, setting_value)
// =============================================================================
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include <sqlite3.h>

class DatabaseManager {
public:
    struct HistoryRow {
        long long id = 0;
        long long timestamp = 0;  // unix epoch seconds
        double cpuUsage = 0.0;
        double memoryUsage = 0.0;
        int totalProcesses = 0;
        int runningProcesses = 0;
        int sleepingProcesses = 0;
    };

    DatabaseManager() = default;
    ~DatabaseManager();
    DatabaseManager(const DatabaseManager&) = delete;
    DatabaseManager& operator=(const DatabaseManager&) = delete;

    bool open(const std::string& path);
    void close();
    std::string lastError() const;
    const std::string& path() const { return path_; }

    // ---- monitoring_history ----
    bool insertHistory(long long timestamp, double cpuUsage, double memoryUsage,
                       int totalProcesses, int runningProcesses, int sleepingProcesses);
    // from/to = epoch seconds; 0 means "unbounded" on that side.
    std::vector<HistoryRow> queryHistory(long long fromEpoch, long long toEpoch,
                                         long long limit = 5000) const;
    long long clearHistory();  // returns number of deleted rows
    long long deleteRange(long long fromEpoch, long long toEpoch);
    long long historyCount() const;

    // CSV export (header + rows). Numbers only -> no quoting required.
    std::string exportCsv(long long fromEpoch, long long toEpoch) const;

    // ---- application_settings ----
    std::string getSetting(const std::string& name, const std::string& defaultValue) const;
    bool setSetting(const std::string& name, const std::string& value);
    std::map<std::string, std::string> allSettings() const;

private:
    bool exec(const std::string& sql);
    void createTables();
    void seedDefaultSettings();
    void pruneHistoryIfNeeded();

    sqlite3* db_ = nullptr;
    std::string path_;
    mutable std::string lastError_;
    mutable std::mutex mutex_;
    long long insertsSincePrune_ = 0;
};
