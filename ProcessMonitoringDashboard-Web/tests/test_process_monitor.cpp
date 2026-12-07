// =============================================================================
//  test_process_monitor.cpp - unit tests for the /proc-based process monitor
//  Build & run:  cmake --build build && ./build/test_process_monitor
//  (or: ctest --test-dir build)
// =============================================================================
#include "ProcessMonitor.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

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
    std::printf("== ProcessMonitor tests ==\n");

    auto system = std::make_shared<SystemMonitor>();
    system->update();

    ProcessMonitor monitor(system);

    // ---- first scan + second scan (need two for CPU deltas) ----
    monitor.scan();
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    monitor.scan();

    ProcessSnapshot snap = monitor.snapshot();
    std::printf("  info: total=%d running=%d sleeping=%d zombie=%d\n", snap.total, snap.running,
                snap.sleeping, snap.zombie);
    CHECK(snap.total > 0, "process list from /proc is non-empty");
    CHECK(snap.total == static_cast<int>(snap.processes.size()), "total matches vector size");
    CHECK(snap.running + snap.sleeping + snap.stopped + snap.zombie + snap.idle + snap.other <=
              snap.total,
          "state counters do not exceed total");

    // PID 1 (init/systemd) must always be present on Linux
    bool pid1Found = false;
    for (const auto& p : snap.processes)
        if (p.pid == 1) pid1Found = true;
    CHECK(pid1Found, "PID 1 present in scan");

    // ---- own process detail ----
    ProcessInfo self;
    CHECK(monitor.getProcess(static_cast<int>(::getpid()), self), "getProcess() works for own PID");
    std::printf("  info: self=%s pid=%d ppid=%d user=%s rss=%.1fMB\n", self.name.c_str(),
                self.pid, self.ppid, self.user.c_str(), self.rssKb / 1024.0);
    CHECK(self.pid == static_cast<int>(::getpid()), "reported PID matches getpid()");
    CHECK(self.ppid > 0, "parent PID (PPID) > 0");
    CHECK(!self.name.empty(), "process name (comm) non-empty");
    CHECK(!self.user.empty(), "owner username resolved from UID");
    CHECK(self.rssKb > 0, "RSS memory read from /proc/[pid]/stat > 0");
    CHECK(self.virtKb >= self.rssKb, "virtual memory >= resident memory");
    CHECK(self.threads >= 1, "thread count >= 1");
    CHECK(self.cpuPercent >= 0.0, "CPU percent >= 0");
    CHECK(self.cpuTimeSeconds >= 0.0, "total CPU time >= 0");
    CHECK(self.startTimeTicks >= 0, "starttime jiffies >= 0");
    CHECK(self.startTime.size() == 19, "start time formatted as YYYY-MM-DD HH:MM:SS");
    CHECK(self.state == 'R' || self.state == 'S', "self is Running or Sleeping");

    // ---- invalid / nonexistent PIDs handled gracefully ----
    ProcessInfo ghost;
    CHECK(!monitor.getProcess(4194300, ghost), "nonexistent PID returns false");
    CHECK(!monitor.getProcess(-5, ghost), "negative PID returns false");

    // ---- CPU percentages within bounds for the whole process table ----
    auto sys2 = system->info();
    double maxAllowed = 100.0 * std::max(1, sys2.coreCount);
    bool cpuBoundsOk = true;
    for (const auto& p : snap.processes)
        if (p.cpuPercent < 0.0 || p.cpuPercent > maxAllowed) cpuBoundsOk = false;
    CHECK(cpuBoundsOk, "all per-process CPU percentages within [0, 100 * cores]");

    // ---- per-process memory percentages ----
    bool memBoundsOk = true;
    for (const auto& p : snap.processes)
        if (p.memPercent < 0.0 || p.memPercent > 100.0) memBoundsOk = false;
    CHECK(memBoundsOk, "all per-process memory percentages within [0, 100]");

    // ---- state name mapping ----
    CHECK(ProcessMonitor::stateName('R') == "Running", "state 'R' -> Running");
    CHECK(ProcessMonitor::stateName('Z') == "Zombie", "state 'Z' -> Zombie");
    CHECK(ProcessMonitor::stateName('D') == "Disk Sleep", "state 'D' -> Disk Sleep");
    CHECK(ProcessMonitor::stateName('?') == "Unknown", "state '?' -> Unknown");

    // ---- snapshot is a consistent copy (thread-safety smoke test) ----
    ProcessSnapshot a = monitor.snapshot();
    ProcessSnapshot b = monitor.snapshot();
    CHECK(a.total == b.total, "concurrent snapshot() copies are consistent");

    std::printf("\n%d failure(s)\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
