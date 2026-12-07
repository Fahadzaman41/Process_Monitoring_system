#pragma once
// =============================================================================
//  Config.h - command line options + runtime path resolution
//
//  The server locates its assets without requiring a specific working
//  directory: webRoot is the first candidate containing templates/index.html
//  (cwd, exe dir, exe dir/.., exe dir/../..) and the SQLite file lives in the
//  first existing "database" directory (created next to the cwd otherwise).
// =============================================================================
#include <string>

struct Config {
    std::string host = "127.0.0.1";  // localhost only, by design
    int port = 8080;
    std::string dbPath;              // resolved by resolvePaths()
    std::string webRoot;             // resolved by resolvePaths()
    bool allowRoot = false;
    bool helpRequested = false;

    void resolvePaths();
    static bool fromArgs(int argc, char** argv, Config& out, std::string& error);
    static std::string usageText();
};
