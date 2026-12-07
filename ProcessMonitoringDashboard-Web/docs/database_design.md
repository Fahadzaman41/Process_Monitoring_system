# Database Design (SQLite)

The database file is `<project>/database/monitoring.db`, **created
automatically at application start** — no manual SQL has to be executed. The
SQLite C API is used directly (`sqlite3_open_v2`, prepared statements), with
`WAL` journal mode, a 2 s busy timeout and a mutex-serialized connection.

## 1. ER diagram

![ER diagram](diagrams/er_diagram.png)

(Graphviz source: [`diagrams/er_diagram.dot`](diagrams/er_diagram.dot).)

## 2. Tables

### 2.1 `monitoring_history`

Stores one snapshot of the whole system per sampling interval.

```sql
CREATE TABLE IF NOT EXISTS monitoring_history (
    id                 INTEGER PRIMARY KEY AUTOINCREMENT,
    timestamp          INTEGER NOT NULL,   -- unix epoch seconds
    cpu_usage          REAL    NOT NULL,   -- percent 0..100
    memory_usage       REAL    NOT NULL,   -- percent 0..100
    total_processes    INTEGER NOT NULL,
    running_processes  INTEGER NOT NULL,
    sleeping_processes INTEGER NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_history_timestamp
    ON monitoring_history(timestamp);
```

| Column | Type | Meaning |
|---|---|---|
| `id` | INTEGER PK | row id, auto-increment |
| `timestamp` | INTEGER | epoch seconds of the sample |
| `cpu_usage` | REAL | overall CPU utilization % (delta method) |
| `memory_usage` | REAL | RAM utilization % (`used / MemTotal`) |
| `total_processes` | INTEGER | number of visible processes |
| `running_processes` | INTEGER | processes in state `R` |
| `sleeping_processes` | INTEGER | processes in state `S` |

**Index** on `timestamp` makes the date-range queries of the History page
(`WHERE timestamp >= ? AND timestamp <= ?`) index-driven.

**Pruning:** every 500 inserts the table is trimmed to the newest 50,000 rows
(`DELETE … WHERE id NOT IN (SELECT id … ORDER BY id DESC LIMIT 50000)`), so
the file size stays bounded even with a 1-second sampling interval
(≈ 50,000 rows ≈ 2 MB).

### 2.2 `application_settings`

Key/value store for application configuration.

```sql
CREATE TABLE IF NOT EXISTS application_settings (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    setting_name  TEXT NOT NULL UNIQUE,
    setting_value TEXT NOT NULL
);
```

| Column | Type | Meaning |
|---|---|---|
| `id` | INTEGER PK | row id |
| `setting_name` | TEXT UNIQUE | key, e.g. `sample_interval_sec` |
| `setting_value` | TEXT | value stored as text (`"1"`/`"0"` for booleans) |

**Upsert:** `INSERT … ON CONFLICT(setting_name) DO UPDATE SET setting_value =
excluded.setting_value` — one statement for create and update.

**Seeded defaults** (applied with `INSERT OR IGNORE` on every start, so they
never overwrite user changes):

| setting_name | Default | Used by |
|---|---|---|
| `sample_interval_sec` | `10` | MonitorService: SQLite snapshot interval (1–3600) |
| `history_enabled` | `1` | MonitorService: persistence on/off |
| `frontend_refresh_ms` | `2000` | Browser polling interval (500–60000) |
| `protected_processes` | `init,systemd,kthreadd,sshd,cron,dbus-daemon,getty` | ProcessManager termination guard |

## 3. Entity-relationship notes

The two tables are **independent** (no foreign keys):

* `monitoring_history` is an append-only time series; rows are never updated,
  only inserted, queried by time range, exported and deleted.
* `application_settings` is a small, always-current key/value table; the
  background thread **reads** it every cycle and the Settings page **writes**
  it.

A logical relationship exists at runtime: `sample_interval_sec` /
`history_enabled` control *how* `monitoring_history` is populated — shown as
a dashed arrow in the ER diagram.

## 4. Why these design decisions

| Decision | Rationale |
|---|---|
| SQLite file, not a server DB | zero configuration, one file, ideal for a single-host monitor; C API integrates natively with C++ |
| WAL journal mode | the background writer and the API readers run concurrently without blocking (`PRAGMA journal_mode=WAL`) |
| epoch-seconds INTEGER timestamps | trivial range filtering, sorting and CSV compatibility |
| REAL for percentages | exact-enough (6 significant digits) and directly chartable |
| settings as TEXT key/value | schema-free addition of new settings without migration |
| `UNIQUE(setting_name)` + upsert | atomic save from the Settings POST handler |
| auto-prune to 50k rows | bounded disk usage without manual maintenance |
| `VACUUM` after full clear | returns freed pages to the OS immediately |

## 5. Example lifecycle

```
t=0        first start → monitoring.db created, tables + defaults seeded
t=10       MonitorService writes row 1  (interval = sample_interval_sec)
t=20       row 2 …
UI         GET /api/history?from=…&to=…  → SELECT … WHERE timestamp BETWEEN
UI         GET /api/history/export       → CSV over the same query
UI         DELETE /api/history           → DELETE FROM monitoring_history; VACUUM
Settings   POST /api/settings {"sample_interval_sec": 5} → upsert → next
           cycle samples every 5 s
```

## 6. Inspecting the database manually

```bash
sqlite3 database/monitoring.db
sqlite> .tables
monitoring_history      application_settings
sqlite> SELECT * FROM monitoring_history ORDER BY id DESC LIMIT 5;
sqlite> SELECT * FROM application_settings;
sqlite> .schema
```
