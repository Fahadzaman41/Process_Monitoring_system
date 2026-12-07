# Project Report

## Process Monitoring Dashboard — A Linux-Based Web Application for Monitoring Running Processes and System Resource Usage

**Course:** Operating Systems · **Type:** Semester project
**Platform:** Ubuntu / Debian / WSL2 Linux · **Backend language:** C++17
**Deliverable:** complete, runnable source tree with build system, tests and
documentation

---

## Abstract

This project delivers a complete, production-quality web application that
monitors **real Linux processes and system resources** and presents them in a
modern, responsive dashboard. A **C++17 backend** reads the kernel's `/proc`
virtual filesystem and POSIX APIs once per second, computes CPU, memory and
per-process statistics with the same delta techniques used by `top`, persists
monitoring snapshots in **SQLite**, and exposes seventeen REST endpoints
through a self-contained, thread-pooled HTTP server built on POSIX sockets.
A Chrome front end (HTML5, CSS3, ES6, Bootstrap 5, Chart.js) renders eight
live statistic cards, five charts, a searchable/sortable/paginated process
table, per-process detail views, an interactive process tree, time-filtered
monitoring history with CSV export, and application settings. Process
termination is implemented as a validated, CSRF-guarded pipeline that only
ever issues `kill(pid, SIGTERM)` and refuses init, kernel threads, protected
names and cross-user targets. The system was verified with 26 unit-test
assertions, a 77-check end-to-end API suite (all passing), an
AddressSanitizer campaign that surfaced and eliminated two genuine
concurrency/ordering defects, and headless-browser verification of every page
on desktop and mobile viewports. The project demonstrates, in real running
code: the `/proc` filesystem, process states, CPU scheduling and jiffy
accounting, memory accounting, parent–child process relationships, signals
and permission semantics, socket programming, multithreading and
synchronization.

---

## 1. Introduction

### 1.1 Motivation

Every operating-systems course teaches processes, scheduling, memory and the
kernel interface — usually through toy programs. This project applies those
concepts end-to-end: the dashboard *is* a consumer of the very kernel
mechanisms the course describes. Watching `SIGSTOP` turn a row *Stopped*,
seeing a fork chain in the process tree, or correlating a Chrome tab with a
CPU spike in the history chart makes the theory tangible.

### 1.2 Problem statement

Build a locally running web application that:

1. lists and classifies all processes of the running Linux system in real
   time (PID, user, state, CPU, memory, parent, start time, command line);
2. computes overall and per-core CPU utilization, memory utilization and
   disk usage from the kernel, not from simulations;
3. visualizes the parent–child process hierarchy and allows inspection of
   any process;
4. stores monitoring history with a controlled sampling interval and exports
   it as CSV;
5. terminates processes **safely** (confirmation, validation, protected
   processes, no shell execution);
6. exposes everything as a clean JSON REST API consumable by a Chrome
   front end, with correct status codes and error handling;
7. builds reproducibly with CMake on Ubuntu/WSL2 with minimal dependencies.

### 1.3 Scope and non-goals

In scope: single-host monitoring through `/proc`, one concurrent writer
(server-side sampling), Chrome as the client. Out of scope: remote
multi-host aggregation, authentication/multi-tenancy (the server binds to
localhost only), per-thread (`/proc/[pid]/task`) views — all listed as future
work.

---

## 2. Background: operating-system concepts used

**The /proc filesystem.** Linux synthesizes a filesystem in memory that
exposes kernel data structures as files. Process facts live under
`/proc/[pid]/{stat,status,statm,cmdline,exe,fd}`; system facts in
`/proc/stat`, `/proc/meminfo`, `/proc/loadavg`, `/proc/uptime`,
`/proc/cpuinfo`, `/proc/self/mounts`. Reading them is plain file I/O — no
special interface, no root required for one's own processes.

**Process states.** The kernel encodes task state as a letter (`R` running,
`S` interruptible sleep, `D` uninterruptible sleep, `T` stopped, `Z` zombie,
`I` idle kernel thread), mapped by this project to the classic
ready/running/blocked/suspended/terminated model.

**CPU accounting.** The kernel charges time in **jiffies** (frequency `HZ`,
obtained via `sysconf(_SC_CLK_TCK)`). `/proc/stat` aggregates per-CPU counters
(user, nice, system, idle, iowait, irq, softirq, steal); `/proc/[pid]/stat`
accumulates `utime`/`stime` per task. Utilization is the *delta* between two
reads — the technique `top` uses.

**Memory accounting.** `MemTotal`, `MemFree`, `MemAvailable`, buffers, caches
and swap come from `/proc/meminfo`; per process, `rss` (resident pages) and
`vsize` (virtual bytes) come from `/proc/[pid]/stat`.

**Signals and permissions.** `kill(pid, SIGTERM)` requests termination; the
kernel permits it only between matching UIDs (or from root), else `EPERM`;
`ESRCH` signals a missing target. SIGTERM can be caught, which is why it is
the polite choice over SIGKILL.

**Sockets and threads.** A TCP server is
`socket → bind → listen → accept`, with `poll()` allowing signal-safe
shutdown. Concurrency is provided by pthreads (`std::thread`) with mutexes
and condition variables protecting shared state.

**SQLite.** An embedded, zero-admin SQL database in one file; its C API and
WAL journaling allow concurrent readers with a single writer — exactly this
application's pattern.

---

## 3. Requirements analysis

### 3.1 Functional requirements (from the project brief)

| ID | Requirement | Where implemented |
|---|---|---|
| F1 | Dashboard with 8 statistic cards from real OS data | `ApiRoutes::dashboard`, `index.html` |
| F2 | 5 dashboard charts (CPU history, RAM history, state distribution, top-5 CPU, top-5 memory) | `dashboard.js` + 1 Hz ring buffer |
| F3 | Sidebar navigation with 8 working pages | `common.js` + static router |
| F4 | Process table with 10 columns, search, sort, filter, pagination, refresh | `ApiRoutes::processList` |
| F5 | Safe process termination (SIGTERM, confirmation, validation, permissions, protected list, no shell) | `ProcessManager::terminate` |
| F6 | CPU monitoring incl. per-core and history | `SystemMonitor::update` |
| F7 | Memory monitoring (total/used/available/free/percent) | `SystemMonitor::refreshMemoryLocked` |
| F8 | Process monitoring from `/proc/[pid]/*` incl. threads, start time, handling of vanished/reused PIDs | `ProcessMonitor` |
| F9 | Disk monitoring via `statvfs()` | `SystemMonitor::refreshDisksLocked` |
| F10 | System info (distro, kernel, hostname, CPU model, cores, uptime) | `SystemMonitor::refreshInfoLocked` |
| F11 | Interactive process tree (expand/collapse, select, details, missing parents) | `ApiRoutes::processTree` + `process_tree.js` |
| F12 | Resources page with live CPU/RAM/disk + history | `resources.js` |
| F13 | SQLite history (timestamp, CPU, RAM, total/running/sleeping) with date filters, clear + CSV export | `DatabaseManager`, `history.js` |
| F14 | REST API with the 13 suggested routes (implemented as 17 endpoints incl. health/system/export) | `ApiRoutes::registerAll` |
| F15 | Database schema `monitoring_history` + `application_settings`, auto-initialized | `DatabaseManager::open` |
| F16 | Background monitoring thread, configurable interval, thread-safe, graceful shutdown | `MonitorService` |
| F17 | Security requirements (input validation, CSRF, no shell, non-root) | `HttpServer`, `ApiRoutes::csrfOk`, `main.cpp` |
| F18 | CMake build finding SQLite, compiling all sources, copying assets | `CMakeLists.txt` |

### 3.2 Non-functional requirements

* **Performance:** API responses served from in-memory caches (no blocking
  `/proc` scans on the request path); process scan of hundreds of processes
  completes in a few milliseconds.
* **Robustness:** vanished processes, malformed lines, dead filesystems and
  missing files are skipped or mapped to error responses — the server never
  crashes on incomplete data (validated by 15 days-equivalent of sampling in
  testing).
* **Security:** localhost bind, CSRF guard, strict PID validation, protected
  process list, no shell, root refusal.
* **Usability:** premium dark theme, responsive layout (375 px → desktop),
  loading spinners, toasts, sticky action column, offline-capable (vendored
  libraries).
* **Maintainability:** one module per concern, header/implementation pairs,
  documented interfaces, 26-assertion unit suite.

---

## 4. System architecture

### 4.1 Overview

Three tiers on one machine:

1. **Client tier** — Chrome, pure static assets, Fetch polling.
2. **Application tier** — one C++17 process with 10 threads: the main accept
   loop, 8 pool workers, one MonitorService sampler.
3. **Data tier** — the Linux kernel (`/proc`, syscalls) and one SQLite file.

The component diagram is in `docs/diagrams/architecture.png`; the data-flow
narrative in `docs/architecture.md`.

### 4.2 Module decomposition

| Module (header/source) | Responsibility | Key design point |
|---|---|---|
| `HttpServer` | HTTP/1.1 on POSIX sockets, router, thread pool, static files | `poll()`-wrapped accept for graceful shutdown; `{param}` routes |
| `Json` (header-only) | JSON writer + parser | order-preserving objects, no third-party dependency |
| `Utils` | file/string/time/filesystem helpers | used by every module |
| `Config` | CLI parsing, web-root and database discovery | runs from project root *or* build dir |
| `SystemMonitor` | CPU/mem/disk/system identity | delta method with 250 ms first-sample settle |
| `ProcessMonitor` | `/proc/[pid]` scanning, CPU deltas, PID-reuse guard | whole-scan locking (race fixed during testing) |
| `ProcessManager` | safe SIGTERM pipeline | 7 validation steps before any signal |
| `DatabaseManager` | SQLite persistence | WAL, prepared statements, auto-prune |
| `MonitorService` | background 1 Hz sampler | re-reads interval from DB every cycle |
| `ApiRoutes` | 17 endpoints + CSRF + validation + static serving | handlers are pure functions of the request |

### 4.3 Threading and synchronization

| Shared state | Protection |
|---|---|
| SystemMonitor caches | mutex, short critical sections |
| ProcessMonitor cache + previous ticks | mutex held for the entire scan |
| live ring buffer | dedicated mutex |
| SQLite connection | mutex + WAL + busy timeout |
| connection queue | mutex + condition variable |
| shutdown flag | `std::atomic<bool>` + `sig_atomic_t` |

**Graceful shutdown path:** SIGINT/SIGTERM → handler sets flags → accept loop
exits within 500 ms → workers drain current connections → monitor thread
joins → database closed → `Shutdown complete.` printed.

### 4.4 Frontend architecture

Eight HTML templates share `common.js` (sidebar/topbar construction, fetch
wrapper with CSRF header, formatting, toasts, Chart.js dark theme, auto-
refresh helper). Each page has one JS file. All libraries are vendored under
`static/lib/` so the UI works without internet access.

---

## 5. Design decisions and trade-offs

| Decision | Alternatives considered | Rationale |
|---|---|---|
| Own POSIX HTTP server | Crow, Boost.Beast, cpp-httplib | zero build-time downloads; teaches sockets/threads; isolated interface makes swapping trivial |
| Caching + 1 Hz sampler instead of per-request `/proc` scans | scan on every request | request latency stays flat; consistent snapshots; history writes bounded by `sample_interval_sec` |
| Delta-based CPU% with 250 ms first settle | instantaneous load estimate | delta is the only correct method for cumulative counters; settle gives a meaningful first value |
| `kill(pid, SIGTERM)` only | SIGKILL option, command execution | safest possible primitive; handlers can clean up; no injection surface |
| SQLite with WAL | in-memory ring only, or a server DB | persistence across restarts + concurrent reads; single-file deployment |
| Epoch-seconds timestamps | ISO strings | trivial filtering, sorting, CSV compatibility |
| Vendored frontend libraries | CDN links | works fully offline (WSL/lab machines) |
| Settings as key/value TEXT rows | typed config table | new settings need no schema migration |

---

## 6. Implementation highlights

### 6.1 Parsing `/proc/[pid]/stat` safely

The `comm` field may contain spaces and parentheses, so the parser splits on
the **last** `)` and indexes the remaining tokens from `state` (0) to `rss`
(21). Files that shrink under the reader (process exits mid-scan) yield
short reads that are skipped.

### 6.2 PID-reuse detection

Each cached previous sample stores the process' `starttime` field; a mismatch
means the kernel recycled the PID and the old delta window is discarded. This
prevents absurd CPU% values on busy systems with short-lived PIDs.

### 6.3 Disk enumeration

`/proc/self/mounts` is parsed; pseudo filesystems (proc, sysfs, cgroup,
tmpfs, overlay, …) are filtered while `/` is always retained; mount points
are de-duplicated and measured with `statvfs()`. The UI adapts units from GB
to EB because cloud filesystems legitimately report petabyte-scale totals.

### 6.4 Safe-termination pipeline

Seven ordered checks (PID bounds → self/parent → existence → kernel thread →
protected name → permission pre-check → SIGTERM) with kernel `errno` mapped
to HTTP 400/403/404 — each refused case is covered by an automated test.

### 6.5 Frontend polish

Sticky Actions column in horizontally scrolling tables; ellipsized device
names; adaptive byte units; number tabular alignment; toasts for every
mutating action; confirmation dialogs for termination and history deletion;
loading spinners and retryable error blocks when the backend is unreachable.

---

## 7. Database design

Two tables created automatically on first start (full treatment in
`docs/database_design.md`, ER diagram in `docs/diagrams/er_diagram.png`):

```
monitoring_history(id PK, timestamp, cpu_usage, memory_usage,
                   total_processes, running_processes, sleeping_processes)
   + index on timestamp, pruned to newest 50,000 rows

application_settings(id PK, setting_name UNIQUE, setting_value)
   seeded with sample_interval_sec=10, history_enabled=1,
   frontend_refresh_ms=2000, protected_processes=init,systemd,kthreadd,
   sshd,cron,dbus-daemon,getty
```

`WAL` journaling lets the history reader (API) and writer (monitor thread)
work concurrently without blocking.

## 8. API design

Seventeen endpoints cover reads (dashboard, processes, resources, tree,
history, settings, health), writes (terminate, settings) and deletes
(history). Conventions: JSON envelope `{ok, ...}`, correct status codes
(200/400/403/404/405/500), CSRF header + same-origin check on all writes,
bounded request sizes, full examples in `docs/api_documentation.md`.

---

## 9. Testing and verification

Complete methodology and per-check results in `docs/testing_report.md`;
summary:

| Level | Result |
|---|---|
| Unit tests (2 suites, CTest) | 26 assertions, 0 failures |
| End-to-end API suite (77 checks) | 77 passed, 0 failed |
| AddressSanitizer/UBSan campaign | 0 reports after fixes |
| Browser verification (8 pages, desktop + 375 px) | 0 console errors |
| Build with `-Wall -Wextra` | 0 warnings |

Notable defects found and fixed *by* the testing campaign:

1. **Data race in the process scanner** (API-triggered fresh scan racing the
   background scan corrupted the previous-tick map → segfault). Fixed by
   holding the scan lock for the whole operation.
2. **Invalid sort comparator** (`ascending ? a<b : !(a<b)` returns true for
   equal elements in both directions — no strict weak ordering) →
   `std::sort` read past the vector (ASan heap overflow). Fixed by comparing
   in the requested direction.
3. Root-path routing (`/` → 404) and native-button styling leaks — found by
   the browser pass, fixed immediately.

## 10. Results

On the test machine (2 vCPU, 4 GB RAM, Debian 13):

* Server start → first meaningful dashboard: **< 2 s**
* Idle CPU overhead of the backend: **≈ 0.5 %** (one 1 Hz sampler + 8 idle
  workers)
* `/api/dashboard` response time: **~1 ms** (served from caches)
* `/api/processes` with 200 rows/page: **~2–4 ms** including JSON build
* History sampling at default 10 s: ~8.6 k rows/day ≈ 1.5 MB/day, auto-pruned
* Binary size ≈ 530 KB; build time ≈ 20 s on 2 cores

All spec'd features work end-to-end in Chrome at `http://127.0.0.1:8080`
(see screenshots captured during verification: dashboard, process table,
resources, details, tree, history, settings).

## 11. Limitations

* Single-host: no remote agents / aggregation.
* CPU% granularity is bounded by the sampler (1 s); sub-second spikes are
  smoothed out.
* Process enumeration sees only processes the server user may read (kernel
  hides others under `hidepid`).
* No authentication — by design the server binds to 127.0.0.1 only; exposing
  it to a network would require auth first.
* Termination is SIGTERM-only; SIGKILL escalation is intentionally absent.

## 12. Future work

1. Per-thread view via `/proc/[pid]/task/[tid]/stat`.
2. Optional authentication (session tokens) for LAN deployments.
3. WebSocket push instead of polling for lower latency.
4. Process priority control (`renice`) behind the same safety pipeline.
5. Alerting (e.g. notify when CPU% > N for M minutes) using the existing
   history table.

## 13. Conclusion

The project set out to prove that the concepts of an Operating Systems course
— the `/proc` interface, process states, scheduling accounting, memory
hierarchies, parent–child relationships, signals and permissions, sockets and
threads — are sufficient to build a *complete, real application*. The result
is a zero-dependency C++17 backend, a polished responsive dashboard, a
verified persistence layer, and a test campaign rigorous enough to catch two
genuine concurrency defects before delivery. Every requirement of the brief
is implemented, tested and documented; the application builds with three
commands and runs with one.

## 14. References

1. Linux man-pages project — `proc(5)`, `statvfs(3)`, `kill(2)`, `socket(2)`,
   `poll(2)`, `sysconf(3)`, `signal(7)`.
2. Abraham Silberschatz, Peter B. Galvin, Greg Gagne — *Operating System
   Concepts* (10th ed.): process management, scheduling, memory, sync.
3. Andrew S. Tanenbaum — *Modern Operating Systems* (4th ed.).
4. Robert Love — *Linux Kernel Development* (3rd ed.): task states, the
   scheduler, `/proc`.
5. SQLite documentation — https://www.sqlite.org/docs.html (C API, WAL).
6. Chart.js documentation — https://www.chartjs.org/docs/
7. Bootstrap 5 documentation — https://getbootstrap.com/docs/5.3/
8. CMake documentation — https://cmake.org/cmake/help/latest/

## 15. Appendix: artifact map

| Artifact | Location |
|---|---|
| Build definition | `CMakeLists.txt` |
| Backend sources | `main.cpp`, `src/*.cpp`, `include/*.h` |
| Frontend | `templates/*.html`, `static/css`, `static/js`, `static/lib` |
| Unit tests | `tests/test_system_monitor.cpp`, `tests/test_process_monitor.cpp` |
| End-to-end suite | `tests/test_api.sh` |
| Architecture diagram | `docs/diagrams/architecture.png` (+ `.dot`) |
| ER diagram | `docs/diagrams/er_diagram.png` (+ `.dot`) |
| Installation guide | `docs/installation.md` |
| User manual | `docs/user_manual.md` |
| API documentation | `docs/api_documentation.md` |
| OS-concepts mapping | `docs/os_concepts.md` |
| Viva preparation | `docs/viva_questions.md` |
| Testing report | `docs/testing_report.md` |
