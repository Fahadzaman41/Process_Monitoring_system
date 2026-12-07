#pragma once
// =============================================================================
//  ApiRoutes.h - maps every HTTP route to its handler and serves the frontend
//
//  REST API (JSON, correct status codes, validated input):
//    GET    /api/dashboard                    overview cards + chart data
//    GET    /api/processes                    list w/ search, sort, filter, paging
//    GET    /api/processes/{pid}              single process detail
//    POST   /api/processes/{pid}/terminate    safe SIGTERM termination
//    GET    /api/resources                    cpu + memory + disk + system
//    GET    /api/cpu | /api/memory | /api/disk
//    GET    /api/process-tree                 parent/child hierarchy
//    GET    /api/history                      stored snapshots (date filter)
//    GET    /api/history/export               CSV download
//    DELETE /api/history                      clear history (CSRF-guarded)
//    GET/POST /api/settings                   application settings
//    GET    /api/system | /api/health
//
//  Security: localhost-only bind, CSRF guard (X-Requested-With + same-origin
//  check) on state-changing endpoints, strict PID validation, no shell exec.
// =============================================================================
#include <chrono>
#include <memory>
#include <string>

#include "HttpServer.h"
#include "Json.h"

class Config;
class SystemMonitor;
class ProcessMonitor;
class ProcessManager;
class DatabaseManager;
class MonitorService;
struct ProcessInfo;
struct ProcessSnapshot;

class ApiRoutes {
public:
    ApiRoutes(const Config& config, std::shared_ptr<SystemMonitor> system,
              std::shared_ptr<ProcessMonitor> processes,
              std::shared_ptr<ProcessManager> processManager,
              std::shared_ptr<DatabaseManager> database,
              std::shared_ptr<MonitorService> monitor, HttpServer& server);

    void registerAll();

private:
    // ---- handlers ----
    HttpResponse dashboard(const HttpRequest& req);
    HttpResponse processList(const HttpRequest& req);
    HttpResponse processDetail(const HttpRequest& req);
    HttpResponse terminateProcess(const HttpRequest& req);
    HttpResponse resources(const HttpRequest& req);
    HttpResponse cpuEndpoint(const HttpRequest& req);
    HttpResponse memoryEndpoint(const HttpRequest& req);
    HttpResponse diskEndpoint(const HttpRequest& req);
    HttpResponse processTree(const HttpRequest& req);
    HttpResponse history(const HttpRequest& req);
    HttpResponse historyExport(const HttpRequest& req);
    HttpResponse historyDelete(const HttpRequest& req);
    HttpResponse settingsGet(const HttpRequest& req);
    HttpResponse settingsPost(const HttpRequest& req);
    HttpResponse systemEndpoint(const HttpRequest& req);
    HttpResponse health(const HttpRequest& req);
    HttpResponse serveStatic(const HttpRequest& req);

    // ---- helpers ----
    bool csrfOk(const HttpRequest& req, HttpResponse& reject) const;
    bool parsePid(const HttpRequest& req, int& outPid, HttpResponse& reject) const;
    static HttpResponse okJson(const Json& j, int status = 200);
    Json processToJson(const ProcessInfo& p, bool detailed) const;
    Json systemInfoJson() const;
    Json memoryJson() const;
    Json cpuJson() const;
    Json disksJson() const;
    Json stateCountsJson(const ProcessSnapshot& s) const;
    std::string mimeTypeFor(const std::string& path) const;

    const Config& config_;
    std::shared_ptr<SystemMonitor> system_;
    std::shared_ptr<ProcessMonitor> processes_;
    std::shared_ptr<ProcessManager> processManager_;
    std::shared_ptr<DatabaseManager> database_;
    std::shared_ptr<MonitorService> monitor_;
    HttpServer& server_;
    std::chrono::steady_clock::time_point startedAt_ = std::chrono::steady_clock::now();
};
