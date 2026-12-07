#include "Config.h"
#include "Utils.h"

#include <cstdio>
#include <unistd.h>

bool Config::fromArgs(int argc, char** argv, Config& out, std::string& error) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto value = [&]() -> std::string {
            if (i + 1 < argc) return argv[++i];
            return "";
        };
        if (arg == "--help" || arg == "-h") {
            out.helpRequested = true;
        } else if (arg == "--port") {
            std::string v = value();
            long long p = 0;
            if (!util::parseIntSafe(v, p) || p < 1 || p > 65535) {
                error = "Invalid --port value: '" + v + "' (expected 1..65535)";
                return false;
            }
            out.port = static_cast<int>(p);
        } else if (arg == "--host") {
            std::string v = value();
            if (v.empty()) {
                error = "Missing value for --host";
                return false;
            }
            out.host = v;
        } else if (arg == "--db") {
            std::string v = value();
            if (v.empty()) {
                error = "Missing value for --db";
                return false;
            }
            out.dbPath = v;
        } else if (arg == "--web-root") {
            std::string v = value();
            if (v.empty()) {
                error = "Missing value for --web-root";
                return false;
            }
            out.webRoot = v;
        } else if (arg == "--allow-root") {
            out.allowRoot = true;
        } else {
            error = "Unknown option: '" + arg + "'";
            return false;
        }
    }
    return true;
}

std::string Config::usageText() {
    return
        "Usage: ProcessMonitoringDashboard [options]\n"
        "\n"
        "Options:\n"
        "  --port <1..65535>   TCP port to listen on (default 8080; if busy the next port is used)\n"
        "  --host <address>    Bind address (default 127.0.0.1 - localhost only)\n"
        "  --db <file>         Path to the SQLite database (default <project>/database/monitoring.db)\n"
        "  --web-root <dir>    Directory containing templates/ and static/ (auto-detected)\n"
        "  --allow-root        Explicit override to permit running as root (NOT recommended)\n"
        "  -h, --help          Show this help\n";
}

void Config::resolvePaths() {
    std::string exeDir = util::exeDirectory();

    // ---- web root: first candidate that contains templates/index.html ----
    if (!webRoot.empty()) {
        // user-specified: use as-is
    } else {
        std::string cwd = ".";
        char buf[4096];
        if (::getcwd(buf, sizeof(buf))) cwd = buf;
        const std::string candidates[] = {cwd, exeDir, exeDir + "/..", exeDir + "/../.."};
        bool found = false;
        for (const auto& candidate : candidates) {
            if (util::fileExists(candidate + "/templates/index.html")) {
                webRoot = candidate;
                found = true;
                break;
            }
        }
        if (!found) webRoot = cwd;  // static handler will return 404s for pages
    }
    if (!webRoot.empty() && webRoot.back() == '/') webRoot.pop_back();

    // ---- database path ----
    if (!dbPath.empty()) {
        std::string dir = util::directoryOf(dbPath);
        if (!dir.empty() && dir != "." && !util::fileExists(dir)) util::mkdirRecursive(dir);
        return;
    }
    std::string cwd = ".";
    char buf[4096];
    if (::getcwd(buf, sizeof(buf))) cwd = buf;
    const std::string candidates[] = {cwd + "/database", exeDir + "/../database",
                                      exeDir + "/database"};
    for (const auto& candidate : candidates) {
        if (util::fileExists(candidate)) {
            dbPath = candidate + "/monitoring.db";
            return;
        }
    }
    util::mkdirRecursive(cwd + "/database");
    dbPath = cwd + "/database/monitoring.db";
}
