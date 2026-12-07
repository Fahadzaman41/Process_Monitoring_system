// =============================================================================
//  main.cpp - Process Monitoring Dashboard entry point
//
//  Startup sequence:
//    1. parse CLI options, refuse to run as root (unless --allow-root)
//    2. open SQLite database (auto-creates tables + default settings)
//    3. take first real system/process samples from /proc
//    4. start the background MonitorService sampling thread
//    5. register the REST API + static frontend routes
//    6. run the HTTP server (Ctrl+C / SIGTERM -> graceful shutdown)
// =============================================================================
#include "ApiRoutes.h"
#include "Config.h"
#include "DatabaseManager.h"
#include "HttpServer.h"
#include "MonitorService.h"
#include "ProcessManager.h"
#include "ProcessMonitor.h"
#include "SystemMonitor.h"
#include "Utils.h"

#include <csignal>
#include <cstdio>
#include <memory>
#include <unistd.h>

static volatile sig_atomic_t gStop = 0;
static HttpServer* gServer = nullptr;

extern "C" void handleSignal(int) {
    gStop = 1;
    if (gServer) gServer->stop();  // only flips an atomic bool: async-signal-safe
}

int main(int argc, char* argv[]) {
    // Line-buffer stdout so the startup banner appears immediately even when
    // output is piped or redirected (e.g. nohup ./ProcessMonitoringDashboard &).
    setvbuf(stdout, nullptr, _IOLBF, 0);

    Config config;
    std::string parseError;
    if (!Config::fromArgs(argc, argv, config, parseError)) {
        std::fprintf(stderr, "Error: %s\n\n%s", parseError.c_str(), Config::usageText().c_str());
        return 1;
    }
    if (config.helpRequested) {
        std::printf("%s", Config::usageText().c_str());
        return 0;
    }
    config.resolvePaths();

    if (::geteuid() == 0 && !config.allowRoot) {
        std::fprintf(stderr,
                     "SECURITY: refusing to run as root.\n"
                     "This dashboard can terminate processes, so run it as a normal user.\n"
                     "Explicit override (not recommended): --allow-root\n");
        return 1;
    }

    // ---- database ----
    auto database = std::make_shared<DatabaseManager>();
    if (!database->open(config.dbPath)) {
        std::fprintf(stderr, "FATAL: cannot open database '%s': %s\n", config.dbPath.c_str(),
                     database->lastError().c_str());
        return 1;
    }

    // ---- monitors (real /proc data) ----
    auto system = std::make_shared<SystemMonitor>();
    system->update();  // first sample (includes a short internal settle delay)

    auto processes = std::make_shared<ProcessMonitor>(system);
    processes->scan();

    auto processManager = std::make_shared<ProcessManager>(processes, database);
    auto monitor = std::make_shared<MonitorService>(system, processes, database);

    // ---- HTTP server + routes ----
    HttpServer server(config.host, config.port);
    gServer = &server;
    ApiRoutes api(config, system, processes, processManager, database, monitor, server);
    api.registerAll();

    monitor->start();

    if (!server.start()) {
        std::fprintf(stderr, "FATAL: cannot bind to %s:%d (is another instance running?)\n",
                     config.host.c_str(), config.port);
        return 1;
    }

    std::signal(SIGINT, handleSignal);
    std::signal(SIGTERM, handleSignal);

    std::printf("\n");
    std::printf("============================================================\n");
    std::printf("  Process Monitoring Dashboard v1.0.0  (C++17 backend)\n");
    std::printf("  ----------------------------------------------------------\n");
    std::printf("  Open in Google Chrome :  http://127.0.0.1:%d\n", server.port());
    std::printf("  Web root              :  %s\n", config.webRoot.c_str());
    std::printf("  SQLite database       :  %s\n", database->path().c_str());
    std::printf("  History sampling      :  every %s seconds (configurable in Settings)\n",
                database->getSetting("sample_interval_sec", "10").c_str());
    std::printf("  Press Ctrl+C to stop the server.\n");
    std::printf("============================================================\n\n");

    server.run();  // blocks until stop() is triggered by a signal

    std::printf("\nShutting down ...\n");
    monitor->stop();
    database->close();
    gServer = nullptr;
    std::printf("Shutdown complete.\n");
    return 0;
}
