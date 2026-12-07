# REST API Documentation

Base URL: `http://127.0.0.1:8080` (localhost only).
All API responses are JSON (`application/json; charset=utf-8`) with the shape:

```json
{ "ok": true,  ...payload... }
```

Errors use the envelope with an appropriate HTTP status code:

```json
{ "ok": false, "error": "human-readable message" }
```

**Status codes used:** `200` success · `400` invalid input/PID · `403` CSRF
failure or protected process · `404` unknown route/process/static page ·
`405` wrong method · `500` internal error.

**CSRF protection** — every state-changing endpoint (`POST`/`DELETE`) requires:

1. Header `X-Requested-With: XMLHttpRequest`, and
2. if an `Origin` header is present, its host must match the `Host` header
   (same-origin). Cross-origin writes are rejected with `403`.

---

## GET /api/dashboard

Overview payload for the dashboard page.

```json
{
  "ok": true,
  "cards": {
    "total_processes": 29, "running_processes": 1, "sleeping_processes": 26,
    "stopped_processes": 0, "zombie_processes": 0,
    "cpu_usage": 21.6, "cpu_cores": 2,
    "ram_usage": 33.2, "memory_total_mb": 4159.6,
    "memory_available_mb": 2776.4, "memory_used_mb": 1383.2
  },
  "cpu_history": [ { "t": 1796458611000, "cpu": 21.5, "mem": 33.1 } ],
  "process_states": { "total": 29, "running": 1, "sleeping": 26, "stopped": 0,
                      "zombie": 0, "idle": 0, "other": 2 },
  "top_cpu":  [ { "pid": 3805, "name": "chrome", "cpu": 36.4, "rss_mb": 121.1 } ],
  "top_mem":  [ { "pid": 1037, "name": "zcode-cli", "cpu": 8.5, "rss_mb": 507.4 } ],
  "system": { "hostname": "…", "distro": "Debian GNU/Linux 13 (trixie)",
              "kernel": "5.10.134-…", "arch": "x86_64", "cpu_model": "Intel(R) Xeon(R)",
              "core_count": 2, "uptime_seconds": 4965, "uptime_human": "1h 22m 45s",
              "load": { "one": 0.27, "five": 0.2, "fifteen": 0.1 },
              "boot_time": "2026-12-05 06:54:14", "kernel_version": "…", "hostname": "…" },
  "timestamp": 1796458619123
}
```

`cpu_history` holds the last ~120 live samples (1 Hz ring buffer).

---

## GET /api/processes

Query parameters (all optional):

| Param | Values | Default | Notes |
|---|---|---|---|
| `search` | free text | – | matches name, PID or username (case-insensitive) |
| `state` | `all` or `R S D T Z I` or state name | `all` | letter match or full name match |
| `sort` | `cpu mem pid name state` | `cpu` | unknown values fall back to `cpu` |
| `order` | `asc desc` | `desc` (`asc` for name) | |
| `page` | ≥ 1 | `1` | clamped to `total_pages` |
| `page_size` | 10–200 | `50` | clamped |
| `fresh` | `1` | – | forces an immediate `/proc` rescan |

```json
{
  "ok": true,
  "processes": [ { "pid": 3805, "ppid": 3778, "name": "chrome", "user": "z",
                   "uid": 1000, "state": "S", "state_name": "Sleeping",
                   "cpu": 36.4, "rss_mb": 121.1, "mem_percent": 2.9,
                   "virt_mb": 1104.2, "threads": 48,
                   "cpu_time_seconds": 512.3, "start_time": "2026-12-05 08:16:54",
                   "priority": 20, "nice": 0, "kernel_thread": false } ],
  "pagination": { "page": 1, "page_size": 50, "total": 29, "total_pages": 1 },
  "summary": { "total": 29, "running": 1, "sleeping": 26, "stopped": 0,
               "zombie": 0, "idle": 0, "other": 2 },
  "generated_at": 1796458619123
}
```

## GET /api/processes/{pid}

Single process, same fields as above **plus** `cmdline`, `exe_path`,
`open_fds` (−1 = permission denied), `parent_name`, `children_count`.

| Case | Status |
|---|---|
| non-numeric / out-of-range PID (`abc`, `-5`, `99999999`) | `400` |
| process does not exist (or exited / PID reused) | `404` |

## POST /api/processes/{pid}/terminate

Sends `SIGTERM`. Requires the CSRF header. Returns:

```json
{ "ok": true, "pid": 431, "message": "SIGTERM sent to 'sleep' (PID 431). The
  process will terminate unless it handles or ignores the signal." }
```

Refusals: `400` (dashboard itself / its parent), `403` (PID ≤ 1, kernel
thread, protected name, EPERM), `404` (no such process / exited).

## GET /api/resources

```json
{ "ok": true,
  "cpu":   { "overall_percent": 21.5, "core_count": 2, "per_core": [21.2, 22.8] },
  "memory":{ "total_mb": 4159.6, "used_mb": 1563.9, "available_mb": 2595.7,
             "free_mb": 1096.2, "buffers_mb": 8.5, "cached_mb": 1661.2,
             "swap_total_mb": 0, "swap_used_mb": 0, "usage_percent": 37.6 },
  "disks": [ { "device": "/dev/root", "mount_point": "/", "fs_type": "overlay",
               "total_gb": 9.8, "used_gb": 1.5, "available_gb": 7.8,
               "used_percent": 15.6 } ],
  "system": { ...same as dashboard.system... },
  "timestamp": ... }
```

## GET /api/cpu · GET /api/memory · GET /api/disk · GET /api/system

Subsets of `/api/resources`: `{ "ok": true, "cpu": … }` /
`{ "memory": … }` / `{ "disks": … }` / `{ "system": … }` respectively.

## GET /api/process-tree

```json
{ "ok": true,
  "tree": [ { "pid": 1, "ppid": 0, "name": "tini", "user": "root",
              "state": "S", "state_name": "Sleeping", "cpu": 0.0,
              "rss_mb": 1.0, "kernel_thread": false,
              "orphan": false, "child_count": 7,
              "children": [ { ...nested nodes... } ] } ],
  "summary": { ...state counts... },
  "generated_at": ... }
```

Roots are processes whose parent does not exist in the current scan; such
nodes carry `"orphan": true`. Cycles are cut at depth 64.

## GET /api/history

Query: `from`, `to` (epoch seconds; `0`/absent = unbounded; `to` defaults to
now), `limit` (1–20000, default 3000).

```json
{ "ok": true, "from": 1796455000, "to": 1796458619,
  "rows": [ { "t": 1796458610, "cpu": 55.0, "mem": 35.3, "total": 29,
              "running": 0, "sleeping": 29 } ],
  "stats": { "count": 5, "avg_cpu": 21.5, "max_cpu": 55.0,
             "avg_mem": 29.9, "max_mem": 35.3 } }
```

## GET /api/history/export

Same `from`/`to` params. Responds `text/csv; charset=utf-8` with
`Content-Disposition: attachment; filename="monitoring_history_YYYYMMDD_HHMMSS.csv"`:

```csv
id,timestamp,datetime,cpu_usage,memory_usage,total_processes,running_processes,sleeping_processes
1,1796458592,2026-12-05 08:16:32,6.0,23.6,9,0,9
```

## DELETE /api/history

CSRF-protected. `?scope=all` (default) clears the whole table and VACUUMs;
`?scope=range&from=…&to=…` deletes a range.

```json
{ "ok": true, "deleted": 42, "message": "Deleted 42 history rows." }
```

## GET /api/settings

```json
{ "ok": true,
  "settings": { "sample_interval_sec": "10", "history_enabled": "1",
                "frontend_refresh_ms": "2000",
                "protected_processes": "init,systemd,kthreadd,sshd,cron,dbus-daemon,getty" },
  "meta": { "database_path": "…", "history_rows": 42,
            "server_uptime_seconds": 137.2, "version": "1.0.0" },
  "ranges": { "sample_interval_sec": { "min": 1, "max": 3600 },
              "frontend_refresh_ms": { "min": 500, "max": 60000 } } }
```

## POST /api/settings

CSRF-protected. JSON body with any subset of:

```json
{ "sample_interval_sec": 5,
  "history_enabled": true,
  "frontend_refresh_ms": 1500,
  "protected_processes": "init,systemd,sshd" }
```

Validation: `sample_interval_sec` 1–3600 · `history_enabled` boolean ·
`frontend_refresh_ms` 500–60000 · protected list is sanitized to
`[a-z0-9._-]`, max 24 names × 64 chars. Response:

```json
{ "ok": true, "applied": "sample_interval_sec, history_enabled",
  "rejected": "none", "settings": { ...all current settings... } }
```

Out-of-range values are rejected (`ok: false`, item listed in `rejected`);
unknown keys are ignored. Malformed JSON → `400`.

## GET /api/health

```json
{ "ok": true, "status": "ok", "version": "1.0.0", "uptime_seconds": 137.2,
  "database": { "path": "…/database/monitoring.db", "history_rows": 42 },
  "timestamp": ... }
```

---

## Static routes (frontend)

| Route | Serves |
|---|---|
| `/` | `templates/index.html` (dashboard) |
| `/processes`, `/resources`, `/process_details`, `/process_tree`, `/history`, `/settings`, `/about` (+ `.html` variants) | page templates |
| `/static/css/…`, `/static/js/…`, `/static/lib/…`, `/static/images/…` | assets (lib cached 24 h, other static 60 s) |
| `/favicon.ico` | `static/images/favicon.svg` |

Unknown pages → `404` with a styled HTML error page. Any path segment equal
to `..` → `403` (traversal protection).

## Rate / size limits

* Header block ≤ 32 KB, request body ≤ 256 KB (else the connection is dropped)
* 15 s socket timeouts on read/write
* Thread pool of 8 workers; the accept loop never blocks on a slow client
