#include "ApiRoutes.h"
#include "Config.h"
#include "DatabaseManager.h"
#include "MonitorService.h"
#include "ProcessManager.h"
#include "ProcessMonitor.h"
#include "SystemMonitor.h"
#include "Utils.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <functional>
#include <sstream>
#include <unordered_map>
#include <unistd.h>

namespace {

double kbToMb(long long kb) { return kb / 1024.0; }
double bytesToGb(double bytes) { return bytes / (1024.0 * 1024.0 * 1024.0); }

std::string joinedList(const std::vector<std::string>& items) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i) out += ", ";
        out += items[i];
    }
    return out;
}

bool integerInRange(const Json& value, long long minValue, long long maxValue,
                    long long& result) {
    if (!value.isNumber()) return false;
    double number = value.asDouble();
    if (!std::isfinite(number) || std::trunc(number) != number ||
        number < static_cast<double>(minValue) || number > static_cast<double>(maxValue))
        return false;
    result = static_cast<long long>(number);
    return true;
}

std::string escapeHtml(const std::string& value) {
    std::string escaped;
    escaped.reserve(value.size());
    for (char c : value) {
        switch (c) {
            case '&': escaped += "&amp;"; break;
            case '<': escaped += "&lt;"; break;
            case '>': escaped += "&gt;"; break;
            case '"': escaped += "&quot;"; break;
            case '\'': escaped += "&#39;"; break;
            default: escaped += c; break;
        }
    }
    return escaped;
}

}  // namespace

ApiRoutes::ApiRoutes(const Config& config, std::shared_ptr<SystemMonitor> system,
                     std::shared_ptr<ProcessMonitor> processes,
                     std::shared_ptr<ProcessManager> processManager,
                     std::shared_ptr<DatabaseManager> database,
                     std::shared_ptr<MonitorService> monitor, HttpServer& server)
    : config_(config),
      system_(std::move(system)),
      processes_(std::move(processes)),
      processManager_(std::move(processManager)),
      database_(std::move(database)),
      monitor_(std::move(monitor)),
      server_(server) {}

void ApiRoutes::registerAll() {
    server_.addRoute("GET", "/api/dashboard",
                     [this](const HttpRequest& r) { return dashboard(r); });
    server_.addRoute("GET", "/api/processes",
                     [this](const HttpRequest& r) { return processList(r); });
    server_.addRoute("GET", "/api/processes/{pid}",
                     [this](const HttpRequest& r) { return processDetail(r); });
    server_.addRoute("POST", "/api/processes/{pid}/terminate",
                     [this](const HttpRequest& r) { return terminateProcess(r); });
    server_.addRoute("GET", "/api/resources",
                     [this](const HttpRequest& r) { return resources(r); });
    server_.addRoute("GET", "/api/cpu", [this](const HttpRequest& r) { return cpuEndpoint(r); });
    server_.addRoute("GET", "/api/memory",
                     [this](const HttpRequest& r) { return memoryEndpoint(r); });
    server_.addRoute("GET", "/api/disk", [this](const HttpRequest& r) { return diskEndpoint(r); });
    server_.addRoute("GET", "/api/process-tree",
                     [this](const HttpRequest& r) { return processTree(r); });
    server_.addRoute("GET", "/api/history", [this](const HttpRequest& r) { return history(r); });
    server_.addRoute("GET", "/api/history/export",
                     [this](const HttpRequest& r) { return historyExport(r); });
    server_.addRoute("DELETE", "/api/history",
                     [this](const HttpRequest& r) { return historyDelete(r); });
    server_.addRoute("GET", "/api/settings",
                     [this](const HttpRequest& r) { return settingsGet(r); });
    server_.addRoute("POST", "/api/settings",
                     [this](const HttpRequest& r) { return settingsPost(r); });
    server_.addRoute("GET", "/api/system",
                     [this](const HttpRequest& r) { return systemEndpoint(r); });
    server_.addRoute("GET", "/api/health", [this](const HttpRequest& r) { return health(r); });
    server_.setStaticHandler([this](const HttpRequest& r) { return serveStatic(r); });
}

// ---- small helpers -------------------------------------------------------------

HttpResponse ApiRoutes::okJson(const Json& j, int status) {
    return HttpResponse::json(status, j.dump());
}

bool ApiRoutes::csrfOk(const HttpRequest& req, HttpResponse& reject) const {
    if (req.header("x-requested-with") != "XMLHttpRequest") {
        reject = HttpResponse::error(403, "CSRF protection: missing X-Requested-With header.");
        return false;
    }
    std::string origin = req.header("origin");
    if (!origin.empty()) {
        std::string originHost = origin;
        size_t scheme = originHost.find("://");
        if (scheme != std::string::npos) originHost = originHost.substr(scheme + 3);
        if (originHost != req.header("host")) {
            reject = HttpResponse::error(403, "CSRF protection: cross-origin request rejected.");
            return false;
        }
    }
    return true;
}

bool ApiRoutes::parsePid(const HttpRequest& req, int& outPid, HttpResponse& reject) const {
    auto it = req.routeParams.find("pid");
    if (it == req.routeParams.end()) {
        reject = HttpResponse::error(400, "Missing PID in request path.");
        return false;
    }
    long long pid = 0;
    if (!util::parseIntSafe(it->second, pid) || pid < 1 || pid > 4194304) {
        reject = HttpResponse::error(400, "Invalid PID value: '" + it->second +
                                             "'. Expected a positive integer.");
        return false;
    }
    outPid = static_cast<int>(pid);
    return true;
}

Json ApiRoutes::systemInfoJson() const {
    SystemInfo info = system_->info();
    Json j = Json::object();
    j.set("hostname", Json::str(info.hostname));
    j.set("distro", Json::str(info.distro));
    j.set("kernel", Json::str(info.kernel));
    j.set("kernel_version", Json::str(info.kernelVersion));
    j.set("arch", Json::str(info.arch));
    j.set("cpu_model", Json::str(info.cpuModel));
    j.set("core_count", Json::number(info.coreCount));
    j.set("uptime_seconds", Json::number(static_cast<double>(info.uptimeSeconds)));
    j.set("uptime_human", Json::str(util::formatDuration(info.uptimeSeconds)));
    Json load = Json::object();
    load.set("one", Json::number(info.load1));
    load.set("five", Json::number(info.load5));
    load.set("fifteen", Json::number(info.load15));
    j.set("load", load);
    j.set("boot_time", Json::str(util::formatEpoch(info.bootEpoch)));
    return j;
}

Json ApiRoutes::memoryJson() const {
    MemorySnapshot m = system_->memory();
    Json j = Json::object();
    j.set("total_mb", Json::number(kbToMb(m.totalKb)));
    j.set("used_mb", Json::number(kbToMb(m.usedKb)));
    j.set("available_mb", Json::number(kbToMb(m.availableKb)));
    j.set("free_mb", Json::number(kbToMb(m.freeKb)));
    j.set("buffers_mb", Json::number(kbToMb(m.buffersKb)));
    j.set("cached_mb", Json::number(kbToMb(m.cachedKb)));
    j.set("swap_total_mb", Json::number(kbToMb(m.swapTotalKb)));
    j.set("swap_used_mb", Json::number(kbToMb(m.swapUsedKb)));
    j.set("usage_percent", Json::number(m.usagePercent));
    return j;
}

Json ApiRoutes::cpuJson() const {
    CpuUsage c = system_->cpu();
    Json j = Json::object();
    j.set("overall_percent", Json::number(c.overallPercent));
    j.set("core_count", Json::number(c.coreCount));
    Json cores = Json::array();
    for (double core : c.corePercents) cores.push(Json::number(core));
    j.set("per_core", cores);
    return j;
}

Json ApiRoutes::disksJson() const {
    Json arr = Json::array();
    for (const auto& d : system_->disks()) {
        Json j = Json::object();
        j.set("device", Json::str(d.device));
        j.set("mount_point", Json::str(d.mountPoint));
        j.set("fs_type", Json::str(d.fsType));
        j.set("total_gb", Json::number(bytesToGb(d.totalBytes)));
        j.set("used_gb", Json::number(bytesToGb(d.usedBytes)));
        j.set("available_gb", Json::number(bytesToGb(d.availableBytes)));
        j.set("used_percent", Json::number(d.usedPercent));
        arr.push(std::move(j));
    }
    return arr;
}

Json ApiRoutes::processToJson(const ProcessInfo& p, bool detailed) const {
    Json j = Json::object();
    j.set("pid", Json::number(p.pid));
    j.set("ppid", Json::number(p.ppid));
    j.set("name", Json::str(p.name));
    j.set("user", Json::str(p.user));
    j.set("uid", Json::number(static_cast<double>(p.uid)));
    j.set("state", Json::str(std::string(1, p.state)));
    j.set("state_name", Json::str(p.stateName));
    j.set("cpu", Json::number(p.cpuPercent));
    j.set("rss_mb", Json::number(kbToMb(p.rssKb)));
    j.set("mem_percent", Json::number(p.memPercent));
    j.set("virt_mb", Json::number(kbToMb(p.virtKb)));
    j.set("threads", Json::number(p.threads));
    j.set("cpu_time_seconds", Json::number(p.cpuTimeSeconds));
    j.set("start_time", Json::str(p.startTime));
    j.set("priority", Json::number(p.priority));
    j.set("nice", Json::number(p.nice));
    j.set("kernel_thread", Json::boolean(p.cmdline.empty()));
    if (detailed) {
        j.set("cmdline", Json::str(p.cmdline));
        j.set("exe_path", Json::str(p.exePath));
        j.set("open_fds", Json::number(p.openFds));
    }
    return j;
}

Json ApiRoutes::stateCountsJson(const ProcessSnapshot& s) const {
    Json j = Json::object();
    j.set("total", Json::number(s.total));
    j.set("running", Json::number(s.running));
    j.set("sleeping", Json::number(s.sleeping));
    j.set("stopped", Json::number(s.stopped));
    j.set("zombie", Json::number(s.zombie));
    j.set("idle", Json::number(s.idle));
    j.set("other", Json::number(s.other));
    return j;
}

// ---- GET /api/dashboard ----------------------------------------------------------

HttpResponse ApiRoutes::dashboard(const HttpRequest&) {
    CpuUsage cpu = system_->cpu();
    MemorySnapshot mem = system_->memory();
    ProcessSnapshot snap = processes_->snapshot();
    SystemInfo info = system_->info();

    Json cards = Json::object();
    cards.set("total_processes", Json::number(snap.total));
    cards.set("running_processes", Json::number(snap.running));
    cards.set("sleeping_processes", Json::number(snap.sleeping));
    cards.set("stopped_processes", Json::number(snap.stopped));
    cards.set("zombie_processes", Json::number(snap.zombie));
    cards.set("cpu_usage", Json::number(cpu.overallPercent));
    cards.set("cpu_cores", Json::number(info.coreCount));
    cards.set("ram_usage", Json::number(mem.usagePercent));
    cards.set("memory_total_mb", Json::number(kbToMb(mem.totalKb)));
    cards.set("memory_available_mb", Json::number(kbToMb(mem.availableKb)));
    cards.set("memory_used_mb", Json::number(kbToMb(mem.usedKb)));

    Json historyArr = Json::array();
    for (const auto& point : monitor_->recentPoints(120)) {
        Json p = Json::object();
        p.set("t", Json::number(static_cast<double>(point.timestampMs)));
        p.set("cpu", Json::number(point.cpuPercent));
        p.set("mem", Json::number(point.memoryPercent));
        historyArr.push(std::move(p));
    }

    auto topList = [&snap](bool byCpu) {
        std::vector<ProcessInfo> list = snap.processes;
        if (byCpu) {
            std::partial_sort(list.begin(), list.begin() + std::min<size_t>(5, list.size()),
                              list.end(), [](const ProcessInfo& a, const ProcessInfo& b) {
                                  return a.cpuPercent > b.cpuPercent;
                              });
        } else {
            std::partial_sort(list.begin(), list.begin() + std::min<size_t>(5, list.size()),
                              list.end(), [](const ProcessInfo& a, const ProcessInfo& b) {
                                  return a.rssKb > b.rssKb;
                              });
        }
        Json arr = Json::array();
        for (size_t i = 0; i < std::min<size_t>(5, list.size()); ++i) {
            Json p = Json::object();
            p.set("pid", Json::number(list[i].pid));
            p.set("name", Json::str(list[i].name));
            p.set("cpu", Json::number(list[i].cpuPercent));
            p.set("rss_mb", Json::number(kbToMb(list[i].rssKb)));
            arr.push(std::move(p));
        }
        return arr;
    };

    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("cards", std::move(cards));
    j.set("cpu_history", std::move(historyArr));
    j.set("process_states", stateCountsJson(snap));
    j.set("top_cpu", topList(true));
    j.set("top_mem", topList(false));
    j.set("system", systemInfoJson());
    j.set("timestamp", Json::number(static_cast<double>(util::nowMillis())));
    return okJson(j);
}

// ---- GET /api/processes ------------------------------------------------------------

HttpResponse ApiRoutes::processList(const HttpRequest& req) {
    const std::string* searchParam = req.param("search");
    const std::string* stateParam = req.param("state");
    const std::string* sortParam = req.param("sort");
    const std::string* orderParam = req.param("order");
    const std::string* pageParam = req.param("page");
    const std::string* pageSizeParam = req.param("page_size");
    const std::string* freshParam = req.param("fresh");

    std::string search = searchParam ? util::toLower(*searchParam) : "";
    std::string state = stateParam ? util::toLower(*stateParam) : "all";
    std::string sortBy = sortParam ? *sortParam : "cpu";
    std::string order = orderParam ? util::toLower(*orderParam) : "desc";
    if (sortBy != "cpu" && sortBy != "mem" && sortBy != "pid" && sortBy != "name" &&
        sortBy != "state")
        sortBy = "cpu";
    bool ascending = order == "asc";
    if (sortBy == "name" && orderParam == nullptr) ascending = true;

    long long page = 1, pageSize = 50;
    if (pageParam) util::parseIntSafe(*pageParam, page);
    if (pageSizeParam) util::parseIntSafe(*pageSizeParam, pageSize);
    if (page < 1) page = 1;
    if (pageSize < 10) pageSize = 10;
    if (pageSize > 200) pageSize = 200;

    if (freshParam && *freshParam == "1") processes_->scan();
    ProcessSnapshot snap = processes_->snapshot();

    // ---- filter ----
    std::vector<ProcessInfo> filtered;
    filtered.reserve(snap.processes.size());
    for (const auto& p : snap.processes) {
        if (!search.empty()) {
            bool match = util::contains(util::toLower(p.name), search) ||
                         util::contains(std::to_string(p.pid), search) ||
                         util::contains(util::toLower(p.user), search);
            if (!match) continue;
        }
        if (!state.empty() && state != "all") {
            bool match = (state.size() == 1 &&
                          std::tolower(static_cast<unsigned char>(state[0])) ==
                              std::tolower(static_cast<unsigned char>(p.state))) ||
                         util::toLower(p.stateName) == state;
            if (!match) continue;
        }
        filtered.push_back(p);
    }

    // ---- sort ----
    // NOTE: the comparator must be a strict weak ordering. Writing
    // "ascending ? a < b : !(a < b)" is WRONG for equal elements (it returns
    // true in both directions) and makes std::sort run past the array bounds
    // (heap overflow). Compare in the requested direction instead.
    auto comparator = [&sortBy, ascending](const ProcessInfo& a, const ProcessInfo& b) -> bool {
        if (sortBy == "cpu") return ascending ? a.cpuPercent < b.cpuPercent : b.cpuPercent < a.cpuPercent;
        if (sortBy == "mem") return ascending ? a.rssKb < b.rssKb : b.rssKb < a.rssKb;
        if (sortBy == "pid") return ascending ? a.pid < b.pid : b.pid < a.pid;
        if (sortBy == "state") return ascending ? a.stateName < b.stateName : b.stateName < a.stateName;
        if (ascending) return util::toLower(a.name) < util::toLower(b.name);
        return util::toLower(b.name) < util::toLower(a.name);
    };
    std::sort(filtered.begin(), filtered.end(), comparator);

    // ---- paginate ----
    long long total = static_cast<long long>(filtered.size());
    long long totalPages = std::max<long long>(1, (total + pageSize - 1) / pageSize);
    if (page > totalPages) page = totalPages;
    long long start = (page - 1) * pageSize;
    long long end = std::min<long long>(total, start + pageSize);

    Json arr = Json::array();
    for (long long i = start; i < end; ++i) arr.push(processToJson(filtered[i], false));

    Json pagination = Json::object();
    pagination.set("page", Json::number(page));
    pagination.set("page_size", Json::number(pageSize));
    pagination.set("total", Json::number(total));
    pagination.set("total_pages", Json::number(totalPages));

    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("processes", std::move(arr));
    j.set("pagination", std::move(pagination));
    j.set("summary", stateCountsJson(snap));
    j.set("generated_at", Json::number(static_cast<double>(snap.generatedAtMs)));
    return okJson(j);
}

// ---- GET /api/processes/{pid} --------------------------------------------------------

HttpResponse ApiRoutes::processDetail(const HttpRequest& req) {
    int pid = 0;
    HttpResponse reject;
    if (!parsePid(req, pid, reject)) return reject;

    ProcessInfo info;
    if (!processes_->getProcess(pid, info)) {
        Json j = Json::object();
        j.set("ok", Json::boolean(false));
        j.set("error", Json::str("Process " + std::to_string(pid) +
                                 " was not found. It probably exited, or the PID was reused."));
        return okJson(j, 404);
    }

    Json j = processToJson(info, true);
    ProcessInfo parent;
    if (info.ppid > 0 && processes_->getProcess(info.ppid, parent))
        j.set("parent_name", Json::str(parent.name));
    else
        j.set("parent_name", Json::str(""));

    ProcessSnapshot snap = processes_->snapshot();
    int children = 0;
    for (const auto& p : snap.processes)
        if (p.ppid == pid) ++children;
    j.set("children_count", Json::number(children));
    j.set("ok", Json::boolean(true));
    return okJson(j);
}

// ---- POST /api/processes/{pid}/terminate ----------------------------------------------

HttpResponse ApiRoutes::terminateProcess(const HttpRequest& req) {
    HttpResponse reject;
    if (!csrfOk(req, reject)) return reject;

    int pid = 0;
    if (!parsePid(req, pid, reject)) return reject;

    ProcessManager::TerminateResult result = processManager_->terminate(pid);
    Json j = Json::object();
    j.set("ok", Json::boolean(result.ok));
    j.set("pid", Json::number(pid));
    j.set("message", Json::str(result.message));
    return okJson(j, result.httpStatus);
}

// ---- GET /api/resources, /api/cpu, /api/memory, /api/disk, /api/system ------------------

HttpResponse ApiRoutes::resources(const HttpRequest&) {
    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("cpu", cpuJson());
    j.set("memory", memoryJson());
    j.set("disks", disksJson());
    j.set("system", systemInfoJson());
    j.set("timestamp", Json::number(static_cast<double>(util::nowMillis())));
    return okJson(j);
}

HttpResponse ApiRoutes::cpuEndpoint(const HttpRequest&) {
    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("cpu", cpuJson());
    j.set("timestamp", Json::number(static_cast<double>(util::nowMillis())));
    return okJson(j);
}

HttpResponse ApiRoutes::memoryEndpoint(const HttpRequest&) {
    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("memory", memoryJson());
    j.set("timestamp", Json::number(static_cast<double>(util::nowMillis())));
    return okJson(j);
}

HttpResponse ApiRoutes::diskEndpoint(const HttpRequest&) {
    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("disks", disksJson());
    j.set("timestamp", Json::number(static_cast<double>(util::nowMillis())));
    return okJson(j);
}

HttpResponse ApiRoutes::systemEndpoint(const HttpRequest&) {
    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("system", systemInfoJson());
    return okJson(j);
}

// ---- GET /api/process-tree ---------------------------------------------------------------

HttpResponse ApiRoutes::processTree(const HttpRequest&) {
    ProcessSnapshot snap = processes_->snapshot();

    std::unordered_map<int, int> indexOf;
    for (size_t i = 0; i < snap.processes.size(); ++i)
        indexOf[snap.processes[i].pid] = static_cast<int>(i);

    std::unordered_map<int, std::vector<int>> children;
    std::vector<int> roots;
    for (const auto& p : snap.processes) {
        if (p.ppid <= 0 || p.ppid == p.pid || indexOf.find(p.ppid) == indexOf.end()) {
            roots.push_back(p.pid);  // missing parent -> becomes a visible root
        } else {
            children[p.ppid].push_back(p.pid);
        }
    }
    std::sort(roots.begin(), roots.end());
    for (auto& [parent, list] : children) std::sort(list.begin(), list.end());

    std::function<Json(int, int)> build = [&](int pid, int depth) -> Json {
        const ProcessInfo& p = snap.processes[static_cast<size_t>(indexOf[pid])];
        Json node = Json::object();
        node.set("pid", Json::number(p.pid));
        node.set("ppid", Json::number(p.ppid));
        node.set("name", Json::str(p.name));
        node.set("user", Json::str(p.user));
        node.set("state", Json::str(std::string(1, p.state)));
        node.set("state_name", Json::str(p.stateName));
        node.set("cpu", Json::number(p.cpuPercent));
        node.set("rss_mb", Json::number(kbToMb(p.rssKb)));
        node.set("kernel_thread", Json::boolean(p.cmdline.empty()));
        if (p.ppid > 0 && indexOf.find(p.ppid) == indexOf.end())
            node.set("orphan", Json::boolean(true));
        bool hasChildren = children.find(pid) != children.end();
        node.set("child_count",
                 Json::number(static_cast<long long>(hasChildren ? children[pid].size() : 0)));
        Json kids = Json::array();
        if (depth < 64 && hasChildren)
            for (int child : children[pid]) kids.push(build(child, depth + 1));
        node.set("children", std::move(kids));
        return node;
    };

    Json tree = Json::array();
    for (int root : roots) tree.push(build(root, 0));

    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("tree", std::move(tree));
    j.set("summary", stateCountsJson(snap));
    j.set("generated_at", Json::number(static_cast<double>(snap.generatedAtMs)));
    return okJson(j);
}

// ---- GET /api/history ---------------------------------------------------------------------

HttpResponse ApiRoutes::history(const HttpRequest& req) {
    const std::string* fromParam = req.param("from");
    const std::string* toParam = req.param("to");
    const std::string* limitParam = req.param("limit");

    long long from = 0, to = 0, limit = 3000;
    if ((fromParam && !util::parseIntSafe(*fromParam, from)) ||
        (toParam && !util::parseIntSafe(*toParam, to)) ||
        (limitParam && !util::parseIntSafe(*limitParam, limit)) || from < 0 || to < 0 ||
        limit < 1)
        return HttpResponse::error(400, "Invalid history range or limit.");
    if (limit > 20000) limit = 20000;
    if (to <= 0) to = static_cast<long long>(::time(nullptr));
    if (from > 0 && from > to)
        return HttpResponse::error(400, "History start time must not be after end time.");

    auto rows = database_->queryHistory(from, to, limit);

    Json arr = Json::array();
    double cpuSum = 0, memSum = 0, cpuMax = 0, memMax = 0;
    for (const auto& row : rows) {
        Json p = Json::object();
        p.set("t", Json::number(static_cast<double>(row.timestamp)));
        p.set("cpu", Json::number(row.cpuUsage));
        p.set("mem", Json::number(row.memoryUsage));
        p.set("total", Json::number(row.totalProcesses));
        p.set("running", Json::number(row.runningProcesses));
        p.set("sleeping", Json::number(row.sleepingProcesses));
        arr.push(std::move(p));
        cpuSum += row.cpuUsage;
        memSum += row.memoryUsage;
        cpuMax = std::max(cpuMax, row.cpuUsage);
        memMax = std::max(memMax, row.memoryUsage);
    }

    Json stats = Json::object();
    stats.set("count", Json::number(static_cast<double>(rows.size())));
    stats.set("avg_cpu", Json::number(rows.empty() ? 0.0 : cpuSum / rows.size()));
    stats.set("max_cpu", Json::number(cpuMax));
    stats.set("avg_mem", Json::number(rows.empty() ? 0.0 : memSum / rows.size()));
    stats.set("max_mem", Json::number(memMax));

    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("from", Json::number(static_cast<double>(from)));
    j.set("to", Json::number(static_cast<double>(to)));
    j.set("rows", std::move(arr));
    j.set("stats", std::move(stats));
    return okJson(j);
}

HttpResponse ApiRoutes::historyExport(const HttpRequest& req) {
    const std::string* fromParam = req.param("from");
    const std::string* toParam = req.param("to");
    long long from = 0, to = 0;
    if ((fromParam && !util::parseIntSafe(*fromParam, from)) ||
        (toParam && !util::parseIntSafe(*toParam, to)) || from < 0 || to < 0)
        return HttpResponse::error(400, "Invalid history export range.");
    if (to <= 0) to = static_cast<long long>(::time(nullptr));
    if (from > 0 && from > to)
        return HttpResponse::error(400, "History start time must not be after end time.");

    std::string csv = database_->exportCsv(from, to);
    HttpResponse resp = HttpResponse::text(200, csv);
    resp.contentType = "text/csv; charset=utf-8";
    resp.extraHeaders.push_back(
        {"Content-Disposition",
         "attachment; filename=\"monitoring_history_" +
             util::formatTime(::time(nullptr), "%Y%m%d_%H%M%S") + ".csv\""});
    return resp;
}

HttpResponse ApiRoutes::historyDelete(const HttpRequest& req) {
    HttpResponse reject;
    if (!csrfOk(req, reject)) return reject;

    const std::string* scopeParam = req.param("scope");
    std::string scope = scopeParam ? util::toLower(*scopeParam) : "all";
    if (scope != "all" && scope != "range")
        return HttpResponse::error(400, "Invalid history delete scope; expected 'all' or 'range'.");

    long long deleted = -1;
    std::string message;
    if (scope == "range") {
        long long from = 0, to = 0;
        const std::string* fromParam = req.param("from");
        const std::string* toParam = req.param("to");
        if ((fromParam && !util::parseIntSafe(*fromParam, from)) ||
            (toParam && !util::parseIntSafe(*toParam, to)) || from < 0 || to < 0)
            return HttpResponse::error(400, "Invalid history delete range.");
        if (to <= 0) to = static_cast<long long>(::time(nullptr));
        if (from > 0 && from > to)
            return HttpResponse::error(400, "History start time must not be after end time.");
        deleted = database_->deleteRange(from, to);
        message = "Deleted " + std::to_string(deleted < 0 ? 0 : deleted) +
                  " history rows in the selected time range.";
    } else {
        deleted = database_->clearHistory();
        message = "Deleted " + std::to_string(deleted < 0 ? 0 : deleted) + " history rows.";
    }

    if (deleted < 0) return HttpResponse::error(500, "Database error while clearing history.");

    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("deleted", Json::number(static_cast<double>(deleted)));
    j.set("message", Json::str(message));
    return okJson(j);
}

// ---- GET/POST /api/settings -----------------------------------------------------------------

HttpResponse ApiRoutes::settingsGet(const HttpRequest&) {
    Json settings = Json::object();
    for (const auto& [name, value] : database_->allSettings())
        settings.set(name, Json::str(value));

    double uptime = std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt_)
                        .count();
    Json meta = Json::object();
    meta.set("database_path", Json::str(database_->path()));
    meta.set("history_rows", Json::number(static_cast<double>(database_->historyCount())));
    meta.set("server_uptime_seconds", Json::number(uptime));
    meta.set("version", Json::str("1.0.0"));

    Json ranges = Json::object();
    Json sampleRange = Json::object();
    sampleRange.set("min", Json::number(1));
    sampleRange.set("max", Json::number(3600));
    ranges.set("sample_interval_sec", sampleRange);
    Json refreshRange = Json::object();
    refreshRange.set("min", Json::number(500));
    refreshRange.set("max", Json::number(60000));
    ranges.set("frontend_refresh_ms", refreshRange);

    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("settings", std::move(settings));
    j.set("meta", std::move(meta));
    j.set("ranges", std::move(ranges));
    return okJson(j);
}

HttpResponse ApiRoutes::settingsPost(const HttpRequest& req) {
    HttpResponse reject;
    if (!csrfOk(req, reject)) return reject;

    bool parseOk = false;
    Json body = Json::parse(req.body, &parseOk);
    if (!parseOk || !body.isObject())
        return HttpResponse::error(400, "Invalid JSON body for settings update.");

    std::vector<std::string> applied;
    std::vector<std::string> rejected;

    if (const Json* v = body.find("sample_interval_sec")) {
        long long n = 0;
        if (integerInRange(*v, 1, 3600, n) &&
            database_->setSetting("sample_interval_sec", std::to_string(n)))
            applied.push_back("sample_interval_sec");
        else
            rejected.push_back("sample_interval_sec (must be 1..3600)");
    }
    if (const Json* v = body.find("history_enabled")) {
        if (v->isBool()) {
            bool flag = v->asBool();
            if (database_->setSetting("history_enabled", flag ? "1" : "0"))
                applied.push_back("history_enabled");
            else
                rejected.push_back("history_enabled (database error)");
        } else if (v->isNumber()) {
            long long flag = 0;
            if (integerInRange(*v, 0, 1, flag) &&
                database_->setSetting("history_enabled", flag == 1 ? "1" : "0"))
                applied.push_back("history_enabled");
            else
                rejected.push_back("history_enabled (must be true/false or 0/1)");
        } else {
            rejected.push_back("history_enabled (must be true/false or 0/1)");
        }
    }
    if (const Json* v = body.find("frontend_refresh_ms")) {
        long long n = 0;
        if (integerInRange(*v, 500, 60000, n) &&
            database_->setSetting("frontend_refresh_ms", std::to_string(n)))
            applied.push_back("frontend_refresh_ms");
        else
            rejected.push_back("frontend_refresh_ms (must be 500..60000)");
    }
    if (const Json* v = body.find("protected_processes")) {
        if (v->isString()) {
            std::vector<std::string> cleaned;
            for (const auto& token : util::split(v->asString(), ',')) {
                std::string t = util::trim(token);
                std::string safe;
                for (char c : t)
                    if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ||
                        c == '.')
                        safe += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (!safe.empty() && safe.size() <= 64) cleaned.push_back(safe);
                if (cleaned.size() >= 24) break;
            }
            std::string joined;
            for (size_t i = 0; i < cleaned.size(); ++i) {
                if (i) joined += ",";
                joined += cleaned[i];
            }
            if (database_->setSetting("protected_processes", joined))
                applied.push_back("protected_processes");
            else
                rejected.push_back("protected_processes (database error)");
        } else {
            rejected.push_back("protected_processes (must be a comma-separated string)");
        }
    }

    Json settings = Json::object();
    for (const auto& [name, value] : database_->allSettings()) settings.set(name, Json::str(value));

    Json j = Json::object();
    j.set("ok", Json::boolean(rejected.empty()));
    j.set("applied", Json::str(applied.empty() ? "none" : joinedList(applied)));
    j.set("rejected", Json::str(rejected.empty() ? "none" : joinedList(rejected)));
    j.set("settings", std::move(settings));
    return okJson(j);
}

// ---- GET /api/health ------------------------------------------------------------------------

HttpResponse ApiRoutes::health(const HttpRequest&) {
    double uptime =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - startedAt_).count();
    Json dbInfo = Json::object();
    dbInfo.set("path", Json::str(database_->path()));
    dbInfo.set("history_rows", Json::number(static_cast<double>(database_->historyCount())));

    Json j = Json::object();
    j.set("ok", Json::boolean(true));
    j.set("status", Json::str("ok"));
    j.set("version", Json::str("1.0.0"));
    j.set("uptime_seconds", Json::number(uptime));
    j.set("server_pid", Json::number(static_cast<long long>(::getpid())));
    j.set("database", std::move(dbInfo));
    j.set("timestamp", Json::number(static_cast<double>(util::nowMillis())));
    return okJson(j);
}

// ---- static frontend -------------------------------------------------------------------------

std::string ApiRoutes::mimeTypeFor(const std::string& path) const {
    if (util::endsWith(path, ".html")) return "text/html; charset=utf-8";
    if (util::endsWith(path, ".css")) return "text/css; charset=utf-8";
    if (util::endsWith(path, ".js")) return "application/javascript; charset=utf-8";
    if (util::endsWith(path, ".json") || util::endsWith(path, ".map"))
        return "application/json; charset=utf-8";
    if (util::endsWith(path, ".svg")) return "image/svg+xml";
    if (util::endsWith(path, ".png")) return "image/png";
    if (util::endsWith(path, ".jpg") || util::endsWith(path, ".jpeg")) return "image/jpeg";
    if (util::endsWith(path, ".gif")) return "image/gif";
    if (util::endsWith(path, ".ico")) return "image/x-icon";
    if (util::endsWith(path, ".woff2")) return "font/woff2";
    if (util::endsWith(path, ".woff")) return "font/woff";
    if (util::endsWith(path, ".ttf")) return "font/ttf";
    if (util::endsWith(path, ".txt")) return "text/plain; charset=utf-8";
    return "application/octet-stream";
}

HttpResponse ApiRoutes::serveStatic(const HttpRequest& req) {
    if (req.method != "GET" && req.method != "HEAD")
        return HttpResponse::error(405, "Method not allowed for static resources.");

    std::string path = req.path.empty() ? "/" : req.path;
    for (const auto& seg : util::split(path, '/'))
        if (seg == "..") return HttpResponse::error(403, "Path traversal rejected.");

    std::string fsPath;
    if (path == "/" || path == "/index") {
        fsPath = config_.webRoot + "/templates/index.html";
    } else if (util::startsWith(path, "/static/")) {
        fsPath = config_.webRoot + path;
    } else if (path == "/favicon.ico") {
        fsPath = config_.webRoot + "/static/images/favicon.svg";
    } else {
        // Page routes: "/" and "/<page>[.html]" map to templates/<page>.html
        std::string name = path;
        if (!name.empty() && name.front() == '/') name.erase(0, 1);
        if (util::endsWith(name, ".html")) name = name.substr(0, name.size() - 5);
        bool valid = !name.empty();
        for (char c : name)
            if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') valid = false;
        if (!valid) return HttpResponse::error(404, "Page not found: " + path);
        fsPath = config_.webRoot + "/templates/" + name + ".html";
    }

    std::string content;
    if (!util::readFile(fsPath, content)) {
        std::string notFound =
            "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>404 - Not "
            "Found</title></head><body style=\"background:#0B1120;color:#F8FAFC;"
            "font-family:system-ui,sans-serif;display:flex;align-items:center;"
            "justify-content:center;height:100vh;margin:0\"><div style=\"text-align:center\">"
            "<h1 style=\"font-size:3rem;margin:0\">404</h1><p style=\"color:#94A3B8\">No "
            "resource at " + escapeHtml(req.path) + "</p><a href=\"/\" style=\"color:#3B82F6\">Back to "
            "dashboard</a></div></body></html>";
        return HttpResponse::html(404, notFound);
    }

    HttpResponse resp = HttpResponse::html(200, content);
    resp.contentType = mimeTypeFor(fsPath);
    if (util::startsWith(path, "/static/lib/"))
        resp.extraHeaders.push_back({"Cache-Control", "public, max-age=86400"});
    else if (util::startsWith(path, "/static/"))
        resp.extraHeaders.push_back({"Cache-Control", "public, max-age=60"});
    else
        resp.extraHeaders.push_back({"Cache-Control", "no-cache"});
    return resp;
}
