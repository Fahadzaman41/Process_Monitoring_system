#pragma once
// =============================================================================
//  ProcessMonitor.h - scans the /proc filesystem for live process data
//
//  Per process it collects: pid, ppid, name, owner, state, CPU %, RSS / virtual
//  memory, threads, total CPU time, start time and command line - from
//  /proc/[pid]/stat, status, cmdline and the /proc/[pid]/exe symlink.
//
//  CPU percentages are computed from the utime+stime delta between successive
//  scans (the same technique `top` uses). PID reuse is detected via the
//  process start-time field; processes that vanish mid-scan are skipped.
// =============================================================================
#include "SystemMonitor.h"

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct ProcessInfo {
    int pid = 0;
    int ppid = 0;
    std::string name;      // comm (kernel-thread brackets removed)
    std::string user;      // owner username (falls back to "uid:N")
    long long uid = -1;
    char state = '?';
    std::string stateName;
    double cpuPercent = 0.0;
    long long rssKb = 0;
    long long virtKb = 0;
    double memPercent = 0.0;
    int threads = 1;
    double cpuTimeSeconds = 0.0;
    std::string startTime;  // "YYYY-MM-DD HH:MM:SS"
    int priority = 0;
    int nice = 0;
    std::string cmdline;    // empty for kernel threads
    std::string exePath;    // "-" when not readable
    int openFds = -1;       // -1 unknown (e.g. permission denied)
    unsigned long long totalTicks = 0;  // utime + stime (raw jiffies)
    long long startTimeTicks = 0;       // jiffies since boot when process started
};

struct ProcessSnapshot {
    std::vector<ProcessInfo> processes;
    int total = 0;
    int running = 0;
    int sleeping = 0;
    int stopped = 0;
    int zombie = 0;
    int idle = 0;
    int other = 0;  // disk sleep (D), dead (X), wakekill, parked ...
    long long generatedAtMs = 0;
};

class ProcessMonitor {
public:
    explicit ProcessMonitor(std::shared_ptr<SystemMonitor> system);

    // Full rescan of /proc. Also refreshes the per-process CPU deltas.
    void scan();

    // Thread-safe copy of the latest cached snapshot.
    ProcessSnapshot snapshot() const;

    // Reads one process directly from /proc (fresh values, CPU delta vs the
    // previous scan). Returns false when the process does not exist anymore.
    bool getProcess(int pid, ProcessInfo& out);

    static std::string stateName(char state);

private:
    struct PrevTick {
        unsigned long long ticks = 0;
        double wallSeconds = 0.0;
        long long startTimeTicks = -1;
        bool valid = false;
    };

    bool readProc(int pid, ProcessInfo& out);
    void loadUserCache();
    std::string usernameFor(long long uid);
    // Precondition: mutex_ is held by the caller.
    double cpuDeltaPercent(int pid, unsigned long long ticks, long long startTicks,
                           double wallSeconds, bool updateCache);

    std::shared_ptr<SystemMonitor> system_;
    mutable std::mutex mutex_;
    ProcessSnapshot cache_;
    std::unordered_map<int, PrevTick> prevTicks_;
    std::unordered_map<long long, std::string> userCache_;
    bool userCacheLoaded_ = false;
    long pageSize_ = 4096;
    long clockTicks_ = 100;
    int coreCount_ = 1;
};
