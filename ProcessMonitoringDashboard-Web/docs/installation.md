# Installation & Execution Guide

Complete, exact commands for building and running the Process Monitoring
Dashboard on **Ubuntu 20.04+ / Debian 11+ / WSL2 (Ubuntu distribution)**.

---

## 1. Prerequisites

| Requirement | Version | Check with |
|---|---|---|
| g++ (GNU C/C++ compiler) | ≥ 9 (C++17) | `g++ --version` |
| CMake | ≥ 3.16 | `cmake --version` |
| make | any | `make --version` |
| SQLite3 development files | any | `ls /usr/include/sqlite3.h` |
| git | any (to clone) | `git --version` |
| Google Chrome | any recent (client side) | — |

Nothing else is required. The frontend libraries (Chart.js, Bootstrap 5,
Lucide icons) are **vendored** inside `static/lib/`, so no Node.js, npm,
Python or CDN access is needed — the dashboard works fully offline.

## 2. Install the dependencies

```bash
sudo apt update
sudo apt install -y build-essential cmake git libsqlite3-dev
```

Verify:

```bash
g++ --version | head -1
cmake --version | head -1
ls /usr/include/sqlite3.h        # must exist
```

## 3. Get the source

```bash
# if you received the zip:
unzip ProcessMonitoringDashboard-Web.zip
cd ProcessMonitoringDashboard-Web

# or from your GitHub repository:
git clone https://github.com/<your-username>/ProcessMonitoringDashboard-Web.git
cd ProcessMonitoringDashboard-Web
```

## 4. Build

```bash
mkdir -p build
cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(nproc)
```

Expected result: three binaries in `build/` —
`ProcessMonitoringDashboard` (the server), `test_system_monitor` and
`test_process_monitor` (unit tests). CMake copies `templates/` and `static/`
into the build directory automatically, so you can run from `build/` or from
the project root — both work.

> WSL2 note: everything above runs unchanged inside WSL. Browse from Windows
> Chrome at `http://127.0.0.1:8080` — WSL2 forwards localhost automatically.

## 5. Run the unit tests (recommended)

```bash
cd build
ctest --output-on-failure          # 26 assertions across 2 suites
# or directly:
./test_system_monitor
./test_process_monitor
```

## 6. Run the server

**Run as a normal user.** The server refuses to start as root (it can
terminate processes); the explicit override is `--allow-root` (not
recommended).

```bash
cd build
./ProcessMonitoringDashboard
```

You will see:

```
============================================================
  Process Monitoring Dashboard v1.0.0  (C++17 backend)
  ----------------------------------------------------------
  Open in Google Chrome :  http://127.0.0.1:8080
  Web root              :  /path/to/ProcessMonitoringDashboard-Web/build
  SQLite database       :  /path/to/ProcessMonitoringDashboard-Web/database/monitoring.db
  History sampling      :  every 10 seconds (configurable in Settings)
  Press Ctrl+C to stop the server.
============================================================
```

Open **Google Chrome** → `http://127.0.0.1:8080` — the dashboard loads with
live `/proc` data.

Stop the server with **Ctrl+C** (graceful shutdown: the sampling thread is
joined, the database is closed and `Shutdown complete.` is printed).

## 7. Command-line options

```
./ProcessMonitoringDashboard [options]

  --port <1..65535>   TCP port (default 8080; if busy, the next port up to
                      +20 is used automatically and printed at startup)
  --host <address>    Bind address (default 127.0.0.1 — localhost only)
  --db <file>         SQLite file (default <project>/database/monitoring.db)
  --web-root <dir>    Directory containing templates/ and static/ (auto-detected)
  --allow-root        Explicit override to permit running as root (not recommended)
  -h, --help          Show help
```

Examples:

```bash
./ProcessMonitoringDashboard --port 9090                 # http://127.0.0.1:9090
./ProcessMonitoringDashboard --db /tmp/test.db           # separate database
./ProcessMonitoringDashboard > server.log 2>&1 &         # background + logfile
```

## 8. Where data lives

| Path | Purpose |
|---|---|
| `database/monitoring.db` | SQLite database, **created automatically** on first start (tables + default settings are seeded) |
| `build/templates`, `build/static` | Copies of the frontend assets made by CMake |

Delete `database/monitoring.db*` to reset all history and settings.

## 9. Troubleshooting

| Symptom | Cause / fix |
|---|---|
| `cmake: command not found` | `sudo apt install -y cmake` |
| `SQLite3 development files not found` | `sudo apt install -y libsqlite3-dev` |
| `FATAL: cannot bind to 127.0.0.1:8080` | Port busy and all retry ports taken — pick another: `--port 9090` |
| `SECURITY: refusing to run as root` | Run as your normal user (recommended) or pass `--allow-root` knowingly |
| Page loads but data stalls / toasts say "Cannot reach the backend" | The C++ server was stopped — restart it, then reload the page |
| Charts are empty right after start | The CPU delta method needs two samples; data fills in within ~2 seconds |
| History page shows "no history stored yet" | Samples are written every `sample_interval_sec` (default 10 s) — wait one interval or lower it on the Settings page |
| Cannot terminate a process → *permission denied* | The process belongs to another user and the server does not run as root (by design) |
| Terminal killed the server when a session closed | Start it detached: `nohup ./ProcessMonitoringDashboard > server.log 2>&1 &` |

## 10. Build with older CMake (≥ 3.16 required)

Ubuntu 20.04 ships CMake 3.16 — fully supported. The build falls back to a
manual SQLite lookup if the `FindSQLite3` module is missing.

## 11. Optional: develop in VS Code

Open the project folder, install the **C/C++** and **CMake Tools** extensions,
then use *CMake Tools: Build* — the provided `CMakeLists.txt` is detected
automatically. Recommended `.vscode/settings.json` (not committed):

```json
{
  "cmake.buildDirectory": "${workspaceFolder}/build",
  "C_Cpp.default.cppStandard": "c++17"
}
```

## 12. Push to GitHub

```bash
git init
git add .
git commit -m "Process Monitoring Dashboard - OS semester project"
git branch -M main
git remote add origin https://github.com/<your-username>/ProcessMonitoringDashboard-Web.git
git push -u origin main
```

`.gitignore` already excludes `build/` and `database/*.db`.
