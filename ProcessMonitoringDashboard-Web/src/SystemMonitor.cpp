#include "SystemMonitor.h"
#include "Utils.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <thread>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <unistd.h>

namespace {

// Filesystem types that are kernel pseudo-filesystems (no real disk usage).
bool isPseudoFs(const std::string& fs) {
    static const char* kPseudo[] = {
        "proc", "sysfs", "devpts", "tmpfs", "devtmpfs", "securityfs", "cgroup",
        "cgroup2", "pstore", "bpf", "debugfs", "tracefs", "fusectl", "hugetlbfs",
        "mqueue", "nsfs", "ramfs", "autofs", "binfmt_misc", "configfs", "efivarfs",
        "squashfs", "overlay", "rpc_pipefs", "selinuxfs", "systemd-1", "none"};
    for (const char* p : kPseudo)
        if (fs == p) return true;
    return false;
}

// /proc/mounts escapes special characters as \XYZ (octal). Decode them.
std::string decodeMountPath(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '7' &&
            s[i + 2] >= '0' && s[i + 2] <= '7' && s[i + 3] >= '0' && s[i + 3] <= '7') {
            out += static_cast<char>(((s[i + 1] - '0') << 6) | ((s[i + 2] - '0') << 3) |
                                     (s[i + 3] - '0'));
            i += 3;
        } else {
            out += s[i];
        }
    }
    return out;
}

bool fillStatvfs(DiskUsage& d) {
    struct statvfs vfs {};
    if (::statvfs(d.mountPoint.c_str(), &vfs) != 0) return false;
    d.totalBytes = static_cast<double>(vfs.f_blocks) * static_cast<double>(vfs.f_frsize);
    d.availableBytes = static_cast<double>(vfs.f_bavail) * static_cast<double>(vfs.f_frsize);
    double freeBytes = static_cast<double>(vfs.f_bfree) * static_cast<double>(vfs.f_frsize);
    d.usedBytes = d.totalBytes - freeBytes;
    d.usedPercent = d.totalBytes > 0 ? 100.0 * d.usedBytes / d.totalBytes : 0.0;
    return true;
}

}  // namespace

SystemMonitor::SystemMonitor() = default;

void SystemMonitor::update() {
    // ---- /proc/stat: aggregate + per-core CPU tick counters ----
    auto sampleCpu = [](TickSample& total, std::vector<TickSample>& cores) -> bool {
        std::string text;
        if (!util::readFile("/proc/stat", text)) return false;
        bool haveTotal = false;
        for (const auto& line : util::split(text, '\n')) {
            auto fields = util::splitWhitespace(line);
            if (fields.empty()) continue;
            const std::string& label = fields[0];
            bool aggregate = label == "cpu";
            bool core = label.size() > 3 && label.compare(0, 3, "cpu") == 0 &&
                        std::isdigit(static_cast<unsigned char>(label[3]));
            if (!aggregate && !core) continue;
            if (fields.size() < 5) continue;
            auto field = [&fields](size_t i) -> unsigned long long {
                if (i >= fields.size()) return 0;
                return std::strtoull(fields[i].c_str(), nullptr, 10);
            };
            TickSample s;
            s.user = field(1);
            s.nice = field(2);
            s.system = field(3);
            s.idle = field(4);
            s.iowait = field(5);
            s.irq = field(6);
            s.softirq = field(7);
            s.steal = field(8);
            if (aggregate) {
                total = s;
                haveTotal = true;
            } else {
                cores.push_back(s);
            }
        }
        return haveTotal;
    };

    bool firstSample;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        firstSample = !hasPrev_;
    }

    TickSample currentTotal;
    std::vector<TickSample> currentCores;
    if (!sampleCpu(currentTotal, currentCores)) return;
    if (firstSample) {
        // The kernel exposes cumulative counters, so a utilization percentage
        // needs two samples. On the first update we wait briefly and re-sample.
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        currentCores.clear();
        if (!sampleCpu(currentTotal, currentCores)) return;
    }

    std::lock_guard<std::mutex> lock(mutex_);

    auto pct = [](const TickSample& prev, const TickSample& cur) -> double {
        if (cur.total() <= prev.total() || cur.idleAll() < prev.idleAll()) return 0.0;
        unsigned long long totalDelta = cur.total() - prev.total();
        unsigned long long idleDelta = cur.idleAll() - prev.idleAll();
        double busy = static_cast<double>(totalDelta - idleDelta);
        double v = 100.0 * busy / static_cast<double>(totalDelta);
        if (v < 0.0) v = 0.0;
        if (v > 100.0) v = 100.0;
        return v;
    };

    cpu_.overallPercent = pct(prevTotal_, currentTotal);
    cpu_.corePercents.clear();
    size_t n = std::min(prevCores_.size(), currentCores.size());
    cpu_.corePercents.reserve(n);
    for (size_t i = 0; i < n; ++i) cpu_.corePercents.push_back(pct(prevCores_[i], currentCores[i]));
    cpu_.coreCount = static_cast<int>(std::max(currentCores.size(), prevCores_.size()));
    prevTotal_ = currentTotal;
    prevCores_ = currentCores;
    hasPrev_ = true;

    refreshMemoryLocked();
    refreshInfoLocked();
    if (disks_.empty() || ++diskRefreshCounter_ % 10 == 0) refreshDisksLocked();
}

CpuUsage SystemMonitor::cpu() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cpu_;
}

MemorySnapshot SystemMonitor::memory() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return memory_;
}

std::vector<DiskUsage> SystemMonitor::disks() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return disks_;
}

SystemInfo SystemMonitor::info() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return info_;
}

void SystemMonitor::refreshMemoryLocked() {
    std::string text;
    if (!util::readFile("/proc/meminfo", text)) return;

    long long memTotal = 0, memFree = 0, memAvailable = -1, buffers = 0, cached = 0;
    long long sReclaimable = 0, shmem = 0, swapTotal = 0, swapFree = 0;

    for (const auto& line : util::split(text, '\n')) {
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = util::trim(line.substr(0, colon));
        std::string valuePart = util::trim(line.substr(colon + 1));
        long long value = 0;
        size_t end = 0;
        try {
            value = std::stoll(valuePart, &end);
        } catch (...) {
            continue;
        }
        (void)end;
        if (key == "MemTotal") memTotal = value;
        else if (key == "MemFree") memFree = value;
        else if (key == "MemAvailable") memAvailable = value;
        else if (key == "Buffers") buffers = value;
        else if (key == "Cached") cached = value;
        else if (key == "SReclaimable") sReclaimable = value;
        else if (key == "Shmem") shmem = value;
        else if (key == "SwapTotal") swapTotal = value;
        else if (key == "SwapFree") swapFree = value;
    }

    if (memAvailable < 0) memAvailable = memFree + buffers + cached;

    memory_.totalKb = memTotal;
    memory_.freeKb = memFree;
    memory_.availableKb = memAvailable;
    memory_.buffersKb = buffers;
    memory_.cachedKb = std::max(0LL, cached + sReclaimable - shmem);
    memory_.swapTotalKb = swapTotal;
    memory_.swapUsedKb = std::max(0LL, swapTotal - swapFree);
    memory_.usedKb = std::max(0LL, memTotal - memAvailable);
    memory_.usagePercent = memTotal > 0 ? 100.0 * memory_.usedKb / memTotal : 0.0;
}

void SystemMonitor::refreshInfoLocked() {
    char host[256] = {0};
    if (::gethostname(host, sizeof(host) - 1) == 0)
        info_.hostname = host;
    else
        info_.hostname = "localhost";

    struct utsname uts {};
    if (::uname(&uts) == 0) {
        info_.kernel = uts.release;
        info_.kernelVersion = uts.version;
        info_.arch = uts.machine;
    }

    std::string osRelease;
    if (util::readFile("/etc/os-release", osRelease)) {
        for (const auto& line : util::split(osRelease, '\n')) {
            if (line.rfind("PRETTY_NAME=", 0) == 0) {
                info_.distro = util::trim(line.substr(12));
                if (!info_.distro.empty() && info_.distro.front() == '"') info_.distro.erase(0, 1);
                if (!info_.distro.empty() && info_.distro.back() == '"') info_.distro.pop_back();
                break;
            }
        }
    }
    if (info_.distro.empty()) info_.distro = "Linux";

    std::string cpuinfo;
    if (util::readFile("/proc/cpuinfo", cpuinfo)) {
        for (const auto& line : util::split(cpuinfo, '\n')) {
            if (line.rfind("model name", 0) == 0) {
                size_t colon = line.find(':');
                if (colon != std::string::npos) info_.cpuModel = util::trim(line.substr(colon + 1));
                break;
            }
        }
    }
    if (info_.cpuModel.empty()) info_.cpuModel = "Unknown CPU";

    info_.coreCount = static_cast<int>(::sysconf(_SC_NPROCESSORS_ONLN));

    std::string uptimeLine;
    if (util::readFirstLine("/proc/uptime", uptimeLine)) {
        auto parts = util::splitWhitespace(uptimeLine);
        if (!parts.empty()) {
            double v = 0;
            if (util::parseDoubleSafe(parts[0], v))
                info_.uptimeSeconds = static_cast<long long>(v);
        }
    }

    std::string loadLine;
    if (util::readFirstLine("/proc/loadavg", loadLine)) {
        auto parts = util::splitWhitespace(loadLine);
        double v = 0;
        if (parts.size() >= 3) {
            if (util::parseDoubleSafe(parts[0], v)) info_.load1 = v;
            if (util::parseDoubleSafe(parts[1], v)) info_.load5 = v;
            if (util::parseDoubleSafe(parts[2], v)) info_.load15 = v;
        }
    }

    info_.bootEpoch = readBootTime();
}

void SystemMonitor::refreshDisksLocked() {
    std::vector<DiskUsage> disks;
    std::string mounts;
    if (!util::readFile("/proc/self/mounts", mounts)) return;

    std::string rootFsType = "rootfs";
    std::string rootDevice = "/dev/root";

    for (const auto& line : util::split(mounts, '\n')) {
        auto t = util::splitWhitespace(line);
        if (t.size() < 3) continue;
        std::string device = t[0];
        std::string mountPoint = decodeMountPath(t[1]);
        std::string fsType = t[2];

        if (mountPoint == "/") {
            rootFsType = fsType;
            rootDevice = device;
        }
        if (isPseudoFs(fsType) && mountPoint != "/") continue;
        if (mountPoint == "/") continue;  // added separately below

        bool duplicate = false;
        for (const auto& d : disks)
            if (d.mountPoint == mountPoint) duplicate = true;
        if (duplicate) continue;

        DiskUsage d;
        d.device = device;
        d.mountPoint = mountPoint;
        d.fsType = fsType;
        if (fillStatvfs(d)) disks.push_back(std::move(d));
    }

    // "/" is always shown, even when its fs type is a pseudo fs (overlay etc.)
    DiskUsage root;
    root.device = rootDevice;
    root.mountPoint = "/";
    root.fsType = rootFsType;
    if (fillStatvfs(root)) disks.push_back(std::move(root));

    std::stable_sort(disks.begin(), disks.end(), [](const DiskUsage& a, const DiskUsage& b) {
        auto rank = [](const DiskUsage& d) { return d.mountPoint == "/" ? 0 : 1; };
        if (rank(a) != rank(b)) return rank(a) < rank(b);
        return a.mountPoint < b.mountPoint;
    });
    if (disks.size() > 16) disks.resize(16);
    disks_ = std::move(disks);
}

long long SystemMonitor::readBootTime() {
    std::string text;
    if (util::readFile("/proc/stat", text)) {
        for (const auto& line : util::split(text, '\n')) {
            if (line.rfind("btime ", 0) == 0) {
                long long v = 0;
                if (util::parseIntSafe(util::trim(line.substr(6)), v)) return v;
            }
        }
    }
    return 0;
}
