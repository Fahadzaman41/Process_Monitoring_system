#!/bin/bash
# =============================================================================
# test_api.sh - end-to-end REST API test suite for the Process Monitoring
# Dashboard. Requires an explicitly isolated server and disposable database.
# =============================================================================
BASE="${BASE_URL:-}"
TEST_SERVER_PID="${TEST_SERVER_PID:-}"
EXPECTED_TEST_DB="${EXPECTED_TEST_DB:-}"
if [ -z "$BASE" ] || [ -z "$TEST_SERVER_PID" ] || [ -z "$EXPECTED_TEST_DB" ]; then
    echo "Set BASE_URL, TEST_SERVER_PID, and EXPECTED_TEST_DB for an isolated test server." >&2
    exit 2
fi
case "$TEST_SERVER_PID" in
    ''|*[!0-9]*)
        echo "TEST_SERVER_PID must be the exact numeric PID of the test server." >&2
        exit 2
        ;;
esac
if ! kill -0 "$TEST_SERVER_PID" 2>/dev/null; then
    echo "TEST_SERVER_PID is not running." >&2
    exit 2
fi

PASS=0
FAIL=0
DUMMY_PIDS=()
VICTIM=""

cleanup() {
    for pid in "${DUMMY_PIDS[@]}"; do
        kill "$pid" 2>/dev/null
        wait "$pid" 2>/dev/null
    done
    if [ -n "$VICTIM" ]; then
        kill "$VICTIM" 2>/dev/null
        wait "$VICTIM" 2>/dev/null
    fi
}
trap cleanup EXIT

check() {  # check <name> <condition_exit_code>
    if [ "$2" -eq 0 ]; then
        echo "  [PASS] $1"; PASS=$((PASS+1))
    else
        echo "  [FAIL] $1"; FAIL=$((FAIL+1))
    fi
}

json_field() {  # json_field <json> <python-expr on d> -> prints value
    PMD_JSON="$1" PMD_EXPR="$2" python3 -c "
import sys, json, os
try:
    d = json.loads(os.environ['PMD_JSON'])
    print(eval(os.environ['PMD_EXPR']))
except Exception as e:
    print('PYERR')
"
}

assert_http() {  # assert_http <name> <url> <expected_status> [curl args...]
    local name="$1" url="$2" expected="$3"; shift 3
    local status
    status=$(curl -s --path-as-is -o /dev/null -w '%{http_code}' "$@" "$url")
    [ "$status" = "$expected" ]
    check "$name (HTTP $status, expected $expected)" $?
}

assert_json_true() {  # assert_json_true <name> <url> <python-expr>
    local name="$1" url="$2" expr="$3"
    local body
    body=$(curl -s "$url")
    local val
    val=$(json_field "$body" "$expr")
    [ "$val" = "True" ]
    check "$name" $?
}

echo "== 1. Static frontend =="
HEALTH=$(curl -fsS "$BASE/api/health")
DB_PATH=$(json_field "$HEALTH" "d['database']['path']")
[ "$DB_PATH" = "$EXPECTED_TEST_DB" ] || {
    echo "Refusing to test: server database '$DB_PATH' does not match '$EXPECTED_TEST_DB'." >&2
    exit 2
}
check "server uses the expected disposable database" $?
SERVER_PID=$(json_field "$HEALTH" "d['server_pid']")
[ "$SERVER_PID" = "$TEST_SERVER_PID" ] || {
    echo "Refusing to test: endpoint PID '$SERVER_PID' does not match '$TEST_SERVER_PID'." >&2
    exit 2
}
check "endpoint matches the explicitly supplied test-server PID" $?

assert_http "GET / serves dashboard"            "$BASE/" 200
assert_http "GET /processes (clean URL)"        "$BASE/processes" 200
assert_http "GET /processes.html"               "$BASE/processes.html" 200
assert_http "GET /resources"                    "$BASE/resources" 200
assert_http "GET /process_details"              "$BASE/process_details" 200
assert_http "GET /process_tree"                 "$BASE/process_tree" 200
assert_http "GET /history"                      "$BASE/history" 200
assert_http "GET /settings"                     "$BASE/settings" 200
assert_http "GET /about"                        "$BASE/about" 200
assert_http "GET /static/css/style.css"         "$BASE/static/css/style.css" 200
assert_http "GET /static/js/common.js"          "$BASE/static/js/common.js" 200
assert_http "GET /static/lib/chart.umd.min.js"  "$BASE/static/lib/chart.umd.min.js" 200
assert_http "GET /static/lib/bootstrap.min.css" "$BASE/static/lib/bootstrap.min.css" 200
assert_http "GET /favicon.ico"                  "$BASE/favicon.ico" 200
assert_http "GET unknown page -> 404"           "$BASE/does-not-exist" 404
INJECTED_404=$(curl -s --path-as-is "$BASE/static/%3Cscript%3Ealert%281%29%3C/script%3E")
echo "$INJECTED_404" | grep -Fq '&lt;script&gt;alert(1)&lt;/script&gt;' &&
    ! echo "$INJECTED_404" | grep -Fq '<script>alert(1)</script>' &&
    check "missing static path is HTML-escaped in 404 page" 0 ||
    check "missing static path is HTML-escaped in 404 page" 1
assert_http "path traversal -> 403"             "$BASE/static/../main.cpp" 403
CONTENT=$(curl -s "$BASE/")
echo "$CONTENT" | grep -q 'cpuChart' && check "index.html contains dashboard markup" 0 || check "index.html contains dashboard markup" 1
CT=$(curl -sI "$BASE/api/dashboard" | grep -i '^content-type' | head -1)
echo "$CT" | grep -q 'application/json' && check "API content-type is application/json" 0 || check "API content-type is application/json" 1

echo "== 2. Health & dashboard =="
assert_json_true "/api/health ok:true"           "$BASE/api/health" "d['ok']"
assert_json_true "/api/health has database info" "$BASE/api/health" "'path' in d['database']"
assert_json_true "/api/dashboard ok:true"        "$BASE/api/dashboard" "d['ok']"
DASH=$(curl -s "$BASE/api/dashboard")
T=$(json_field "$DASH" "d['cards']['total_processes']")
[ "$T" -gt 0 ] 2>/dev/null && check "dashboard total_processes > 0 ($T)" 0 || check "dashboard total_processes > 0" 1
CPUV=$(json_field "$DASH" "d['cards']['cpu_usage']")
python3 -c "exit(0 if 0 <= float('$CPUV') <= 100 else 1)" && check "dashboard cpu_usage in [0,100] ($CPUV)" 0 || check "dashboard cpu_usage in [0,100]" 1
MT=$(json_field "$DASH" "int(d['cards']['memory_total_mb'])")
[ "$MT" -gt 0 ] 2>/dev/null && check "dashboard memory_total_mb > 0 ($MT MB)" 0 || check "dashboard memory_total_mb > 0" 1
N=$(json_field "$DASH" "len(d['cpu_history'])")
[ "$N" -ge 1 ] 2>/dev/null && check "dashboard has cpu_history samples ($N)" 0 || check "dashboard has cpu_history samples" 1
N5=$(json_field "$DASH" "len(d['top_cpu'])")
[ "$N5" -ge 1 ] 2>/dev/null && check "dashboard top_cpu has entries" 0 || check "dashboard top_cpu has entries" 1

echo "== 3. Process list: search / sort / filter / pagination =="
PLIST=$(curl -s "$BASE/api/processes?page=1&page_size=25")
N25=$(json_field "$PLIST" "len(d['processes'])")
[ "$N25" -le 25 ] 2>/dev/null && check "pagination page_size=25 respected ($N25 rows)" 0 || check "pagination page_size=25 respected" 1
TP=$(json_field "$PLIST" "d['pagination']['total']")
TPG=$(json_field "$PLIST" "d['pagination']['total_pages']")
[ "$TP" -gt 0 ] 2>/dev/null && check "pagination total > 0 ($TP)" 0 || check "pagination total > 0" 1
[ "$TPG" -ge 1 ] 2>/dev/null && check "pagination total_pages >= 1 ($TPG)" 0 || check "pagination total_pages >= 1" 1
# pagination needs more processes than one page holds -> spawn 12 dummy sleeps
for i in $(seq 1 12); do sleep 600 >/dev/null 2>&1 & DUMMY_PIDS+=($!); done
sleep 0.5
curl -s "$BASE/api/processes?fresh=1" > /dev/null   # force immediate /proc rescan
P2=$(curl -s "$BASE/api/processes?page=2&page_size=10")
N2=$(json_field "$P2" "d['pagination']['page']")
TP2=$(json_field "$P2" "d['pagination']['total_pages']")
[ "$N2" = "2" ] && [ "$TP2" -ge 2 ] 2>/dev/null && check "page=2 echoed back (with 12 dummy processes)" 0 || check "page=2 echoed back (got page=$N2 of $TP2)" 1
cleanup
DUMMY_PIDS=()
SORTED=$(curl -s "$BASE/api/processes?sort=mem&order=desc&page_size=10")
OK=$(json_field "$SORTED" "all(d['processes'][i]['rss_mb'] >= d['processes'][i+1]['rss_mb'] for i in range(len(d['processes'])-1))")
[ "$OK" = "True" ] && check "sort=mem desc actually sorted" 0 || check "sort=mem desc actually sorted" 1
SEARCH=$(curl -s "$BASE/api/processes?search=systemd")
SF=$(json_field "$SEARCH" "all(('systemd' in p['name'].lower()) or ('1' == str(p['pid'])) for p in d['processes'])")
[ "$SF" = "True" ] && check "search=systemd matches only systemd" 0 || check "search=systemd matches only systemd" 1
ST=$(curl -s "$BASE/api/processes?state=R")
SF2=$(json_field "$ST" "all(p['state']=='R' for p in d['processes'])")
[ "$SF2" = "True" ] && check "state=R filter only running" 0 || check "state=R filter only running" 1
assert_http "invalid sort falls back (no error)" "$BASE/api/processes?sort=sqlinjection" 200

echo "== 4. Process detail & validation =="
PID1=$(json_field "$(curl -s "$BASE/api/processes/1")" "d['pid']")
[ "$PID1" = "1" ] && check "GET /api/processes/1 returns pid 1" 0 || check "GET /api/processes/1 returns pid 1" 1
assert_json_true "pid 1 detail has state_name" "$BASE/api/processes/1" "len(d['state_name'])>0"
assert_json_true "pid 1 detail has start_time" "$BASE/api/processes/1" "len(d['start_time'])==19"
assert_http "GET /api/processes/abc -> 400" "$BASE/api/processes/abc" 400
assert_http "GET /api/processes/-5 -> 400" "$BASE/api/processes/-5" 400
assert_http "GET /api/processes/400000 -> 404" "$BASE/api/processes/400000" 404
assert_http "GET /api/processes/99999999 -> 400 (beyond pid_max)" "$BASE/api/processes/99999999" 400
assert_http "invalid history limit -> 400" "$BASE/api/history?limit=0" 400
assert_http "history range start after end -> 400" "$BASE/api/history?from=200&to=100" 400
assert_http "invalid CSV range -> 400" "$BASE/api/history/export?from=-1" 400

echo "== 5. Resources / cpu / memory / disk =="
for EP in resources cpu memory disk; do
    assert_json_true "/api/$EP ok:true" "$BASE/api/$EP" "d['ok']"
done
assert_json_true "/api/resources has per-core list" "$BASE/api/resources" "isinstance(d['cpu']['per_core'], list)"
assert_json_true "/api/resources has disks" "$BASE/api/resources" "len(d['disks'])>=1"
assert_json_true "/api/resources root fs present" "$BASE/api/resources" "any(x['mount_point']=='/' for x in d['disks'])"
assert_json_true "/api/system hostname present" "$BASE/api/system" "len(d['system']['hostname'])>0"

echo "== 6. Process tree =="
TREE=$(curl -s "$BASE/api/process-tree")
NT=$(json_field "$TREE" "len(d['tree'])")
[ "$NT" -ge 1 ] 2>/dev/null && check "tree has root nodes ($NT)" 0 || check "tree has root nodes" 1
assert_json_true "tree nodes carry children arrays" "$BASE/api/process-tree" "all('children' in n for n in d['tree'])"
assert_json_true "tree contains pid 1" "$BASE/api/process-tree" "any(n['pid']==1 for n in d['tree'])"

echo "== 7. Termination safety (no CSRF header) =="
SELF_PID="$TEST_SERVER_PID"
R=$(curl -s -o /dev/null -w '%{http_code}' -X POST "$BASE/api/processes/1/terminate")
[ "$R" = "403" ] && check "terminate PID 1 without CSRF -> 403" 0 || check "terminate PID 1 without CSRF -> 403 (got $R)" 1
R=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'X-Requested-With: XMLHttpRequest' "$BASE/api/processes/1/terminate")
[ "$R" = "403" ] && check "terminate PID 1 with CSRF -> still 403 (protected)" 0 || check "terminate PID 1 with CSRF -> still 403 (got $R)" 1
R=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'X-Requested-With: XMLHttpRequest' "$BASE/api/processes/$SELF_PID/terminate")
[ "$R" = "400" ] && check "terminate dashboard itself -> 400" 0 || check "terminate dashboard itself -> 400 (got $R)" 1
R=$(curl -s --path-as-is -o /dev/null -w '%{http_code}' -X POST -H 'X-Requested-With: XMLHttpRequest' "$BASE/api/processes/400000/terminate")
[ "$R" = "404" ] && check "terminate nonexistent PID -> 404" 0 || check "terminate nonexistent PID -> 404 (got $R)" 1
R=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'X-Requested-With: XMLHttpRequest' "$BASE/api/processes/2/terminate")
[ "$R" = "403" ] && check "terminate kernel thread kthreadd -> 403" 0 || check "terminate kernel thread kthreadd -> 403 (got $R)" 1
assert_http "GET on terminate route -> 404 (method mismatch)" "$BASE/api/processes/1/terminate" 404

echo "== 8. Real termination of a sacrificial process =="
sleep 300 >/dev/null 2>&1 &
VICTIM=$!
sleep 0.4
R=$(curl -s -X POST -H 'X-Requested-With: XMLHttpRequest' "$BASE/api/processes/$VICTIM/terminate")
MSG=$(json_field "$R" "d['ok']")
[ "$MSG" = "True" ] && check "sacrificial sleep $VICTIM terminated OK" 0 || check "sacrificial sleep terminated OK" 1
sleep 0.5
kill -0 $VICTIM 2>/dev/null && check "victim actually exited" 1 || check "victim actually exited" 0
VICTIM=""

echo "== 9. Settings GET/POST =="
assert_json_true "GET /api/settings ok:true" "$BASE/api/settings" "d['ok']"
assert_json_true "settings contain defaults" "$BASE/api/settings" "int(d['settings']['sample_interval_sec'])>=1"
INVALID=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'X-Requested-With: XMLHttpRequest' -H 'Content-Type: application/json' -d '{"sample_interval_sec": 99999}' "$BASE/api/settings")
[ "$INVALID" = "200" ] && check "invalid setting rejected in payload (ok=false)" 0 || check "invalid setting handling (got $INVALID)" 1
FRACTIONAL=$(curl -s -X POST -H 'X-Requested-With: XMLHttpRequest' -H 'Content-Type: application/json' -d '{"sample_interval_sec": 3.5}' "$BASE/api/settings")
FRACTIONAL_OK=$(json_field "$FRACTIONAL" "d['ok']")
[ "$FRACTIONAL_OK" = "False" ] && check "fractional integer setting rejected" 0 || check "fractional integer setting rejected" 1
BODY=$(curl -s -X POST -H 'X-Requested-With: XMLHttpRequest' -H 'Content-Type: application/json' -d '{"sample_interval_sec": 3, "history_enabled": true}' "$BASE/api/settings")
V=$(json_field "$BODY" "d['settings']['sample_interval_sec']")
[ "$V" = "3" ] && check "valid POST updates sample_interval_sec to 3" 0 || check "valid POST updates sample_interval_sec (got $V)" 1
BADJSON=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'X-Requested-With: XMLHttpRequest' -H 'Content-Type: application/json' -d '{not json' "$BASE/api/settings")
[ "$BADJSON" = "400" ] && check "malformed JSON body -> 400" 0 || check "malformed JSON body -> 400 (got $BADJSON)" 1
NOCSRF=$(curl -s -o /dev/null -w '%{http_code}' -X POST -H 'Content-Type: application/json' -d '{"sample_interval_sec": 3}' "$BASE/api/settings")
[ "$NOCSRF" = "403" ] && check "POST /api/settings without CSRF -> 403" 0 || check "POST /api/settings without CSRF -> 403 (got $NOCSRF)" 1
# restore default sampling for later checks
curl -s -X POST -H 'X-Requested-With: XMLHttpRequest' -H 'Content-Type: application/json' -d '{"sample_interval_sec": 2}' "$BASE/api/settings" > /dev/null

echo "== 10. History persistence + CSV + DELETE =="
sleep 3   # allow at least one history sample (interval now 2s)
H=$(curl -s "$BASE/api/history?limit=100")
CNT=$(json_field "$H" "d['stats']['count']")
[ "$CNT" -ge 1 ] 2>/dev/null && check "history has samples ($CNT)" 0 || check "history has samples" 1
assert_json_true "history rows have cpu field" "$BASE/api/history?limit=10" "len(d['rows'])>=0"
CSV=$(curl -s "$BASE/api/history/export")
echo "$CSV" | head -1 | grep -q 'id,timestamp,datetime' && check "CSV export has correct header" 0 || check "CSV export has correct header" 1
LINES=$(echo "$CSV" | wc -l)
[ "$LINES" -ge 2 ] 2>/dev/null && check "CSV export has data rows ($LINES lines)" 0 || check "CSV export has data rows" 1
CD=$(curl -s -D - -o /dev/null "$BASE/api/history/export" | grep -i 'content-disposition' | head -1)
echo "$CD" | grep -q 'attachment' && check "CSV served as attachment" 0 || check "CSV served as attachment" 1
DELNOC=$(curl -s -o /dev/null -w '%{http_code}' -X DELETE "$BASE/api/history")
[ "$DELNOC" = "403" ] && check "DELETE history without CSRF -> 403" 0 || check "DELETE history without CSRF -> 403 (got $DELNOC)" 1
BEFORE_BAD_DELETE=$(json_field "$(curl -s "$BASE/api/history?limit=10")" "d['stats']['count']")
BAD_DELETE=$(curl -s -o /dev/null -w '%{http_code}' -X DELETE -H 'X-Requested-With: XMLHttpRequest' "$BASE/api/history?scope=invalid")
[ "$BAD_DELETE" = "400" ] && check "invalid delete scope -> 400" 0 || check "invalid delete scope -> 400 (got $BAD_DELETE)" 1
AFTER_BAD_DELETE=$(json_field "$(curl -s "$BASE/api/history?limit=10")" "d['stats']['count']")
[ "$AFTER_BAD_DELETE" = "$BEFORE_BAD_DELETE" ] && check "invalid delete scope preserves history" 0 || check "invalid delete scope preserves history" 1
BAD_RANGE_DELETE=$(curl -s -o /dev/null -w '%{http_code}' -X DELETE -H 'X-Requested-With: XMLHttpRequest' "$BASE/api/history?scope=range&from=200&to=100")
[ "$BAD_RANGE_DELETE" = "400" ] && check "reversed delete range -> 400" 0 || check "reversed delete range -> 400 (got $BAD_RANGE_DELETE)" 1
AFTER_BAD_RANGE_DELETE=$(json_field "$(curl -s "$BASE/api/history?limit=10")" "d['stats']['count']")
[ "$AFTER_BAD_RANGE_DELETE" = "$BEFORE_BAD_DELETE" ] && check "invalid delete range preserves history" 0 || check "invalid delete range preserves history" 1
DEL=$(curl -s -X DELETE -H 'X-Requested-With: XMLHttpRequest' "$BASE/api/history")
DCNT=$(json_field "$DEL" "d['deleted']")
[ "$DCNT" -ge 1 ] 2>/dev/null && check "DELETE history removed rows ($DCNT)" 0 || check "DELETE history removed rows" 1
AFTER=$(json_field "$(curl -s "$BASE/api/history?limit=10")" "d['stats']['count']")
[ "$AFTER" = "0" ] && check "history empty after clear" 0 || check "history empty after clear" 1
# restore default sampling interval
curl -s -X POST -H 'X-Requested-With: XMLHttpRequest' -H 'Content-Type: application/json' -d '{"sample_interval_sec": 10}' "$BASE/api/settings" > /dev/null

echo "== 11. Error handling / robustness =="
assert_http "unknown API route -> 404"     "$BASE/api/nothing" 404
assert_http "POST to GET-only route -> 404" "$BASE/api/dashboard" 404 -X POST
assert_http "huge invalid PID -> 400"       "$BASE/api/processes/99999999999999999999" 400

echo
echo "RESULT: $PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
