# Testing Report

This report records checks run against the current source in this workspace.
It replaces the previous report, whose stated environment and sanitizer/browser
results were not verified in this QA run.

## Environment

- Ubuntu 26.04 under WSL2; kernel `6.18.33.2-microsoft-standard-WSL2`
- GNU C++ 15.2.0, CMake 4.2.3, 12 online CPUs
- CMake linked the installed SQLite library; the `sqlite3` command-line tool is
  not installed
- Application: Linux-only C++17 server, `/proc` monitoring, SQLite persistence,
  and a custom POSIX-socket HTTP server

## Results

| Check | Result |
|---|---|
| CMake configure and build (`-Wall -Wextra`) | **Passed**, no compiler warnings observed |
| CTest unit suite | **3/3 tests passed** |
| Isolated REST/API and static-page suite | **88 passed, 0 failed** |
| Existing localhost instance on port 8080 | Health endpoint returned **HTTP 200** before and after the isolated test |

CTest ran `test_system_monitor`, `test_process_monitor`, and the added
`test_process_manager`. The process-manager test verifies that the server
refuses its own PID and that SIGTERM reaches only the exact child process used
by the test.

The API suite was run as a non-root user against a temporary SQLite database
and a separate server on port 18764. It checked all eight page routes, static
assets, health/dashboard/resource/process/history/settings endpoints,
pagination, filtering and sorting, process-tree shape, HTTP validation,
CSRF handling, CSV export, and a controlled child-process termination. It also
verified that invalid history-delete scopes/ranges preserve stored rows,
fractional integer settings are rejected, and an encoded path is HTML-escaped
in the 404 page. The suite validates the server PID and database path reported
by `/api/health` before it performs destructive operations. Temporary test
data was removed; the port-8080 server was not used for these tests.

## Fixes covered by these checks

- Clear the per-core CPU sample before the second half of the first CPU
  measurement, preventing duplicate core records.
- Return a mutex-protected copy from `DatabaseManager::lastError()`.
- Validate history ranges and delete scopes so malformed destructive requests
  fail instead of clearing all history.
- Escape request paths rendered in HTML 404 pages and reject fractional
  values for integer settings.
- Use Linux pidfds for process termination, with a process handle held across
  inspection and signaling. This avoids signaling a different process after
  PID reuse. If pidfd support is unavailable, termination returns HTTP 501
  rather than falling back to an unsafe PID-only signal.
- Report `server_pid` from `/api/health` so destructive API tests can confirm
  their target instance.

## Not run in this QA pass

- AddressSanitizer/UndefinedBehaviorSanitizer or concurrency stress runs.
- A fresh browser, screen-reader, or comprehensive accessibility audit.
  Earlier UI work included browser/keyboard checks, but they are not counted as
  results from this pass.

## Reproduction

From the project directory in WSL:

```bash
cmake -S . -B build
cmake --build build -j2
ctest --test-dir build --output-on-failure
```

The API suite intentionally requires an explicit disposable server and
database. Run it as a non-root user:

```bash
tmpdir=$(mktemp -d)
db_path="$tmpdir/monitoring.db"
./build/ProcessMonitoringDashboard --port 18764 --db "$db_path" \
  --web-root "$PWD" >"$tmpdir/server.log" 2>&1 &
server_pid=$!
cleanup() {
  kill -TERM "$server_pid" 2>/dev/null || true
  wait "$server_pid" 2>/dev/null || true
  rm -f "$db_path" "$db_path-wal" "$db_path-shm" "$tmpdir/server.log"
  rmdir "$tmpdir" 2>/dev/null || true
}
trap cleanup EXIT
BASE_URL=http://127.0.0.1:18764 \
TEST_SERVER_PID="$server_pid" \
EXPECTED_TEST_DB="$db_path" \
  bash tests/test_api.sh
```

The API suite changes settings and deletes history, so it must only be pointed
at a disposable database.
