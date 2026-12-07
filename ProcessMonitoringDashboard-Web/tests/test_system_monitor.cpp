// =============================================================================
//  test_system_monitor.cpp - unit tests for the /proc-based system monitoring
//  Build & run:  cmake --build build && ./build/test_system_monitor
//  (or: ctest --test-dir build)
// =============================================================================
#include "SystemMonitor.h"

#include <cstdio>
#include <string>
#include <unistd.h>

static int gFailures = 0;

#define CHECK(cond, name)                                                     \
    do {                                                                      \
        if (cond) {                                                           \
            std::printf("  [PASS] %s\n", name);                               \
        } else {                                                              \
            std::printf("  [FAIL] %s\n", name);                               \
            ++gFailures;                                                      \
        }                                                                     \
    } while (0)

int main() {
    std::printf("== SystemMonitor tests ==\n");

    SystemMonitor sys;
    sys.update();  // first sample (includes the internal 250ms settle)

    // ---- CPU ----
    CpuUsage cpu = sys.cpu();
    std::printf("  info: cpu overall = %.1f%%, cores = %d\n", cpu.overallPercent, cpu.coreCount);
    CHECK(cpu.overallPercent >= 0.0 && cpu.overallPercent <= 100.0,
          "CPU overall percent within [0, 100]");
    CHECK(cpu.coreCount >= 1, "CPU core count >= 1");
    CHECK(cpu.coreCount == sys.info().coreCount,
          "reported CPU core count matches online system core count");
    CHECK(cpu.corePercents.empty() || cpu.corePercents.size() == static_cast<size_t>(cpu.coreCount),
          "per-core sample count matches core count");
    bool coresValid = true;
    for (double c : cpu.corePercents)
        if (c < 0.0 || c > 100.0) coresValid = false;
    CHECK(coresValid, "per-core percentages within [0, 100]");

    // ---- memory ----
    MemorySnapshot mem = sys.memory();
    std::printf("  info: mem total = %.1f MB, available = %.1f MB, used = %.1f%%\n",
                mem.totalKb / 1024.0, mem.availableKb / 1024.0, mem.usagePercent);
    CHECK(mem.totalKb > 0, "MemTotal read from /proc/meminfo > 0");
    CHECK(mem.availableKb >= 0 && mem.availableKb <= mem.totalKb,
          "MemAvailable within [0, MemTotal]");
    CHECK(mem.usedKb >= 0 && mem.usedKb <= mem.totalKb, "used memory within [0, MemTotal]");
    CHECK(mem.usagePercent >= 0.0 && mem.usagePercent <= 100.0,
          "memory usage percent within [0, 100]");

    // ---- system info ----
    SystemInfo info = sys.info();
    std::printf("  info: host=%s, distro=%s, kernel=%s, cores=%d, uptime=%llds\n",
                info.hostname.c_str(), info.distro.c_str(), info.kernel.c_str(),
                info.coreCount, static_cast<long long>(info.uptimeSeconds));
    CHECK(!info.hostname.empty(), "hostname detected");
    CHECK(!info.kernel.empty(), "kernel release detected");
    CHECK(!info.distro.empty(), "distribution name detected (from /etc/os-release)");
    CHECK(!info.cpuModel.empty(), "CPU model detected (from /proc/cpuinfo)");
    CHECK(info.coreCount >= 1, "core count from sysconf >= 1");
    CHECK(info.uptimeSeconds > 0, "uptime > 0 (from /proc/uptime)");
    CHECK(info.bootEpoch > 0, "boot time (btime) read from /proc/stat");
    CHECK(info.load1 >= 0.0 && info.load15 >= 0.0, "load averages parsed");

    // ---- disks ----
    auto disks = sys.disks();
    bool rootFound = false;
    bool diskFieldsValid = true;
    for (const auto& d : disks) {
        if (d.mountPoint == "/") rootFound = true;
        if (d.totalBytes <= 0 || d.usedPercent < 0.0 || d.usedPercent > 100.0)
            diskFieldsValid = false;
    }
    CHECK(rootFound, "root filesystem / included in disk report");
    CHECK(!disks.empty() && diskFieldsValid, "statvfs() disk values valid");

    // ---- second sample improves CPU confidence ----
    sleep(1);
    sys.update();
    cpu = sys.cpu();
    CHECK(cpu.overallPercent >= 0.0 && cpu.overallPercent <= 100.0,
          "second update: CPU percent still valid (delta method)");

    std::printf("\n%d failure(s)\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
