# Operating Systems Concepts Demonstrated

This project is deliberately designed so that almost every major topic of an
Operating Systems course is visible in real, running code. Each section below
names the concept, the exact place in the code where it appears, and what to
say about it in a demo or viva.

---

## 1. The `/proc` filesystem (virtual / pseudo filesystem)

**Concept.** `/proc` is a *virtual filesystem* provided by the Linux kernel:
its files do not live on disk; they are generated on the fly when read and
expose kernel data structures (process table, memory statistics, CPU
counters, mounts).

**In this project.** The entire backend is a `/proc` client:

| File | Used for | Code |
|---|---|---|
| `/proc/stat` (`cpu`, `cpuN`, `btime`) | CPU utilization deltas, boot epoch | `SystemMonitor::update()` |
| `/proc/meminfo` | MemTotal / MemAvailable / buffers / cached / swap | `SystemMonitor::refreshMemoryLocked()` |
| `/proc/[pid]/stat` | state, PPID, utime/stime, threads, starttime, vsize, rss | `ProcessMonitor::readProc()` |
| `/proc/[pid]/status` | real UID | `ProcessMonitor::readProc()` |
| `/proc/[pid]/cmdline` | command line (NUL-separated argv) | `ProcessMonitor::readProc()` |
| `/proc/[pid]/exe` | executable path (`readlink`) | `ProcessMonitor::readProc()` |
| `/proc/[pid]/fd` | open file descriptor count | `ProcessMonitor::countOpenFds()` |
| `/proc/self/mounts` | real filesystems for `statvfs()` | `SystemMonitor::refreshDisksLocked()` |
| `/proc/loadavg`, `/proc/uptime` | load averages, uptime | `SystemMonitor::refreshInfoLocked()` |

**Viva point:** reading a process' data is just file I/O — no special syscall
is needed — and the kernel formats it on demand, which is why file sizes show
as 0 bytes (`ls -l /proc/stat`) while `cat` returns content.

## 2. Process management & process description

**Concept.** The kernel represents each process with a `task_struct`; user
space observes it via PIDs, parent PIDs and `/proc`. Processes are created
with `fork()`/`clone()` and terminated by signals followed by reaping
(`wait()`).

**In this project.**

* The process table page is a live rendering of the kernel's process list —
  every entry was created by some ancestor's `fork/exec`.
* **SIGTERM delivery** (`ProcessManager::terminate`) demonstrates signal-based
  termination: the default action of SIGTERM terminates the target; a target
  may install a handler and exit cleanly (that is why SIGTERM, not SIGKILL, is
  the polite choice).
* **Zombie processes** (state `Z`) appear in the UI when a parent has not yet
  `wait()`ed for a dead child — the dashboard shows them in the state doughnut.
* **Orphan handling** in the process tree: when a parent dies, children are
  re-parented (to init or a subreaper). Orphaned nodes are surfaced at the
  root with an `orphan` chip, reproducing the kernel's reparenting behavior
  visually.

## 3. Process states (5-state model)

**Concept.** The classic model: New → Ready ↔ Running → Terminated, plus
Blocked/Waiting. Linux encodes the state as a letter in `/proc/[pid]/stat`:

| Letter | Linux name | Classic model |
|---|---|---|
| `R` | Running | Running (or ready — on the run queue) |
| `S` | Sleeping (interruptible) | Blocked, wakes on signals |
| `D` | Disk sleep (uninterruptible) | Blocked, does **not** wake on signals (usually direct I/O) |
| `T` / `t` | Stopped / tracing | Suspended (SIGSTOP/debugger) |
| `Z` | Zombie | Terminated, not yet reaped |
| `I` | Idle (kernel thread) | kernel-internal idle loop |

**In this project.** `ProcessMonitor::stateName()` maps every letter to a
readable name and color badge; the dashboard's state card and doughnut chart
are a live histogram of the kernel's process-state field. The Settings page
and state filter let you watch state transitions live (e.g. `kill -STOP` a
process and see it become *Stopped*).

## 4. CPU scheduling & time accounting

**Concept.** The Linux CFS/EEVDF scheduler multiplexes CPUs across runnable
tasks; accounting happens in **jiffies** per CPU (user/nice/system/idle/
iowait/irq/softirq/steal columns of `/proc/stat`), and each task accumulates
`utime`/`stime` in `/proc/[pid]/stat`. The **nice value** (-20…19) biases
CPU share; **load average** is an exponential moving average of runnable +
uninterruptible tasks.

**In this project.**

* Overall & per-core CPU% = `Δbusy / Δtotal` between two `/proc/stat` reads —
  exactly the calculation `top` performs (`SystemMonitor::update()`).
* Per-process CPU% = `Δ(utime+stime) / (HZ × Δwall) × 100`, clamped to
  `100 × nCores` (`ProcessMonitor::cpuDeltaPercent()`). The dashboard shows a
  bursty process racing to 100 % and a quiet one at 0 %.
* `nice` and `priority` (20 − nice) are shown on the Process Details page;
  changing niceness with `renice` is immediately visible in the priority
  field.
* Load averages (1/5/15 min) are displayed on Dashboard and Resources pages.

## 5. Memory management

**Concept.** Virtual memory gives every process its own address space; the
kernel accounts resident pages (RSS), swapped pages and global memory in
`/proc/meminfo`. `MemAvailable` (≈ free + reclaimable page cache − shmem) is
the modern estimate of "how much can be allocated without swapping".

**In this project.**

* Per process: **RSS** (`rss` field of `stat` × page size, i.e. `statm`
  semantics) vs **virtual size** (`vsize`) — the Details page shows both and
  the test suite asserts `virt ≥ rss`.
* System-wide: total / used (`MemTotal − MemAvailable`, the `free(1)`
  convention) / available / free / buffers / cached / swap — all parsed from
  `/proc/meminfo` and rendered as a doughnut + breakdown list.
* The history table stores the memory percentage over time, so you can
  correlate allocations (e.g. starting a big program) with the recorded
  curve.

## 6. Parent–child process relationships

**Concept.** Every process has the PPID of the process that forked it; the
set of PPID edges forms a forest rooted at PID 1 (init/systemd).

**In this project.** The Process Tree page reconstructs that forest in the
backend (`ApiRoutes::processTree`): children are grouped by PPID, roots are
processes whose parent is missing (orphan adoption), cycles are cut at depth
64, and the UI renders expandable nodes with live CPU/memory per node. Click
`bash` in a tree and you can literally see the shells you started and their
children.

## 7. Interprocess signals & permissions

**Concept.** Signals are the kernel's asynchronous notification mechanism;
`kill(pid, sig)` sends one. Deliverability is governed by **permission
rules**: a signal may be sent if sender and target have the same real/effective
UID, or the sender is root; otherwise `kill()` fails with `EPERM`. `ESRCH`
means the target does not exist.

**In this project.** `ProcessManager::terminate()` implements exactly these
semantics and maps `EPERM`/`ESRCH` to HTTP 403/404 with explanatory messages.
The test suite terminates a sacrificial `sleep` (200 OK) and refuses PID 1,
`kthreadd`, the dashboard itself and nonexistent PIDs (403/404) — permission
checks demonstrated live.

## 8. Processes vs threads

**Concept.** On Linux, threads are tasks sharing the address space (CLONE_VM);
each thread has its own TID but they share the PID (TGID).

**In this project.** The **Threads** column/detail field comes from the
`num_threads` field of `/proc/[pid]/stat`. In the demo, Chrome or a JVM
easily shows 40+ threads inside one PID — each visible as a separate
`/proc/[pid]/task/[tid]` entry.

## 9. Filesystems & storage

**Concept.** Linux composes many filesystems (VFS). `statvfs(path)` reports
capacity per mounted filesystem; pseudo-filesystems (proc, sysfs, cgroup…)
have no real blocks.

**In this project.** `/proc/self/mounts` is parsed, pseudo filesystems are
filtered, `/` is always kept (even when it is an overlay), and every real
mount is measured with `statvfs()` → total / used / available / utilization
bar on the Resources page.

## 10. System calls, user/kernel mode and sockets

**Concept.** User programs enter the kernel through syscalls. Networking is
syscall-driven: `socket() → bind() → listen() → accept() → recv/send`.

**In this project.** The web server is built **directly on POSIX sockets** —
no framework hides the mechanics:

* `socket(AF_INET, SOCK_STREAM)` + `bind` to 127.0.0.1 + `listen(64)`
* `poll()` with 500 ms timeout around `accept()` (keeps the loop
  signal-interruptible → graceful Ctrl+C shutdown)
* one worker pool (pthreads via `std::thread`) handling connections
  concurrently — the classic bounded-thread-pool server pattern
* `SO_REUSEADDR`, socket send/receive timeouts, `MSG_NOSIGNAL` on writes
* other syscalls in active use: `sysconf(_SC_CLK_TCK/_SC_PAGESIZE/
  _SC_NPROCESSORS_ONLN)`, `uname()`, `gethostname()`, `statvfs()`, `kill()`,
  `readlink()`, `opendir()`, `localtime_r()`, `clock_gettime()`.

**Viva point:** concurrency inside one process is shown by the monitor thread
+ 8 worker threads sharing mutex-protected caches; the app also demonstrates
why `SIGHUP`-free detached daemons use `nohup`/`setsid`.

## 11. Kernel timing: HZ, jiffies and epoch time

**Concept.** The kernel increments counters in jiffies (`HZ`, typically 100 on
x86_64). CPU times in `/proc` are *jiffies*, so seconds = jiffies / HZ.
`btime` in `/proc/stat` is the boot time as a Unix epoch.

**In this project.** `HZ` is queried with `sysconf(_SC_CLK_TCK)` (never
hard-coded); per-process CPU seconds, CPU % and the **start time**
(`btime + starttime/HZ` → `localtime_r` → `YYYY-MM-DD HH:MM:SS`) all derive
from it. PID-reuse detection compares `starttime` between samples — if a new
process occupies a recycled PID, its start time differs and the old delta
window is discarded instead of producing a nonsense CPU%.

## 12. Race conditions & synchronization (applied OS theory)

**Concept.** Shared mutable state accessed by multiple threads needs mutual
exclusion; iterators into containers invalidated by another thread cause
undefined behavior.

**In this project** (all found/fixed during testing — see
`testing_report.md`):

* The process cache and the previous-tick map are mutated by both the
  background thread and API-triggered `fresh=1` scans → the **whole scan runs
  under one mutex**.
* The live chart ring buffer has its own mutex.
* The SQLite handle is serialized by a mutex on top of WAL mode.
* The connection queue is a mutex + condition-variable bounded producer/
  consumer.
* A subtle **strict-weak-ordering violation** in a descending `std::sort`
  comparator (returned `true` for equal elements) made introsort run past the
  array — AddressSanitizer caught the heap overflow, and the comparator was
  rewritten to compare in the requested direction. A perfect viva anecdote:
  "a comparator must be irreflexive, or `std::sort` corrupts memory."

---

## Summary matrix

| OS topic | Where to point during the demo |
|---|---|
| `/proc` virtual filesystem | every number on the dashboard |
| Process table & PIDs | Running Processes page |
| Process states (R/S/D/T/Z/I) | state badges + doughnut chart |
| fork/parent-child | Process Tree page |
| Signals & permissions | Terminate button + 403/404 responses |
| CPU scheduling / jiffies / nice | CPU cards, per-core tiles, priority field |
| Load average | Dashboard / Resources "Load Average" |
| Virtual memory, RSS vs VSZ, MemAvailable | Details page + Memory breakdown |
| Filesystems / statvfs | Disk Utilization table |
| Sockets, threads, poll, graceful shutdown | HttpServer source + Ctrl+C behavior |
| Synchronization & races | mutex design + the ASan sort story |
| Databases / persistence | SQLite history + settings |
