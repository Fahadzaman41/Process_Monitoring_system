#include "DatabaseManager.h"
#include "ProcessManager.h"

#include <csignal>
#include <cstdio>
#include <memory>
#include <sys/wait.h>
#include <unistd.h>

int main() {
    auto system = std::make_shared<SystemMonitor>();
    system->update();
    auto monitor = std::make_shared<ProcessMonitor>(system);
    monitor->scan();

    auto database = std::make_shared<DatabaseManager>();
    if (!database->open(":memory:")) {
        std::fprintf(stderr, "Could not open in-memory database: %s\n",
                     database->lastError().c_str());
        return 1;
    }
    ProcessManager manager(monitor, database);

    auto self = manager.terminate(static_cast<int>(::getpid()));
    if (self.ok || self.httpStatus != 400) {
        std::fprintf(stderr, "[FAIL] refusing to terminate the test process\n");
        return 1;
    }
    std::printf("[PASS] refusing to terminate the test process\n");

    pid_t child = ::fork();
    if (child < 0) {
        std::perror("fork");
        return 1;
    }
    if (child == 0) {
        for (;;) ::pause();
    }

    ProcessManager::TerminateResult terminated = manager.terminate(static_cast<int>(child));
    int childStatus = 0;
    if (terminated.ok) {
        if (::waitpid(child, &childStatus, 0) != child ||
            !WIFSIGNALED(childStatus) || WTERMSIG(childStatus) != SIGTERM) {
            std::fprintf(stderr, "[FAIL] child did not exit from SIGTERM\n");
            return 1;
        }
        std::printf("[PASS] pidfd sent SIGTERM to the intended child\n");
    } else if (terminated.httpStatus == 501) {
        ::kill(child, SIGKILL);
        ::waitpid(child, &childStatus, 0);
        std::printf("[SKIP] pidfd termination unavailable on this kernel\n");
    } else {
        ::kill(child, SIGKILL);
        ::waitpid(child, &childStatus, 0);
        std::fprintf(stderr, "[FAIL] child termination returned HTTP %d: %s\n",
                     terminated.httpStatus, terminated.message.c_str());
        return 1;
    }

    database->close();
    return 0;
}
