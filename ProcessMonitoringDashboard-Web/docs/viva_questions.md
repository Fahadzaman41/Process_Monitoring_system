# Viva Questions & Answers

Thirty questions an examiner is likely to ask about this project, with model
answers. Questions are grouped by topic; ⭐ marks the ones most frequently
asked in Operating Systems vivas.

---

## A. Project overview

**1. What does your project do? ⭐**
It is a web-based process and system monitor for Linux. A C++17 backend reads
the kernel's `/proc` filesystem and POSIX APIs every second, computes CPU /
memory / process statistics, stores snapshots in SQLite, and serves a REST
API. A Chrome front end renders the data as a dashboard with live charts, a
searchable process table, an interactive process tree, monitoring history and
a safe process-termination feature.

**2. Why C++ and not Python or Node for the backend?**
The project brief requires it, and it fits the topic: the backend talks to
the OS directly — raw sockets, `statvfs()`, `kill()`, threads and mutexes —
with no runtime or interpreter in between. The whole server is one native
binary started with `./ProcessMonitoringDashboard`.

**3. How do the frontend and backend communicate?**
Pure REST over HTTP/1.1 on `127.0.0.1:8080`. The browser polls endpoints like
`/api/dashboard` with the **Fetch API** every 2 s and renders JSON with
Chart.js. No server-side templating is required for live data.

**4. What data sources does the backend use?**
`/proc/stat`, `/proc/meminfo`, `/proc/[pid]/{stat,status,statm,cmdline}`,
`/proc/[pid]/exe` (readlink), `/proc/[pid]/fd`, `/proc/self/mounts`,
`/proc/loadavg`, `/proc/uptime`, `/proc/cpuinfo`, plus the syscalls
`statvfs()`, `kill()`, `uname()`, `gethostname()` and `sysconf()`.

**5. Is any data simulated? ⭐**
No. Every value comes from the kernel at runtime; even the tests assert this
(e.g. the process list must contain PID 1, MemTotal must be > 0, and the
termination test really kills a spawned `sleep`).

## B. /proc and process information

**6. What is the /proc filesystem? ⭐**
A virtual (pseudo) filesystem the kernel exposes in memory. Files under
`/proc` are generated on demand — they have size 0 on disk but contain live
kernel data when read. It is the standard interface for process and system
information on Linux.

**7. How did you parse /proc/[pid]/stat, and why is it tricky? ⭐**
Format: `pid (comm) state ppid …`. The comm field may contain spaces *and*
parentheses, so naive space-splitting breaks. I split on the **last** `)`:
everything before gives pid+comm, everything after yields the remaining
fields, where `utime` is token 11, `stime` 12, `num_threads` 17, `starttime`
19, `vsize` 20, `rss` 21 (relative to the token after the parenthesis).

**8. How do you compute per-process CPU%? ⭐**
Read `utime+stime` (jiffies) at two times; `CPU% = Δticks / (HZ × Δwall) ×
100`, clamped to `100 × nCores`. This is the same technique `top` uses. The
first observation has no previous sample, so it reports 0 until the next
poll.

**9. What is HZ / a jiffy?**
HZ is the kernel timer interrupt frequency (`sysconf(_SC_CLK_TCK)`, typically
100 on x86_64); a jiffy is one tick. CPU times in `/proc` are jiffies, so
seconds = jiffies / HZ. I never hard-code 100 — I query it.

**10. How do you show the start time of a process?**
`/proc/stat` exposes `btime` (boot time as epoch). Process start time =
`btime + starttime_jiffies / HZ`, formatted with `localtime_r`/`strftime`.

**11. How did you handle PID reuse? ⭐**
With each previous per-PID sample I also store the `starttime` field. If a
"new" sample for the same PID has a different start time, the PID was
recycled by the kernel — the old delta is discarded and the CPU% window
restarts, avoiding nonsense like negative or huge percentages.

**12. What happens if a process exits between listing and detail lookup?**
Reading its `/proc/[pid]/stat` fails with ENOENT; the scanner skips it
mid-scan, and the detail endpoint answers HTTP 404 with a friendly message.
This race is normal — processes can vanish at any instant.

**13. What is a zombie process, and can yours show one?**
A terminated process whose parent has not `wait()`ed yet; the kernel keeps
only its exit status (state `Z`). Yes — spawn a background child and stop its
parent (SIGSTOP), and the dashboard shows the child as *Zombie* in the state
doughnut. Zombie *kernel* threads named like `[kthreadd]` are also visible.

## C. Process states & scheduling

**14. Map the Linux state letters to the 5-state model. ⭐**
`R` Running/Ready; `S` interruptible Blocked (wakes on signals); `D`
uninterruptible Blocked (direct I/O, does not wake on signals); `T/t`
Suspended (SIGSTOP/debugger); `Z` Terminated-not-reaped; `I` idle kernel
thread. The dashboard maps them via `ProcessMonitor::stateName()` and shows a
live histogram.

**15. How is overall CPU utilization computed? ⭐**
From `/proc/stat`'s cumulative counters: `Δbusy / Δtotal × 100` where
`total = user+nice+system+idle+iowait+irq+softirq+steal` and
`busy = total − (idle+iowait)`. Two successive reads are needed — the first
update re-samples after 250 ms.

**16. Why can per-core CPU% differ from the overall value?**
Each core has its own counter row (`cpuN`). The overall row aggregates them,
so a single busy core on a 2-core box can show 100 % while the overall is
~50 %. My dashboard shows both.

**17. What is nice? Where is it visible?**
A per-process scheduling bias from −20 (highest priority) to +19 (lowest).
The Details page shows `nice` and the computed `priority = 20 − nice`. The
server reads it from the `nice` field of `/proc/[pid]/stat`.

**18. What does load average mean?**
An exponential moving average of the number of *runnable* + *uninterruptible*
tasks, reported for 1, 5 and 15 minutes (from `/proc/loadavg`). Unlike CPU%
it can exceed 1.0 per core when tasks queue up.

## D. Memory management

**19. What is RSS vs virtual memory? ⭐**
Virtual size (`vsize`) is the total mapped address space; RSS is the subset
currently resident in RAM. `vsize ≥ rss` always (my unit test asserts it).
A process may map 1 GB virtual but touch only 10 MB → RSS 10 MB.

**20. Why is "used RAM" = MemTotal − MemAvailable, not MemTotal − MemFree?**
Free memory is wasted memory: page cache makes RAM "used" but instantly
reclaimable. `MemAvailable` estimates what can be allocated before swapping;
subtracting it from MemTotal matches what `free(1)` reports as *used*.

**21. How do you get a process's memory usage?**
The `rss` field of `/proc/[pid]/stat` is in **pages**; multiply by the page
size from `sysconf(_SC_PAGESIZE)` (4096 typically) to bytes. I also parse
`/proc/[pid]/statm` for completeness.

## E. Signals, permissions and security

**22. How does your terminate feature work? ⭐**
It sends `kill(pid, SIGTERM)` and nothing else. Before sending it validates:
PID 0/1 refused; the dashboard itself and its parent refused; kernel threads
(empty cmdline, ppid ≤ 2) refused; names on the configurable protected list
refused; `kill(pid,0)` pre-check maps EPERM→403, ESRCH→404; kernel errno is
translated to HTTP status codes.

**23. Why SIGTERM and not SIGKILL?**
SIGTERM is the polite request: the target can run cleanup handlers and exit
gracefully. SIGKILL cannot be caught and may leave temp files/locks behind.
The UI warns that the process may ignore SIGTERM.

**24. What happens when you try to kill a root process from a non-root
server? ⭐**
`kill()` returns −1 with `errno = EPERM`: the kernel only allows signals
between processes with the same real/effective UID (or from root). My server
maps this to HTTP 403 with an explanation instead of crashing or pretending
success.

**25. How do you prevent command injection? ⭐**
There is no shell anywhere: the code never calls `system()`, `popen()` or
`exec*()`. Termination is a single `kill()` syscall with a validated integer
PID. Additionally every state-changing endpoint requires the
`X-Requested-With: XMLHttpRequest` header and a same-origin `Origin` check
(CSRF mitigation), and static routes reject any `..` path segment.

**26. Why must the server not run as root, and what does it do about it?**
A root-run dashboard could terminate *any* process, which is dangerous.
`main()` checks `geteuid()==0` and refuses to start unless the operator
explicitly passes `--allow-root`. The server also binds only to 127.0.0.1.

## F. Concurrency, sockets and the server

**27. Describe your threading model. ⭐**
Three roles: the **main thread** runs `socket/bind/listen` and a `poll()`+
`accept()` loop with a 500 ms timeout; a **pool of 8 worker threads** takes
connections from a mutex+condition-variable queue; one **background monitor
thread** samples `/proc` at 1 Hz, maintains the live ring buffer and writes
SQLite snapshots at the configured interval. Shared caches are guarded by
mutexes; shutdown is graceful via an atomic flag.

**28. Why poll() around accept() instead of a blocking accept()?**
A blocking `accept()` sleeps until a client arrives, so Ctrl+C would not be
noticed until the next connection. `poll()` with a timeout wakes the loop
every 500 ms, letting it check the shutdown flag — this is the simplest
signal-safe pattern without self-pipes or `SA_RESTART` pitfalls.

**29. Tell me about a real concurrency bug you found and fixed. ⭐**
Two: (1) `ProcessMonitor::scan()` locked only when storing results, so an
API-triggered fresh scan racing the background scan corrupted the previous-
tick map and segfaulted — fixed by holding the lock for the whole scan.
(2) A descending `std::sort` comparator `ascending ? a<b : !(a<b)` returns
`true` for equal elements in *both* directions — not a strict weak ordering —
so introsort ran past the array bounds (AddressSanitizer: heap overflow).
Fixed by comparing in the requested direction. Both are classic examples of
why synchronization and comparator contracts matter.

**30. Why did you write your own HTTP server instead of using Crow? ⭐**
The brief allows "another lightweight C++ HTTP framework". A ~350-line
POSIX-socket server keeps the build at zero external dependencies (only
g++, CMake, libsqlite3 — nothing to download), works offline, and puts the
OS-course material (sockets, accept, poll, thread pools) directly in the
code we study. It is isolated behind `HttpResponse(const HttpRequest&)`
handlers, so swapping in Crow would touch only `main.cpp` and CMake.

---

## Quick-fire bonus questions

| Question | One-line answer |
|---|---|
| What is `statvfs()`? | POSIX syscall returning block counts (total/free/available) for a mounted filesystem — my disk table. |
| Where is the sampling interval stored? | SQLite table `application_settings`, key `sample_interval_sec`; re-read by the monitor thread every cycle. |
| What HTTP methods does your API use? | GET for all reads, POST for terminate/settings, DELETE for history. |
| What is WAL mode? | SQLite write-ahead logging: readers don't block the writer — used because the API reads history while the monitor thread writes. |
| How is CSRF mitigated? | `X-Requested-With: XMLHttpRequest` header + same-origin check on POST/DELETE; the server binds to localhost only. |
| Why is the Actions column sticky? | UI nicety: on narrow screens the table scrolls horizontally and the terminate/view buttons stay visible. |
| What happens on Ctrl+C? | SIGINT → handler sets an atomic flag → accept loop exits ≤ 0.5 s → workers drain → monitor thread joins → DB closed → "Shutdown complete". |
| What does `ps` have that yours doesn't? | Terminal attachment, session/process groups, per-thread listing, CPUTIME column formatting — all possible extensions. |
| How would you add CPU-per-thread view? | Enumerate `/proc/[pid]/task/[tid]/stat` the same way; each tid is a schedulable entity. |
| How would you scale this to many hosts? | Expose the API over the network with authentication and let one frontend poll multiple agents (the API is already host-agnostic JSON). |
