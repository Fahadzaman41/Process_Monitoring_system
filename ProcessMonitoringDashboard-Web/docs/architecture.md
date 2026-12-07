# System Architecture

## 1. High-level view

The application is a classic three-tier system running entirely on one Linux
machine:

```
┌──────────────────────────────────────────────────────────────────────┐
│  TIER 1 — Client (Google Chrome)                                     │
│  HTML5 + CSS3 + ES6 · Bootstrap 5 · Chart.js · Lucide · Fetch API    │
│  8 pages, each polling the REST API every frontend_refresh_ms        │
└──────────────────────────────┬───────────────────────────────────────┘
                               │ HTTP/1.1 on 127.0.0.1:8080
┌──────────────────────────────▼───────────────────────────────────────┐
│  TIER 2 — C++17 backend  (single process, 10+ threads)               │
│                                                                      │
│  HttpServer ─── thread pool (8 workers) ─── ApiRoutes (17 endpoints) │
│       │ accept()/poll() loop               │                         │
│       │                                    ├─► static files          │
│       │                                    ├─► SystemMonitor         │
│       │                                    ├─► ProcessMonitor        │
│       │                                    ├─► ProcessManager        │
│       │                                    └─► DatabaseManager       │
│                                                                      │
│  MonitorService (own thread, 1 Hz):                                  │
│      SystemMonitor::update() → ProcessMonitor::scan() (every 2 s)    │
│      → live ring buffer (charts) → SQLite snapshot (interval config) │
└───────────────┬─────────────────────────────────┬────────────────────┘
                │                                 │
┌───────────────▼────────────────┐   ┌────────────▼──────────────────┐
│  TIER 3a — Linux /proc + POSIX │   │  TIER 3b — SQLite database    │
│  /proc/stat  /proc/meminfo     │   │  database/monitoring.db       │
│  /proc/[pid]/*  /proc/mounts   │   │  monitoring_history           │
│  statvfs() kill() uname()      │   │  application_settings         │
└────────────────────────────────┘   └───────────────────────────────┘
```

A rendered component diagram is in
[`diagrams/architecture.png`](diagrams/architecture.png)
(Graphviz source: [`diagrams/architecture.dot`](diagrams/architecture.dot)).

## 2. Modules

### 2.1 HttpServer (`include/HttpServer.h`, `src/HttpServer.cpp`)

The project's own lightweight HTTP/1.1 framework on POSIX sockets:

* **Accept loop** in the main thread using `poll()` with a 500 ms timeout so
  `SIGINT`/`SIGTERM` are noticed within half a second (graceful shutdown).
* **Thread pool** of 8 workers fed from a mutex-protected queue — slow clients
  never block the accept loop or each other.
* Request parsing: request line, case-insensitive headers, Content-Length
  bodies (≤ 256 KB), URL-decoding, query-string parsing.
* **Router** with `{param}` captures (`/api/processes/{pid}/terminate`).
* Fallback **static handler** for the frontend with MIME mapping and
  traversal protection.
* Response serialization with security headers (`X-Content-Type-Options`,
  `X-Frame-Options`, per-type `Cache-Control`).

*Why not Crow?* The brief allows "another lightweight C++ HTTP framework";
the self-contained server keeps the build at zero external dependencies
(beyond libsqlite3) and demonstrates socket/accept/thread-pool mechanics
central to an OS course. Interfaces are small enough that swapping Crow in
later touches only `main.cpp` and `CMakeLists.txt`.

### 2.2 SystemMonitor (`src/SystemMonitor.cpp`)

* **CPU:** reads `/proc/stat` (aggregate `cpu` + `cpuN` lines). Utilization =
  `100 × Δbusy / Δtotal` between two samples, where
  `busy = total − (idle + iowait)`. The same delta technique `top` uses. The
  very first update re-samples after 250 ms so a meaningful percentage exists
  immediately. Per-core percentages are computed identically.
* **Memory:** `/proc/meminfo` → `MemTotal`, `MemFree`, `MemAvailable`,
  `Buffers`, `Cached`, `SReclaimable`, `Shmem`, `SwapTotal/SwapFree`.
  `used = MemTotal − MemAvailable` (the same convention as `free -m`).
* **Disks:** parses `/proc/self/mounts`, filters pseudo filesystems, dedupes
  mount points, always keeps `/`, measures with **`statvfs()`**
  (total/used/available/percent). Refreshed every 10 s.
* **Identity:** `uname()`, `gethostname()`, `/etc/os-release` (`PRETTY_NAME`),
  `/proc/cpuinfo` (`model name`), `/proc/uptime`, `/proc/loadavg`, and
  `btime` from `/proc/stat` for the boot epoch.

All getters are mutex-protected; `update()` is cheap enough to run at 1 Hz.

### 2.3 ProcessMonitor (`src/ProcessMonitor.cpp`)

* Scans every numeric entry of `/proc` (via `opendir`/`readdir`).
* For each PID parses **`/proc/[pid]/stat`** — the comm field may contain
  spaces/parentheses, so parsing tokenizes *after the last `)`*
  (`state, ppid, utime, stime, priority, nice, num_threads, starttime, vsize,
  rss`).
* **Per-process CPU %** = `Δ(utime+stime) / (HZ × Δwall) × 100`, clamped to
  `100 × nCores`. The previous sample is stored per PID and **PID reuse is
  detected by comparing the start-time field** (a reused PID restarts its
  delta window instead of producing garbage).
* **`/proc/[pid]/status`** → real UID → username (cached `/etc/passwd` +
  `getpwuid_r` fallback).
* **`/proc/[pid]/cmdline`** → NUL-separated arguments joined for display
  (empty = kernel thread). **`/proc/[pid]/exe`** readlink → executable.
* Start time = `btime + starttime/HZ` → `YYYY-MM-DD HH:MM:SS`.
* Handles vanished processes gracefully (mid-scan ENOENT → skipped), counts
  state buckets (running/sleeping/stopped/zombie/idle/other) and sorts by PID.
* **Thread safety:** the whole scan runs under `mutex_`; the API's
  `fresh=1` scan and the background scan therefore serialize correctly
  (a data race here was found by ASan during testing and fixed).

### 2.4 ProcessManager (`src/ProcessManager.cpp`)

Safe termination pipeline — every rule runs *before* any signal is sent:

1. `pid ≤ 1` → refuse (init/systemd).
2. `pid == getpid()` / `pid == getppid()` → refuse (self / launcher).
3. Read the process fresh from `/proc`; missing → 404.
4. Kernel thread (empty cmdline, ppid ≤ 2) → refuse.
5. Name on the configurable protected list (SQLite setting) → refuse.
6. `kill(pid, 0)` pre-check → map `EPERM`→403, `ESRCH`→404.
7. `kill(pid, SIGTERM)` → success message; kernel errno mapped to HTTP codes.

No `system()` / `popen()` / shell exists anywhere in the codebase — command
injection is impossible by construction.

### 2.5 DatabaseManager (`src/DatabaseManager.cpp`)

SQLite via the C API. `WAL` journal mode (readers never block the writer),
2 s busy timeout, prepared statements for every operation, mutex-serialized.
Tables created automatically; default settings seeded with
`INSERT OR IGNORE`; the history table is pruned to the newest 50,000 rows
every 500 inserts.

### 2.6 MonitorService (`src/MonitorService.cpp`)

The background sampling thread (started before the server accepts
connections):

```
every ~1 s:   SystemMonitor::update()
every 2 s:    ProcessMonitor::scan()
every tick:   push {timestamp, cpu%, mem%} into ring buffer (900 points)
every sample_interval_sec (SQLite setting): insert snapshot row
```

The interval and the enable flag are re-read from `application_settings`
every cycle, so Settings changes apply without restart. `stop()` flips an
atomic flag and joins the thread (exits within ~1 s).

### 2.7 ApiRoutes (`src/ApiRoutes.cpp`)

Binds all 17 routes to handler methods, enforces CSRF on `POST`/`DELETE`,
validates PIDs (`1..4194304`), performs server-side filtering/sorting/
pagination for the process list, builds the process tree (with orphan
adoption and a depth-64 cycle guard), aggregates history statistics and
serves the static frontend.

### 2.8 Json / Utils / Config

`include/Json.h` is a header-only JSON value type (writer + recursive-descent
parser, object key order preserved) — no external JSON library needed.
`Utils` provides file/string/time helpers; `Config` parses CLI options and
locates `templates/`, `static/` and the database directory by checking the
CWD and the executable path, so the binary runs from anywhere.

## 3. Threading model

| Thread | Role |
|---|---|
| main | startup, signal handling, accept/poll loop |
| 8 workers | request handling (parse → route → respond) |
| MonitorService | 1 Hz sampling, ring buffer, SQLite writes |

Shared state and protection:

| Data | Guard |
|---|---|
| `SystemMonitor` caches | `mutex_` (short critical sections) |
| `ProcessMonitor` cache + prevTicks | `mutex_` held for the whole scan |
| ring buffer | dedicated `ringMutex_` |
| SQLite connection | `mutex_` + WAL + busy timeout |
| connection queue | `pendingMutex_` + condition variable |

Shutdown path: signal handler → `gStop = 1` + atomic `running_ = false` →
accept loop exits within 500 ms → workers drain their current connection and
return → monitor thread joined → database closed.

## 4. Data flow of one dashboard refresh

```
Chrome (every 2 s) ──GET /api/dashboard──► worker thread
   ApiRoutes::dashboard():
     system_->cpu() / memory()          (mutex-protected copies)
     processes_->snapshot()             (cached scan, ≤2 s old)
     monitor_->recentPoints(120)        (1 Hz ring buffer)
   → JSON → Chrome → Chart.js update('none')
```

Nothing on this path touches the disk except the background history writer —
APIs never block on I/O, satisfying the "no unnecessary blocking" requirement.

## 5. Database ER diagram

See [`database_design.md`](database_design.md) and
[`diagrams/er_diagram.png`](diagrams/er_diagram.png).

## 6. Extension points

* New API endpoint: one handler method + one `addRoute` line in
  `ApiRoutes::registerAll()`.
* New monitoring source: add a method to `SystemMonitor` and a field to the
  relevant JSON builder.
* Crow/Boost.Beast migration: replace `HttpServer` and adapt the route
  registration signature — handlers are already pure
  `HttpResponse(const HttpRequest&)` functions.
