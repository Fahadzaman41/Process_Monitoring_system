#include "DatabaseManager.h"
#include "Utils.h"

#include <cstdio>
#include <sstream>
#include <utility>

DatabaseManager::~DatabaseManager() { close(); }

std::string DatabaseManager::lastError() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return lastError_;
}

bool DatabaseManager::exec(const std::string& sql) {
    if (!db_) return false;
    char* err = nullptr;
    if (sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
        lastError_ = err ? err : "sqlite3_exec failed";
        sqlite3_free(err);
        return false;
    }
    return true;
}

bool DatabaseManager::open(const std::string& path) {
    std::lock_guard<std::mutex> lock(mutex_);
    path_ = path;
    if (sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
                        nullptr) != SQLITE_OK) {
        lastError_ = db_ ? sqlite3_errmsg(db_) : "sqlite3_open_v2 failed";
        if (db_) {
            sqlite3_close(db_);
            db_ = nullptr;
        }
        return false;
    }
    sqlite3_busy_timeout(db_, 2000);
    // WAL mode: readers never block the background sampler writer.
    exec("PRAGMA journal_mode=WAL;");
    exec("PRAGMA synchronous=NORMAL;");
    createTables();
    seedDefaultSettings();
    return true;
}

void DatabaseManager::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (db_) {
        sqlite3_close(db_);
        db_ = nullptr;
    }
}

void DatabaseManager::createTables() {
    exec(
        "CREATE TABLE IF NOT EXISTS monitoring_history ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  timestamp INTEGER NOT NULL,"
        "  cpu_usage REAL NOT NULL,"
        "  memory_usage REAL NOT NULL,"
        "  total_processes INTEGER NOT NULL,"
        "  running_processes INTEGER NOT NULL,"
        "  sleeping_processes INTEGER NOT NULL"
        ");");
    exec(
        "CREATE TABLE IF NOT EXISTS application_settings ("
        "  id INTEGER PRIMARY KEY AUTOINCREMENT,"
        "  setting_name TEXT NOT NULL UNIQUE,"
        "  setting_value TEXT NOT NULL"
        ");");
    exec("CREATE INDEX IF NOT EXISTS idx_history_timestamp ON monitoring_history(timestamp);");
}

void DatabaseManager::seedDefaultSettings() {
    const std::pair<const char*, const char*> defaults[] = {
        {"sample_interval_sec", "10"},
        {"history_enabled", "1"},
        {"frontend_refresh_ms", "2000"},
        {"protected_processes", "init,systemd,kthreadd,sshd,cron,dbus-daemon,getty"},
    };
    for (const auto& [name, value] : defaults) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_,
                               "INSERT OR IGNORE INTO application_settings(setting_name, "
                               "setting_value) VALUES(?, ?);",
                               -1, &stmt, nullptr) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
            sqlite3_bind_text(stmt, 2, value, -1, SQLITE_STATIC);
            sqlite3_step(stmt);
        }
        sqlite3_finalize(stmt);
    }
}

// ---- monitoring_history --------------------------------------------------------

bool DatabaseManager::insertHistory(long long timestamp, double cpuUsage, double memoryUsage,
                                    int totalProcesses, int runningProcesses,
                                    int sleepingProcesses) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(db_,
                           "INSERT INTO monitoring_history(timestamp, cpu_usage, memory_usage, "
                           "total_processes, running_processes, sleeping_processes) "
                           "VALUES(?, ?, ?, ?, ?, ?);",
                           -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, timestamp);
        sqlite3_bind_double(stmt, 2, cpuUsage);
        sqlite3_bind_double(stmt, 3, memoryUsage);
        sqlite3_bind_int(stmt, 4, totalProcesses);
        sqlite3_bind_int(stmt, 5, runningProcesses);
        sqlite3_bind_int(stmt, 6, sleepingProcesses);
        ok = sqlite3_step(stmt) == SQLITE_DONE;
        if (!ok) lastError_ = sqlite3_errmsg(db_);
    } else {
        lastError_ = sqlite3_errmsg(db_);
    }
    sqlite3_finalize(stmt);
    if (ok && ++insertsSincePrune_ % 500 == 0) pruneHistoryIfNeeded();
    return ok;
}

void DatabaseManager::pruneHistoryIfNeeded() {
    // Keep the database bounded: retain the newest 50,000 snapshots.
    exec("DELETE FROM monitoring_history WHERE id NOT IN "
         "(SELECT id FROM monitoring_history ORDER BY id DESC LIMIT 50000);");
}

std::vector<DatabaseManager::HistoryRow> DatabaseManager::queryHistory(long long fromEpoch,
                                                                       long long toEpoch,
                                                                       long long limit) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<HistoryRow> rows;
    if (!db_) return rows;
    if (limit <= 0) limit = 5000;

    const char* sql =
        "SELECT id, timestamp, cpu_usage, memory_usage, total_processes, running_processes, "
        "sleeping_processes FROM monitoring_history "
        "WHERE (?1 <= 0 OR timestamp >= ?1) AND (?2 <= 0 OR timestamp <= ?2) "
        "ORDER BY timestamp ASC LIMIT ?3;";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, fromEpoch);
        sqlite3_bind_int64(stmt, 2, toEpoch);
        sqlite3_bind_int64(stmt, 3, limit);
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            HistoryRow row;
            row.id = sqlite3_column_int64(stmt, 0);
            row.timestamp = sqlite3_column_int64(stmt, 1);
            row.cpuUsage = sqlite3_column_double(stmt, 2);
            row.memoryUsage = sqlite3_column_double(stmt, 3);
            row.totalProcesses = sqlite3_column_int(stmt, 4);
            row.runningProcesses = sqlite3_column_int(stmt, 5);
            row.sleepingProcesses = sqlite3_column_int(stmt, 6);
            rows.push_back(std::move(row));
        }
    } else {
        lastError_ = sqlite3_errmsg(db_);
    }
    sqlite3_finalize(stmt);
    return rows;
}

long long DatabaseManager::clearHistory() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return -1;
    if (!exec("DELETE FROM monitoring_history;")) return -1;
    long long deleted = sqlite3_changes(db_);
    exec("VACUUM;");
    return deleted;
}

long long DatabaseManager::deleteRange(long long fromEpoch, long long toEpoch) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return -1;
    sqlite3_stmt* stmt = nullptr;
    long long deleted = -1;
    if (sqlite3_prepare_v2(db_,
                           "DELETE FROM monitoring_history WHERE timestamp >= ? AND timestamp <= ?;",
                           -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, fromEpoch);
        sqlite3_bind_int64(stmt, 2, toEpoch);
        if (sqlite3_step(stmt) == SQLITE_DONE) deleted = sqlite3_changes(db_);
        else lastError_ = sqlite3_errmsg(db_);
    }
    sqlite3_finalize(stmt);
    return deleted;
}

long long DatabaseManager::historyCount() const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return 0;
    sqlite3_stmt* stmt = nullptr;
    long long count = 0;
    if (sqlite3_prepare_v2(db_, "SELECT COUNT(*) FROM monitoring_history;", -1, &stmt, nullptr) ==
        SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) count = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return count;
}

std::string DatabaseManager::exportCsv(long long fromEpoch, long long toEpoch) const {
    std::ostringstream csv;
    csv << "id,timestamp,datetime,cpu_usage,memory_usage,total_processes,"
           "running_processes,sleeping_processes\r\n";
    for (const auto& row : queryHistory(fromEpoch, toEpoch)) {
        csv << row.id << "," << row.timestamp << "," << util::formatEpoch(row.timestamp) << ","
            << row.cpuUsage << "," << row.memoryUsage << "," << row.totalProcesses << ","
            << row.runningProcesses << "," << row.sleepingProcesses << "\r\n";
    }
    return csv.str();
}

// ---- application_settings -------------------------------------------------------

std::string DatabaseManager::getSetting(const std::string& name,
                                        const std::string& defaultValue) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return defaultValue;
    sqlite3_stmt* stmt = nullptr;
    std::string value = defaultValue;
    if (sqlite3_prepare_v2(db_, "SELECT setting_value FROM application_settings WHERE setting_name = ?;",
                           -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* text = sqlite3_column_text(stmt, 0);
            if (text) value = reinterpret_cast<const char*>(text);
        }
    }
    sqlite3_finalize(stmt);
    return value;
}

bool DatabaseManager::setSetting(const std::string& name, const std::string& value) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_) return false;
    sqlite3_stmt* stmt = nullptr;
    bool ok = false;
    if (sqlite3_prepare_v2(db_,
                           "INSERT INTO application_settings(setting_name, setting_value) "
                           "VALUES(?, ?) ON CONFLICT(setting_name) "
                           "DO UPDATE SET setting_value = excluded.setting_value;",
                           -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, name.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(stmt, 2, value.c_str(), -1, SQLITE_TRANSIENT);
        ok = sqlite3_step(stmt) == SQLITE_DONE;
        if (!ok) lastError_ = sqlite3_errmsg(db_);
    } else {
        lastError_ = sqlite3_errmsg(db_);
    }
    sqlite3_finalize(stmt);
    return ok;
}

std::map<std::string, std::string> DatabaseManager::allSettings() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::map<std::string, std::string> out;
    if (!db_) return out;
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT setting_name, setting_value FROM application_settings;",
                           -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* name = sqlite3_column_text(stmt, 0);
            const unsigned char* value = sqlite3_column_text(stmt, 1);
            if (name && value) out[reinterpret_cast<const char*>(name)] =
                reinterpret_cast<const char*>(value);
        }
    }
    sqlite3_finalize(stmt);
    return out;
}
