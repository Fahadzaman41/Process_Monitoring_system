#include "HttpServer.h"
#include "Json.h"
#include "Utils.h"

#include <arpa/inet.h>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace {

constexpr size_t kMaxHeaderBytes = 32 * 1024;
constexpr size_t kMaxBodyBytes = 256 * 1024;

const char* statusText(int code) {
    switch (code) {
        case 200: return "OK";
        case 201: return "Created";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 409: return "Conflict";
        case 413: return "Payload Too Large";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        case 501: return "Not Implemented";
        case 503: return "Service Unavailable";
        default:  return "Unknown";
    }
}

}  // namespace

// ---- response factories -------------------------------------------------------

HttpResponse HttpResponse::json(int status, const std::string& body) {
    HttpResponse r;
    r.status = status;
    r.contentType = "application/json; charset=utf-8";
    r.body = body;
    return r;
}

HttpResponse HttpResponse::html(int status, const std::string& body) {
    HttpResponse r;
    r.status = status;
    r.contentType = "text/html; charset=utf-8";
    r.body = body;
    return r;
}

HttpResponse HttpResponse::text(int status, const std::string& body) {
    HttpResponse r;
    r.status = status;
    r.contentType = "text/plain; charset=utf-8";
    r.body = body;
    return r;
}

HttpResponse HttpResponse::error(int status, const std::string& message) {
    Json j = Json::object();
    j.set("ok", Json::boolean(false));
    j.set("error", Json::str(message));
    return json(status, j.dump());
}

// ---- server lifecycle -----------------------------------------------------------

HttpServer::HttpServer(std::string host, int port)
    : host_(std::move(host)), requestedPort_(port) {}

HttpServer::~HttpServer() {
    if (listenFd_ >= 0) ::close(listenFd_);
}

void HttpServer::addRoute(const std::string& method, const std::string& pattern,
                          Handler handler) {
    Route r;
    r.method = method;
    r.handler = std::move(handler);
    for (const auto& seg : util::split(pattern, '/'))
        if (!seg.empty()) r.segments.push_back(seg);
    routes_.push_back(std::move(r));
}

bool HttpServer::matchRoute(const Route& route, const std::vector<std::string>& pathSegs,
                            std::map<std::string, std::string>& outParams) {
    if (route.segments.size() != pathSegs.size()) return false;
    for (size_t i = 0; i < route.segments.size(); ++i) {
        const std::string& pattern = route.segments[i];
        if (pattern.size() >= 2 && pattern.front() == '{' && pattern.back() == '}') {
            outParams[pattern.substr(1, pattern.size() - 2)] = pathSegs[i];
        } else if (pattern != pathSegs[i]) {
            return false;
        }
    }
    return true;
}

bool HttpServer::start() {
    listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listenFd_ < 0) return false;
    int yes = 1;
    ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    for (int attempt = 0; attempt <= 20; ++attempt) {
        sockaddr_in addr {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(requestedPort_ + attempt));
        if (::inet_pton(AF_INET, host_.c_str(), &addr.sin_addr) != 1) {
            ::close(listenFd_);
            listenFd_ = -1;
            return false;
        }
        if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
            port_ = requestedPort_ + attempt;
            if (::listen(listenFd_, 64) == 0) return true;
        }
        if (errno != EADDRINUSE) break;
    }
    ::close(listenFd_);
    listenFd_ = -1;
    return false;
}

void HttpServer::run() {
    running_ = true;
    const int workerCount = 8;
    workers_.reserve(workerCount);
    for (int i = 0; i < workerCount; ++i)
        workers_.emplace_back([this] { workerLoop(); });

    while (running_) {
        pollfd pfd {};
        pfd.fd = listenFd_;
        pfd.events = POLLIN;
        int ready = ::poll(&pfd, 1, 500);
        if (ready <= 0) continue;  // timeout re-checks running_; EINTR same
        sockaddr_in client {};
        socklen_t len = sizeof(client);
        int fd = ::accept(listenFd_, reinterpret_cast<sockaddr*>(&client), &len);
        if (fd < 0) continue;
        {
            std::lock_guard<std::mutex> lock(pendingMutex_);
            pending_.push_back(fd);
        }
        pendingCv_.notify_one();
    }

    pendingCv_.notify_all();
    for (auto& worker : workers_)
        if (worker.joinable()) worker.join();
}

void HttpServer::stop() {
    running_ = false;
}

void HttpServer::workerLoop() {
    for (;;) {
        int fd = -1;
        {
            std::unique_lock<std::mutex> lock(pendingMutex_);
            pendingCv_.wait(lock, [this] { return !pending_.empty() || !running_; });
            if (pending_.empty()) {
                if (!running_) return;
                continue;
            }
            fd = pending_.front();
            pending_.pop_front();
        }
        handleConnection(fd);
    }
}

// ---- connection handling ---------------------------------------------------------

bool HttpServer::readRequest(int fd, std::string& out) {
    char buf[8192];
    bool haveHeader = false;
    size_t headerEnd = 0;
    size_t contentLength = 0;

    for (;;) {
        if (!haveHeader) {
            headerEnd = out.find("\r\n\r\n");
            if (headerEnd != std::string::npos) {
                haveHeader = true;
                std::string lower = util::toLower(out.substr(0, headerEnd));
                size_t p = lower.find("content-length:");
                if (p != std::string::npos) {
                    p += 15;
                    contentLength = std::strtoul(lower.c_str() + p, nullptr, 10);
                }
                if (contentLength > kMaxBodyBytes) return false;
            } else if (out.size() > kMaxHeaderBytes) {
                return false;  // header too large
            }
        }
        if (haveHeader && out.size() >= headerEnd + 4 + contentLength) return true;
        if (!haveHeader && contentLength == 0 && out.size() > kMaxHeaderBytes) return false;

        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return !out.empty() && haveHeader;  // timeout etc.
        }
        if (n == 0) {
            // peer closed: accept whatever complete request we have
            return haveHeader && out.size() >= headerEnd + 4 + contentLength;
        }
        out.append(buf, static_cast<size_t>(n));
    }
}

bool HttpServer::sendAll(int fd, const std::string& data) {
    size_t sent = 0;
    int retries = 0;
    while (sent < data.size()) {
        ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                if (++retries > 50) return false;
                continue;
            }
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

void HttpServer::handleConnection(int fd) {
    timeval tv {};
    tv.tv_sec = 15;
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    std::string raw;
    if (!readRequest(fd, raw)) {
        ::close(fd);
        return;
    }

    HttpRequest req;

    // ---- request line ----
    size_t lineEnd = raw.find("\r\n");
    if (lineEnd == std::string::npos) {
        ::close(fd);
        return;
    }
    {
        auto parts = util::splitWhitespace(raw.substr(0, lineEnd));
        if (parts.size() != 3) {
            ::close(fd);
            return;
        }
        req.method = parts[0];
        const std::string& target = parts[1];
        size_t qpos = target.find('?');
        req.path = util::urlDecode(qpos == std::string::npos ? target : target.substr(0, qpos));
        req.query = qpos == std::string::npos ? "" : target.substr(qpos + 1);
        req.params = util::parseQuery(req.query);
        for (const auto& seg : util::split(req.path, '/'))
            if (!seg.empty()) req.segments.push_back(seg);
    }

    // ---- headers ----
    size_t headerEnd = raw.find("\r\n\r\n");
    size_t bodyStart = headerEnd + 4;
    size_t pos = lineEnd + 2;
    while (pos < headerEnd) {
        size_t eol = raw.find("\r\n", pos);
        if (eol == std::string::npos || eol > headerEnd) eol = headerEnd;
        std::string line = raw.substr(pos, eol - pos);
        pos = eol + 2;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string key = util::toLower(util::trim(line.substr(0, colon)));
        std::string value = util::trim(line.substr(colon + 1));
        req.headers[key] = value;
    }
    if (bodyStart <= raw.size()) req.body = raw.substr(bodyStart);

    // ---- client address ----
    sockaddr_in peer {};
    socklen_t plen = sizeof(peer);
    if (::getpeername(fd, reinterpret_cast<sockaddr*>(&peer), &plen) == 0) {
        char buf[INET_ADDRSTRLEN] = {0};
        if (::inet_ntop(AF_INET, &peer.sin_addr, buf, sizeof(buf))) req.clientIp = buf;
    }

    // ---- dispatch ----
    HttpResponse resp;
    bool matched = false;
    for (const auto& route : routes_) {
        std::map<std::string, std::string> routeParams;
        if (route.method == req.method && matchRoute(route, req.segments, routeParams)) {
            req.routeParams = routeParams;
            try {
                resp = route.handler(req);
            } catch (const std::exception& e) {
                resp = HttpResponse::error(500, std::string("Internal error: ") + e.what());
            } catch (...) {
                resp = HttpResponse::error(500, "Internal error");
            }
            matched = true;
            break;
        }
    }
    if (!matched) {
        if ((req.method == "GET" || req.method == "HEAD") && staticHandler_) {
            try {
                resp = staticHandler_(req);
            } catch (...) {
                resp = HttpResponse::error(500, "Internal error");
            }
        } else {
            resp = HttpResponse::error(404, "Resource not found");
        }
    }

    // ---- serialize response ----
    std::string out;
    out.reserve(resp.body.size() + 512);
    out += "HTTP/1.1 " + std::to_string(resp.status) + " " + statusText(resp.status) + "\r\n";
    out += "Content-Type: " + resp.contentType + "\r\n";
    out += "Content-Length: " + std::to_string(resp.body.size()) + "\r\n";
    out += "Connection: close\r\n";
    out += "X-Content-Type-Options: nosniff\r\n";
    out += "X-Frame-Options: SAMEORIGIN\r\n";
    out += "Server: ProcessMonitoringDashboard/1.0\r\n";
    for (const auto& h : resp.extraHeaders) out += h.first + ": " + h.second + "\r\n";
    out += "\r\n";
    if (req.method != "HEAD") out += resp.body;
    sendAll(fd, out);
    ::close(fd);
}
