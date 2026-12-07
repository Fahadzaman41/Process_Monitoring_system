#pragma once
// =============================================================================
//  HttpServer.h - lightweight HTTP/1.1 server built directly on POSIX sockets
//
//  Features:
//    - GET / POST / PUT / DELETE with Content-Length bodies
//    - route patterns with {param} captures, e.g. /api/processes/{pid}/terminate
//    - fixed thread pool so slow clients never block the accept loop
//    - graceful, signal-safe shutdown (poll-based accept + atomic flag)
//    - request size limits, timeouts, security response headers
//
//  This module is the project's own micro web framework; using it keeps the
//  build dependency-free (only g++ + CMake + libsqlite3 are required) and lets
//  the OS-course code show raw socket/accept/thread-pool mechanics.
// =============================================================================
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

struct HttpRequest {
    std::string method;
    std::string path;     // decoded path, e.g. /api/processes/42
    std::string query;    // raw query string (no '?')
    std::string body;
    std::string clientIp;
    std::map<std::string, std::string> headers;      // lower-cased header names
    std::map<std::string, std::string> params;       // decoded query parameters
    std::map<std::string, std::string> routeParams;  // captured {param} values
    std::vector<std::string> segments;               // split path segments

    const std::string* param(const std::string& name) const {
        auto it = params.find(name);
        return it == params.end() ? nullptr : &it->second;
    }
    std::string header(const std::string& name, const std::string& def = "") const {
        auto it = headers.find(name);
        return it == headers.end() ? def : it->second;
    }
};

struct HttpResponse {
    int status = 200;
    std::string contentType = "application/json; charset=utf-8";
    std::string body;
    std::vector<std::pair<std::string, std::string>> extraHeaders;

    static HttpResponse json(int status, const std::string& body);
    static HttpResponse html(int status, const std::string& body);
    static HttpResponse text(int status, const std::string& body);
    static HttpResponse error(int status, const std::string& message);  // JSON envelope
};

class HttpServer {
public:
    using Handler = std::function<HttpResponse(const HttpRequest&)>;
    using StaticHandler = std::function<HttpResponse(const HttpRequest&)>;

    HttpServer(std::string host, int port);
    ~HttpServer();

    // Registers a route. Pattern segments may be "{name}" wildcards.
    void addRoute(const std::string& method, const std::string& pattern, Handler handler);

    // Fallback handler used for unmatched GET requests (static files / SPA).
    void setStaticHandler(StaticHandler handler) { staticHandler_ = std::move(handler); }

    // Creates the listening socket. On EADDRINUSE the next port (up to +20)
    // is tried automatically; server.port() reports the bound port.
    bool start();

    // Blocking accept loop; returns after stop() was called.
    void run();

    // Requests loop termination (signal-safe: only sets an atomic flag).
    void stop();

    int port() const { return port_; }

private:
    struct Route {
        std::string method;
        std::vector<std::string> segments;
        Handler handler;
    };

    void workerLoop();
    void handleConnection(int fd);
    static bool matchRoute(const Route& route, const std::vector<std::string>& pathSegs,
                           std::map<std::string, std::string>& outParams);
    static bool readRequest(int fd, std::string& out);
    static bool sendAll(int fd, const std::string& data);

    std::string host_;
    int requestedPort_;
    int port_ = 0;
    int listenFd_ = -1;
    std::atomic<bool> running_{false};
    std::vector<Route> routes_;
    StaticHandler staticHandler_;

    std::vector<std::thread> workers_;
    std::deque<int> pending_;
    std::mutex pendingMutex_;
    std::condition_variable pendingCv_;
};
