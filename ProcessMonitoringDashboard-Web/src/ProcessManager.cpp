#include "ProcessManager.h"
#include "DatabaseManager.h"
#include "Utils.h"

#include <cerrno>
#include <csignal>
#include <cstring>
#include <poll.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {

class ScopedFd {
public:
    explicit ScopedFd(int fd) : fd_(fd) {}
    ~ScopedFd() {
        if (fd_ >= 0) ::close(fd_);
    }

    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;

    int get() const { return fd_; }

private:
    int fd_;
};

}  // namespace

ProcessManager::ProcessManager(std::shared_ptr<ProcessMonitor> monitor,
                               std::shared_ptr<DatabaseManager> database)
    : monitor_(std::move(monitor)), database_(std::move(database)) {}

std::vector<std::string> ProcessManager::protectedNames() const {
    std::vector<std::string> names;
    if (!database_) return names;
    std::string raw = database_->getSetting("protected_processes",
                                            "init,systemd,kthreadd,sshd,cron,dbus-daemon");
    for (const auto& token : util::split(raw, ',')) {
        std::string cleaned = util::toLower(util::trim(token));
        if (!cleaned.empty()) names.push_back(cleaned);
    }
    return names;
}

bool ProcessManager::isProtectedName(const std::string& name) const {
    std::string lower = util::toLower(name);
    for (const auto& protectedName : protectedNames())
        if (protectedName == lower) return true;
    return false;
}

ProcessManager::TerminateResult ProcessManager::terminate(int pid) {
    TerminateResult result;

    if (pid <= 1) {
        result.httpStatus = 403;
        result.message = "PID 0 and PID 1 (init/systemd) are protected and cannot be terminated.";
        return result;
    }
    if (pid == ::getpid()) {
        result.httpStatus = 400;
        result.message = "Refusing to terminate the dashboard server itself (PID " +
                         std::to_string(pid) + ").";
        return result;
    }
    if (pid == ::getppid()) {
        result.httpStatus = 400;
        result.message = "Refusing to terminate the parent process (PID " + std::to_string(pid) +
                         ") that launched the dashboard.";
        return result;
    }

#if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
    int fd = static_cast<int>(::syscall(SYS_pidfd_open, pid, 0));
    if (fd < 0) {
        if (errno == ESRCH) {
            result.httpStatus = 404;
            result.message = "Process " + std::to_string(pid) + " no longer exists.";
        } else if (errno == EPERM) {
            result.httpStatus = 403;
            result.message = "Permission denied: cannot open a handle to process " +
                             std::to_string(pid) + ".";
        } else if (errno == ENOSYS) {
            result.httpStatus = 501;
            result.message = "Safe process termination requires Linux pidfd support.";
        } else {
            result.httpStatus = 500;
            result.message = std::string("pidfd_open() failed: ") + std::strerror(errno);
        }
        return result;
    }
    ScopedFd pidfd(fd);

    ProcessInfo info;
    if (!monitor_->getProcess(pid, info)) {
        result.httpStatus = 404;
        result.message = "Process " + std::to_string(pid) +
                         " does not exist or exited before it could be inspected.";
        return result;
    }

    // Kernel threads: no command line and spawned by kthreadd (ppid 2).
    if (info.cmdline.empty() && info.ppid <= 2) {
        result.httpStatus = 403;
        result.message = "'" + info.name + "' (PID " + std::to_string(pid) +
                         ") is a kernel thread and cannot be terminated.";
        return result;
    }

    if (isProtectedName(info.name)) {
        result.httpStatus = 403;
        result.message = "'" + info.name + "' (PID " + std::to_string(pid) +
                         ") is on the protected system-process list and cannot be terminated.";
        return result;
    }

    struct pollfd processState {};
    processState.fd = pidfd.get();
    processState.events = POLLIN;
    int pollResult = ::poll(&processState, 1, 0);
    if (pollResult < 0) {
        result.httpStatus = 500;
        result.message = std::string("poll() on process handle failed: ") + std::strerror(errno);
        return result;
    }
    if (pollResult > 0) {
        result.httpStatus = 404;
        result.message = "Process " + std::to_string(pid) +
                         " exited before the signal was sent.";
        return result;
    }

    if (::syscall(SYS_pidfd_send_signal, pidfd.get(), SIGTERM, nullptr, 0) != 0) {
        if (errno == EPERM) {
            result.httpStatus = 403;
            result.message = "SIGTERM was rejected by the kernel: permission denied (process "
                             "owned by uid " + std::to_string(info.uid) + ").";
        } else if (errno == ESRCH) {
            result.httpStatus = 404;
            result.message = "Process " + std::to_string(pid) +
                             " exited before the signal was sent.";
        } else if (errno == ENOSYS) {
            result.httpStatus = 501;
            result.message = "Safe process termination requires Linux pidfd support.";
        } else {
            result.httpStatus = 500;
            result.message = std::string("pidfd_send_signal() failed: ") + std::strerror(errno);
        }
        return result;
    }

    result.ok = true;
    result.httpStatus = 200;
    result.message = "SIGTERM sent to '" + info.name + "' (PID " + std::to_string(pid) +
                     "). The process will terminate unless it handles or ignores the signal.";
    return result;
#else
    result.httpStatus = 501;
    result.message = "Safe process termination requires Linux pidfd support.";
    return result;
#endif
}
