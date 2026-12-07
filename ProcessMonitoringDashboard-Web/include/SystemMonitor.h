#pragma once
// =============================================================================
//  SystemMonitor.h - live CPU / memory / disk / general system information
//
//  Data sources (all real kernel data, nothing simulated):
//    - /proc/stat        CPU jiffies -> utilization computed from successive
//                        samples (delta method, same idea as `top`)
//    - /proc/meminfo     MemTotal / MemAvailable / Swap* etc.
//    - /proc/loadavg     load averages
//    - /proc/uptime      system uptime
//    - /proc/cpuinfo     CPU model
//    - /proc/self/mounts + statvfs()   per-filesystem disk usage
//    - uname() / gethostname() / /etc/os-release   static system identity
// =============================================================================
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct CpuUsage {
    double overallPercent = 0.0;
    std::vector<double> corePercents;
    int coreCount = 0;
};

struct MemorySnapshot {
    long long totalKb = 0;
    long long usedKb = 0;       // MemTotal - MemAvailable (same convention as `free`)
    long long availableKb = 0;
    long long freeKb = 0;
    long long buffersKb = 0;
    long long cachedKb = 0;
    long long swapTotalKb = 0;
    long long swapUsedKb = 0;
    double usagePercent = 0.0;
};

struct DiskUsage {
    std::string device;
    std::string mountPoint;
    std::string fsType;
    double totalBytes = 0.0;
    double usedBytes = 0.0;
    double availableBytes = 0.0;
    double usedPercent = 0.0;
};

struct SystemInfo {
    std::string hostname;
    std::string distro;
    std::string kernel;         // release, e.g. 5.15.0-91-generic
    std::string kernelVersion;  // full version string
    std::string arch;           // x86_64 ...
    std::string cpuModel;
    int coreCount = 0;
    long long uptimeSeconds = 0;
    double load1 = 0.0, load5 = 0.0, load15 = 0.0;
    long long bootEpoch = 0;    // "btime" from /proc/stat
};

class SystemMonitor {
public:
    SystemMonitor();

    // Takes one sample; on the very first call it sleeps ~250ms internally so
    // the first CPU percentage is meaningful. Cheap enough to call every second.
    void update();

    CpuUsage cpu() const;
    MemorySnapshot memory() const;
    std::vector<DiskUsage> disks() const;
    SystemInfo info() const;

private:
    struct TickSample {
        unsigned long long user = 0, nice = 0, system = 0, idle = 0;
        unsigned long long iowait = 0, irq = 0, softirq = 0, steal = 0;
        unsigned long long total() const {
            return user + nice + system + idle + iowait + irq + softirq + steal;
        }
        unsigned long long idleAll() const { return idle + iowait; }
    };

    void refreshMemoryLocked();
    void refreshInfoLocked();
    void refreshDisksLocked();
    static long long readBootTime();

    mutable std::mutex mutex_;
    bool hasPrev_ = false;
    TickSample prevTotal_;
    std::vector<TickSample> prevCores_;
    CpuUsage cpu_;
    MemorySnapshot memory_;
    std::vector<DiskUsage> disks_;
    SystemInfo info_;
    int diskRefreshCounter_ = 0;
};
