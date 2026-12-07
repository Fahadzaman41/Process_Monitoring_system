#pragma once
// =============================================================================
//  ProcessManager.h - SAFE process termination on top of POSIX signals
//
//  Security rules enforced here:
//    - PID must be a positive integer (validated at the route layer too)
//    - PID 0/1 (init/systemd), the dashboard itself and its parent are refused
//    - kernel threads (empty cmdline, parent <= 2) are refused
//    - names on the configurable protected list (SQLite setting
//      "protected_processes") are refused
//    - only kill(pid, SIGTERM) is ever issued - no system()/popen(), so no
//      shell injection is possible by design
//    - EPERM/ESRCH from the kernel are mapped to proper HTTP responses
// =============================================================================
#include <memory>
#include <string>
#include <vector>

#include "ProcessMonitor.h"

class DatabaseManager;

class ProcessManager {
public:
    struct TerminateResult {
        bool ok = false;
        int httpStatus = 200;
        std::string message;
    };

    ProcessManager(std::shared_ptr<ProcessMonitor> monitor,
                   std::shared_ptr<DatabaseManager> database);

    TerminateResult terminate(int pid);

    // Parses the comma-separated protected list from the settings table.
    std::vector<std::string> protectedNames() const;
    bool isProtectedName(const std::string& name) const;

private:
    std::shared_ptr<ProcessMonitor> monitor_;
    std::shared_ptr<DatabaseManager> database_;
};
