#include "ProcessMonitor.h"
#include "Utils.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <pwd.h>
#include <set>
#include <time.h>
#include <unistd.h>

namespace {

struct StatFields {
    std::string comm;
    char state = '?';
    int ppid = 0;
    unsigned long long utime = 0, stime = 0;
    long long priority = 0, nice = 0;
    long long threads = 1;
    long long starttime = 0;
    unsigned long long vsize = 0;
    long long rss = 0;
};

// Parses /proc/[pid]/stat. The comm field may contain spaces and parentheses,
// so everything after the LAST ')' is tokenized (standard technique).
bool parseStatFile(const std::string& text, StatFields& f) {
    size_t open = text.find('(');
    size_t close = text.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open) return false;
    f.comm = text.substr(open + 1, close - open - 1);

    // tokens after comm start at field 3 (state); indices relative to that:
    // 0 state, 1 ppid, ..., 11 utime, 12 stime, 13 cutime, 14 cstime,
    // 15 priority, 16 nice, 17 num_threads, 18 itrealvalue, 19 starttime,
    // 20 vsize, 21 rss
    auto tokens = util::splitWhitespace(text.substr(close + 1));
    if (tokens.size() < 22) return false;

    f.state = tokens[0].empty() ? '?' : tokens[0][0];
    auto ll = [](const std::string& s) -> long long { return std::strtoll(s.c_str(), nullptr, 10); };
    auto ull = [](const std::string& s) -> unsigned long long {
        return std::strtoull(s.c_str(), nullptr, 10);
    };
    f.ppid = static_cast<int>(ll(tokens[1]));
    f.utime = ull(tokens[11]);
    f.stime = ull(tokens[12]);
    f.priority = ll(tokens[15]);
    f.nice = ll(tokens[16]);
    f.threads = ll(tokens[17]);
    f.starttime = ll(tokens[19]);
    f.vsize = ull(tokens[20]);
    f.rss = ll(tokens[21]);
    return true;
}

int countOpenFds(int pid) {
    std::string path = "/proc/" + std::to_string(pid) + "/fd";
    DIR* dir = ::opendir(path.c_str());
    if (!dir) return -1;
    int count = 0;
    while (struct dirent* entry = ::readdir(dir)) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0) continue;
        ++count;
    }
    ::closedir(dir);
    return count;
}

}  // namespace

ProcessMonitor::ProcessMonitor(std::shared_ptr<SystemMonitor> system)
    : system_(std::move(system)) {
    pageSize_ = ::sysconf(_SC_PAGESIZE);
    clockTicks_ = ::sysconf(_SC_CLK_TCK);
    coreCount_ = static_cast<int>(::sysconf(_SC_NPROCESSORS_ONLN));
}

std::string ProcessMonitor::stateName(char state) {
    switch (state) {
        case 'R': return "Running";
        case 'S': return "Sleeping";
        case 'D': return "Disk Sleep";
        case 'T': return "Stopped";
        case 't': return "Tracing";
        case 'Z': return "Zombie";
        case 'X': return "Dead";
        case 'I': return "Idle (kernel)";
        case 'K': return "Wakekill";
        case 'W': return "Paging";
        case 'P': return "Parked";
        default:  return "Unknown";
    }
}

void ProcessMonitor::loadUserCache() {
    userCache_.clear();
    std::string passwd;
    if (util::readFile("/etc/passwd", passwd)) {
        for (const auto& line : util::split(passwd, '\n')) {
            auto f = util::split(line, ':');
            if (f.size() < 3) continue;
            long long uid = 0;
            if (util::parseIntSafe(f[2], uid)) userCache_[uid] = f[0];
        }
    }
    userCacheLoaded_ = true;
}

std::string ProcessMonitor::usernameFor(long long uid) {
    if (!userCacheLoaded_) loadUserCache();
    auto it = userCache_.find(uid);
    if (it != userCache_.end()) return it->second;
    // fallback: NSS lookup (covers LDAP/NIS setups)
    char buf[4096];
    struct passwd pw {};
    struct passwd* result = nullptr;
    if (::getpwuid_r(static_cast<uid_t>(uid), &pw, buf, sizeof(buf), &result) == 0 && result)
        return pw.pw_name;
    return "uid:" + std::to_string(uid);
}

bool ProcessMonitor::readProc(int pid, ProcessInfo& out) {
    const std::string base = "/proc/" + std::to_string(pid);

    std::string statText;
    if (!util::readFile(base + "/stat", statText)) return false;
    StatFields fields;
    if (!parseStatFile(statText, fields)) return false;

    out.pid = pid;
    out.ppid = fields.ppid;
    out.name = fields.comm;
    if (out.name.size() >= 2 && out.name.front() == '[' && out.name.back() == ']')
        out.name = out.name.substr(1, out.name.size() - 2);
    out.state = fields.state;
    out.stateName = stateName(fields.state);
    out.priority = static_cast<int>(fields.priority);
    out.nice = static_cast<int>(fields.nice);
    out.threads = static_cast<int>(fields.threads);
    out.totalTicks = fields.utime + fields.stime;
    out.cpuTimeSeconds = static_cast<double>(out.totalTicks) / static_cast<double>(clockTicks_);
    out.startTimeTicks = fields.starttime;

    // Human-readable start time: btime (epoch of boot) + starttime jiffies.
    long long bootEpoch = system_->info().bootEpoch;
    long long startEpoch =
        bootEpoch + fields.starttime / static_cast<long long>(clockTicks_);
    out.startTime = startEpoch > 0 ? util::formatEpoch(startEpoch) : "unknown";
    out.virtKb = static_cast<long long>(fields.vsize / 1024ULL);
    out.rssKb = fields.rss * (pageSize_ / 1024);

    // ---- /proc/[pid]/status: real uid ----
    std::string statusText;
    if (util::readFile(base + "/status", statusText)) {
        for (const auto& line : util::split(statusText, '\n')) {
            if (line.rfind("Uid:", 0) == 0) {
                auto parts = util::splitWhitespace(line.substr(4));
                if (!parts.empty()) {
                    long long uid = -1;
                    if (util::parseIntSafe(parts[0], uid)) out.uid = uid;
                }
                break;
            }
        }
    }
    out.user = usernameFor(out.uid);

    // ---- /proc/[pid]/cmdline: NUL-separated arguments ----
    std::string cmdText;
    if (util::readFile(base + "/cmdline", cmdText) && !cmdText.empty()) {
        for (char& c : cmdText)
            if (c == '\0') c = ' ';
        out.cmdline = util::trim(cmdText);
    }

    // ---- /proc/[pid]/exe symlink ----
    char exeBuf[4096];
    ssize_t n = ::readlink((base + "/exe").c_str(), exeBuf, sizeof(exeBuf) - 1);
    if (n > 0) {
        exeBuf[n] = '\0';
        out.exePath = exeBuf;
    } else {
        out.exePath = "-";
    }

    return true;
}

double ProcessMonitor::cpuDeltaPercent(int pid, unsigned long long ticks, long long startTicks,
                                       double wallSeconds, bool updateCache) {
    double percent = 0.0;
    auto it = prevTicks_.find(pid);
    if (it != prevTicks_.end() && it->second.valid &&
        it->second.startTimeTicks == startTicks) {  // PID reuse guard
        double dt = wallSeconds - it->second.wallSeconds;
        long long dTicks = static_cast<long long>(ticks) - static_cast<long long>(it->second.ticks);
        if (dt > 0.0 && dTicks > 0) {
            percent = 100.0 * static_cast<double>(dTicks) /
                      (static_cast<double>(clockTicks_) * dt);
            double maxPercent = 100.0 * static_cast<double>(coreCount_);
            if (percent < 0.0) percent = 0.0;
            if (percent > maxPercent) percent = maxPercent;
        }
    }
    if (updateCache) {
        PrevTick entry;
        entry.ticks = ticks;
        entry.wallSeconds = wallSeconds;
        entry.startTimeTicks = startTicks;
        entry.valid = true;
        prevTicks_[pid] = entry;
    }
    return percent;
}

void ProcessMonitor::scan() {
    // Hold the lock for the whole scan: the API can trigger a fresh scan
    // (fresh=1) concurrently with the background MonitorService scan, and both
    // mutate prevTicks_ / cache_. The scan is fast (a few ms), so this is safe
    // and prevents any data race on the unordered_map.
    std::lock_guard<std::mutex> lock(mutex_);

    struct timespec ts {};
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    double wall = static_cast<double>(ts.tv_sec) + ts.tv_nsec / 1e9;

    ProcessSnapshot fresh;
    std::set<int> seen;

    DIR* dir = ::opendir("/proc");
    if (!dir) return;

    while (struct dirent* entry = ::readdir(dir)) {
        const char* name = entry->d_name;
        bool numeric = name[0] != '\0';
        for (const char* p = name; *p; ++p)
            if (!std::isdigit(static_cast<unsigned char>(*p))) numeric = false;
        if (!numeric) continue;

        int pid = std::atoi(name);
        ProcessInfo info;
        if (!readProc(pid, info)) continue;  // vanished mid-scan -> skip gracefully
        info.cpuPercent = cpuDeltaPercent(pid, info.totalTicks, info.startTimeTicks, wall, true);

        MemorySnapshot mem = system_->memory();
        info.memPercent = mem.totalKb > 0 ? 100.0 * static_cast<double>(info.rssKb) /
                                                 static_cast<double>(mem.totalKb)
                                          : 0.0;

        seen.insert(pid);
        switch (info.state) {
            case 'R': ++fresh.running; break;
            case 'S': ++fresh.sleeping; break;
            case 'T': case 't': ++fresh.stopped; break;
            case 'Z': ++fresh.zombie; break;
            case 'I': ++fresh.idle; break;
            default: ++fresh.other; break;
        }
        fresh.processes.push_back(std::move(info));
    }
    ::closedir(dir);

    // Drop previous-tick entries for processes that no longer exist.
    for (auto it = prevTicks_.begin(); it != prevTicks_.end();) {
        if (seen.find(it->first) == seen.end())
            it = prevTicks_.erase(it);
        else
            ++it;
    }

    std::sort(fresh.processes.begin(), fresh.processes.end(),
              [](const ProcessInfo& a, const ProcessInfo& b) { return a.pid < b.pid; });
    fresh.total = static_cast<int>(fresh.processes.size());
    fresh.generatedAtMs = util::nowMillis();

    cache_ = std::move(fresh);
}

ProcessSnapshot ProcessMonitor::snapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return cache_;
}

bool ProcessMonitor::getProcess(int pid, ProcessInfo& out) {
    if (pid <= 0) return false;
    std::lock_guard<std::mutex> lock(mutex_);

    if (!readProc(pid, out)) return false;

    struct timespec ts {};
    ::clock_gettime(CLOCK_MONOTONIC, &ts);
    double wall = static_cast<double>(ts.tv_sec) + ts.tv_nsec / 1e9;
    out.cpuPercent = cpuDeltaPercent(pid, out.totalTicks, out.startTimeTicks, wall, true);

    MemorySnapshot mem = system_->memory();
    out.memPercent = mem.totalKb > 0 ? 100.0 * static_cast<double>(out.rssKb) /
                                           static_cast<double>(mem.totalKb)
                                     : 0.0;
    out.openFds = countOpenFds(pid);
    return true;
}
