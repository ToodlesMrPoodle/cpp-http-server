#include "server.hpp"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <optional>
#include <mutex>
#include <system_error>

#include "thread_pool.hpp"

namespace fs = std::filesystem;

namespace {

constexpr int LISTEN_BACKLOG = 128;
constexpr int POLL_INTERVAL_MS = 500;
constexpr int SEND_TIMEOUT_SECONDS = 10;
constexpr const char* SERVER_NAME = "cpp-http-server/1.0";

std::mutex g_log_mutex;
bool g_quiet = false;

void log_request(const std::string& method, const std::string& target, int status,
                 std::int64_t bytes, std::chrono::steady_clock::duration elapsed) {
    if (g_quiet) return;
    const double ms = std::chrono::duration<double, std::milli>(elapsed).count();
    char line[512];
    std::snprintf(line, sizeof(line), "%-6s %-40s %d %8lldB %7.2fms\n",
                  method.empty() ? "-" : method.c_str(),
                  target.empty() ? "-" : target.substr(0, 40).c_str(),
                  status, static_cast<long long>(bytes), ms);
    std::lock_guard<std::mutex> lock(g_log_mutex);  // keep lines from interleaving
    std::cout << line << std::flush;
}

// True if `p` is `base` or lives somewhere underneath it.
// Compares whole path components, so "/srv/www-evil" is NOT inside "/srv/www".
bool is_within(const fs::path& base, const fs::path& p) {
    auto [base_it, p_it] = std::mismatch(base.begin(), base.end(), p.begin(), p.end());
    return base_it == base.end();
}

std::string html_error_body(int status) {
    const std::string code = std::to_string(status);
    const std::string text = status_text(status);
    return "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>" + code + " " + text +
           "</title></head><body><h1>" + code + " " + text + "</h1></body></html>\n";
}

void configure_client_socket(int fd) {
#ifdef SO_NOSIGPIPE
    // macOS has no MSG_NOSIGNAL; set this per socket so writing to a closed
    // connection returns EPIPE instead of killing the process with SIGPIPE.
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    // Don't let a client that stops reading hold a worker forever.
    timeval tv{};
    tv.tv_sec = SEND_TIMEOUT_SECONDS;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

}  // namespace

void set_quiet_logging(bool quiet) { g_quiet = quiet; }

Server::Server(std::uint16_t port, fs::path root, std::size_t num_threads)
    : port_(port), root_(fs::canonical(root)), num_threads_(num_threads) {}

Server::~Server() {
    if (listen_fd_ >= 0) ::close(listen_fd_);
}

bool Server::open_listener() {
    // One IPv6 socket that also accepts IPv4 (as ::ffff:a.b.c.d mapped addresses).
    listen_fd_ = socket(AF_INET6, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        perror("socket");
        return false;
    }

    // Lets us restart immediately instead of waiting out TIME_WAIT on the port.
    int opt = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    int v6only = 0;
    if (setsockopt(listen_fd_, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only)) < 0) {
        std::cerr << "warning: dual-stack not supported, listening on IPv6 only\n";
    }

    sockaddr_in6 addr{};
    addr.sin6_family = AF_INET6;
    addr.sin6_addr = in6addr_any;
    addr.sin6_port = htons(port_);

    if (bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
        perror("bind");
        return false;
    }
    if (listen(listen_fd_, LISTEN_BACKLOG) < 0) {
        perror("listen");
        return false;
    }
    return true;
}

int Server::run(volatile std::sig_atomic_t& running) {
    if (!open_listener()) return 1;

    std::cout << "Serving " << root_.string() << " on http://localhost:" << port_
              << " with " << num_threads_ << " worker threads (Ctrl-C to stop)\n";

    {
        ThreadPool pool(num_threads_, [this](int fd) { handle_client(fd); });

        pollfd pfd{};
        pfd.fd = listen_fd_;
        pfd.events = POLLIN;

        while (running) {
            // poll() with a timeout instead of a bare blocking accept(), so we
            // re-check `running` regularly and can shut down cleanly on Ctrl-C.
            const int ready = poll(&pfd, 1, POLL_INTERVAL_MS);
            if (ready < 0) {
                if (errno == EINTR) continue;
                perror("poll");
                break;
            }
            if (ready == 0) continue;

            sockaddr_in6 client_addr{};
            socklen_t len = sizeof(client_addr);
            const int client_fd = accept(listen_fd_, reinterpret_cast<sockaddr*>(&client_addr), &len);
            if (client_fd < 0) {
                if (errno == EINTR || errno == ECONNABORTED || errno == EAGAIN) continue;
                perror("accept");  // e.g. EMFILE: out of file descriptors
                continue;
            }
            configure_client_socket(client_fd);
            pool.submit(client_fd);
        }

        std::cout << "\nShutting down: finishing in-flight requests...\n";
    }  // ~ThreadPool joins all workers here

    ::close(listen_fd_);
    listen_fd_ = -1;
    std::cout << "Server stopped.\n";
    return 0;
}

std::int64_t Server::respond_error(int fd, const HttpRequest* req, int status) {
    HttpResponse res;
    res.status = status;

    // Serve the site's own 404 page if it has one.
    std::string body;
    if (status == 404) {
        const fs::path custom = root_ / "404.html";
        std::error_code ec;
        if (fs::is_regular_file(custom, ec)) {
            std::ifstream in(custom, std::ios::binary);
            body.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        }
    }
    if (body.empty()) body = html_error_body(status);

    res.set_header("Server", SERVER_NAME);
    res.set_header("Content-Type", "text/html; charset=utf-8");
    res.set_header("Content-Length", std::to_string(body.size()));
    if (status == 405) res.set_header("Allow", "GET, HEAD");
    res.set_header("Connection", "close");

    if (!send_all(fd, res.serialize_headers())) return 0;
    if (req && req->method == "HEAD") return 0;
    return send_all(fd, body) ? static_cast<std::int64_t>(body.size()) : 0;
}

void Server::handle_client(int fd) {
    const auto start = std::chrono::steady_clock::now();
    std::string raw;
    int status = 0;
    std::int64_t bytes = 0;
    std::optional<HttpRequest> req;

    auto finish = [&] {
        log_request(req ? req->method : "", req ? req->target : "", status, bytes,
                    std::chrono::steady_clock::now() - start);
        ::close(fd);  // every path through this function closes the fd exactly once
    };

    switch (read_request(fd, raw)) {
        case ReadStatus::Ok: break;
        case ReadStatus::TooLarge: status = 431; bytes = respond_error(fd, nullptr, status); return finish();
        case ReadStatus::Timeout:  status = 408; bytes = respond_error(fd, nullptr, status); return finish();
        case ReadStatus::Closed:
        case ReadStatus::Error:    ::close(fd); return;  // nothing to answer
    }

    req = parse_request(raw);
    if (!req) {
        status = 400;
        bytes = respond_error(fd, nullptr, status);
        return finish();
    }

    if (req->method != "GET" && req->method != "HEAD") {
        status = 405;
        bytes = respond_error(fd, &*req, status);
        return finish();
    }

    // --- Map the URL path onto the web root, refusing anything that escapes it ---
    // "/../../etc/passwd" -> root/../../etc/passwd -> canonical "/etc/passwd" -> 403.
    // weakly_canonical also resolves symlinks, so a link pointing outside root is caught too.
    const std::string relative = req->path.substr(1);  // drop leading '/'
    std::error_code ec;
    fs::path resolved = fs::weakly_canonical(root_ / relative, ec);
    if (ec || !is_within(root_, resolved)) {
        status = 403;
        bytes = respond_error(fd, &*req, status);
        return finish();
    }

    if (fs::is_directory(resolved, ec)) resolved /= "index.html";
    if (!fs::is_regular_file(resolved, ec)) {
        status = 404;
        bytes = respond_error(fd, &*req, status);
        return finish();
    }

    const auto size = fs::file_size(resolved, ec);
    if (ec) {
        status = 500;
        bytes = respond_error(fd, &*req, status);
        return finish();
    }

    HttpResponse res;
    res.status = status = 200;
    res.set_header("Server", SERVER_NAME);
    res.set_header("Content-Type", mime_type(resolved));
    res.set_header("Content-Length", std::to_string(size));
    res.set_header("Connection", "close");

    if (send_all(fd, res.serialize_headers()) && req->method == "GET") {
        bytes = send_file(fd, resolved);
    }
    finish();
}
