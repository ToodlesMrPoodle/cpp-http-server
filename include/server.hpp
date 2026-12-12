#pragma once

#include <csignal>
#include <cstddef>
#include <cstdint>
#include <filesystem>

#include "http_request.hpp"
#include "http_response.hpp"

class Server {
public:
    Server(std::uint16_t port, std::filesystem::path root, std::size_t num_threads);
    ~Server();

    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    // Bind, listen, and accept connections until `running` becomes 0.
    // Returns a process exit code.
    int run(volatile std::sig_atomic_t& running);

private:
    bool open_listener();
    void handle_client(int client_fd);
    // Sends an error page; returns the number of body bytes sent.
    std::int64_t respond_error(int fd, const HttpRequest* req, int status);

    std::uint16_t port_;
    std::filesystem::path root_;   // canonical absolute path of the web root
    std::size_t num_threads_;
    int listen_fd_ = -1;
};

// Turn per-request access logging off (useful when benchmarking).
void set_quiet_logging(bool quiet);
