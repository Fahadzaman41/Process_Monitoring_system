# User Manual

How to use every page, every control and every workflow of the Process
Monitoring Dashboard. The app runs in Google Chrome at the address printed by
the server (default **http://127.0.0.1:8080**).

---

## Layout overview

* **Sidebar (left):** navigation to all 8 pages; the active page is
  highlighted. On screens narrower than ~992 px the sidebar collapses into a
  horizontal menu at the top, and the whole layout stacks into one column —
  the app is fully responsive.
* **Topbar:** page title/subtitle, a **Live** status chip and page-specific
  action buttons.
* **Toasts (top-right):** success/error notifications, e.g. termination
  results or connection problems.

If the C++ server is stopped, pages show a red error block — restart the
server and click **Retry**.

---

## 1. Dashboard

The overview page. **8 statistic cards**, refreshed automatically every
`frontend_refresh_ms` (default 2 s, configurable in Settings):

| Card | Source |
|---|---|
| Total Processes | count of numeric `/proc` entries |
| Running Processes | state `R` |
| Sleeping Processes | state `S` |
| Stopped Processes | state `T` |
| CPU Usage | `/proc/stat` delta method |
| RAM Usage | `(MemTotal − MemAvailable) / MemTotal` |
| Total Memory | `MemTotal` |
| Available Memory | `MemAvailable` |

**Charts:**

* *CPU Utilization History* and *RAM Utilization History* — line charts fed by
  the backend's live ring buffer (last ~2 minutes at 1 s resolution).
* *Process States* — doughnut of running / sleeping / stopped / zombie / idle /
  other.
* *Top 5 CPU Consumers* and *Top 5 Memory Consumers* — horizontal bars from the
  latest process scan.

The *System Identity* strip at the bottom shows hostname, distribution
(`/etc/os-release`), kernel (`uname`), CPU model (`/proc/cpuinfo`), core
count, uptime, load averages and last boot time (`btime`).

## 2. Running Processes

The full process table. Columns: **PID, Process Name, Username, State, CPU %,
Memory (MB), Mem %, Parent PID, Start Time, Actions**.

| Control | What it does |
|---|---|
| **Search box** | Filters by PID, process name or username as you type (debounced) |
| **State dropdown** | `All states / R / S / D / T / Z / I` |
| **Rows dropdown** | 25 / 50 / 100 / 200 rows per page |
| **Column headers** (PID, Name, State, CPU %, Memory) | Click to sort; click again toggles ascending/descending (arrow indicator) |
| **Auto-refresh checkbox** | Polls the API using the configured interval |
| **Refresh button** | Forces an immediate `/proc` rescan (`fresh=1`) |
| **Pagination bar** | Prev/next, numbered pages, ellipses for large ranges; shows total counts and the snapshot timestamp |
| **Eye button (row)** | Opens *Process Details* for that PID |
| **Red square button (row)** | Opens the termination confirmation dialog |

### Terminating a process safely

1. Click the red square in the row. A **confirmation dialog** shows the exact
   name and PID.
2. Confirm → the frontend POSTs to `/api/processes/{pid}/terminate`.
3. The server validates everything before acting:
   * PID 0/1, kernel threads (empty cmdline + ppid ≤ 2), the dashboard itself
     and its parent are **refused**;
   * names on the protected list (Settings page) are **refused**;
   * only `kill(pid, SIGTERM)` is ever issued — no shell, no other signals;
   * kernel errors are mapped to clear messages (`403 permission denied`,
     `404 no such process`).
4. A toast reports the result, e.g. *"SIGTERM sent to 'sleep' (PID 1234)."*

Processes owned by other users are refused unless the server runs as that
user/root — by design, because the server normally runs unprivileged.

## 3. System Resources

* **CPU Utilization (live):** overall percentage, core count, load averages
  (1/5/15 min), a colored utilization meter and a tile per core.
  The chart keeps ~15 minutes of history: it is seeded with the last hour of
  SQLite samples and then appends live points at every poll.
* **Memory Utilization:** doughnut of used / buffers+cache / available plus the
  full `/proc/meminfo` breakdown (total, used, available, free, buffers,
  cached, swap).
* **Disk Utilization:** one row per real filesystem from `/proc/self/mounts`
  measured with `statvfs()` — device, mount point, filesystem type, total /
  used / available and a utilization meter. Pseudo-filesystems (proc, sysfs,
  cgroup, …) are filtered out; `/` is always shown. Sizes adapt their unit
  (GB → TB → PB → EB).
* **System Information:** hostname, distribution, kernel release,
  architecture, CPU model, cores, uptime, last boot.

## 4. Process Details

Open from the table (eye icon), a tree node (*Full details*) or directly via
`/process_details?pid=1234`.

Shows: PID, PPID (clickable link), username, UID, state, threads, CPU % (delta
since last sample), total CPU time, RSS + virtual memory, memory %, start
time, priority/nice, open file descriptors, children count, executable path
and the full command line.

* **Auto-refresh checkbox** re-reads `/proc/[pid]` every 3 s so CPU/memory are live.
* **Terminate** opens the same safe-termination dialog.
* If the process exited between listing and detail lookup, a friendly
  *"process was not found / PID reuse"* card is shown (this is normal —
  processes can vanish at any moment).

## 5. Process Tree

Interactive parent/child hierarchy built from the PPID fields of
`/proc/[pid]/stat`.

* **Expand/collapse:** click the chevron of any node; *Expand all* /
  *Collapse all* buttons at the top.
* **Filter box:** keeps only nodes matching name/PID **plus their ancestors**,
  so the hierarchy context is never lost.
* **Select:** click a row → it highlights and the right panel shows name,
  state badge, PID/PPID, user, state, CPU, memory, threads, start time,
  children and cmdline, with a *Full details* button.
* **Orphan handling:** processes whose parent already exited appear at the
  root level with an `orphan` chip — no process ever disappears from the tree.
* The tree refreshes automatically every 5 s.

## 6. Monitoring History

SQLite-persisted snapshots (timestamp, CPU %, RAM %, total / running /
sleeping processes) written by the background thread every
`sample_interval_sec`.

* **Range presets:** `1H / 6H / 24H / 7D / All`.
* **Custom range:** pick From/To datetimes and press **Apply**. *"From" must
  be before "To"* is validated client-side.
* **Statistics cards:** number of stored samples, average CPU, peak CPU,
  average RAM for the selected range.
* **Chart:** CPU %, RAM % (left axis) and running-process count (right axis).
* **Snapshot table:** up to 300 most-recent rows in the range with exact
  epoch timestamps.
* **Export CSV:** downloads `monitoring_history_<date>.csv` for the current
  range (columns: id, timestamp, datetime, cpu_usage, memory_usage,
  total_processes, running_processes, sleeping_processes) — opens directly in
  Excel/LibreOffice.
* **Clear History:** confirmation dialog → `DELETE /api/history` → reports how
  many rows were deleted. New samples start arriving again at the next
  interval automatically.

## 7. Settings

All values live in the `application_settings` SQLite table.

| Setting | Range | Effect |
|---|---|---|
| History sampling interval (s) | 1–3600 | How often the MonitorService writes a snapshot row |
| Enable history collection | on/off | Stops/starts persistence; live pages keep working |
| Frontend auto-refresh interval (ms) | 500–60000 | Browser polling interval (reload the page to apply) |
| Protected process names | comma-separated list | These names can never be terminated from the UI |

* **Save Settings** validates everything server-side; invalid values are
  reported in the toast and `rejected` list.
* **Test Connection** calls `/api/health` and shows uptime + row count.
* **Backend Status** shows server version, uptime, database path, stored
  snapshot count and the refresh interval in effect.

## 8. About Project

Static page summarizing the project: how the backend works (data flow through
`SystemMonitor` / `ProcessMonitor` / `MonitorService` / `ProcessManager`), the
full technology stack, the OS concepts demonstrated and pointers to the
documentation folder.

---

## Keyboard / interaction notes

* All fetches use the Fetch API with a CSRF header; nothing to configure.
* Tables scroll horizontally on narrow screens; the **Actions column stays
  pinned** to the right edge of the process table.
* Every chart redraws without flicker (`update('none')`), so auto-refresh is
  smooth even every 2 s.

## Quick troubleshooting

| Symptom | Fix |
|---|---|
| Toast: "Cannot reach the backend" | The C++ server was stopped; restart it and click Retry |
| Terminate → permission denied | Target owned by another user; expected for an unprivileged server |
| History empty | Wait for one sampling interval or lower it in Settings |
| Charts flat at 0 right after server start | The first CPU sample needs ~2 s of delta window |
