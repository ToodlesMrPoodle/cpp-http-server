#include <csignal>
#include <cstdlib>
#include <cerrno>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

#include "server.hpp"


namespace {

// Signal handlers may only touch lock-free atomics / volatile sig_atomic_t safely.
volatile std::sig_atomic_t g_running = 1;

void handle_signal(int) { g_running = 0; }

void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  -p <port>     port to listen on (default 8080)\n"
              << "  -r <dir>      directory to serve (default ./www)\n"
              << "  -t <threads>  worker threads (default: number of CPU cores)\n"
              << "  -q            quiet: don't log each request\n"
              << "  -h            show this help\n";
}

bool parse_number(const char* s, long min, long max, long& out) {
    char* end = nullptr;
    errno = 0;
    const long v = std::strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < min || v > max) return false;
    out = v;
    return true;
}

}  // namespace

int main(int argc, char* argv[]) {
    long port = 8080;
    std::string root = "./www";
    long threads = static_cast<long>(std::thread::hardware_concurrency());
    if (threads <= 0) threads = 4;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        const bool has_value = i + 1 < argc;
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "-q") {
            set_quiet_logging(true);
        } else if (arg == "-p" && has_value) {
            if (!parse_number(argv[++i], 1, 65535, port)) {
                std::cerr << "invalid port: " << argv[i] << "\n";
                return 2;
            }
        } else if (arg == "-t" && has_value) {
            if (!parse_number(argv[++i], 1, 1024, threads)) {
                std::cerr << "invalid thread count: " << argv[i] << "\n";
                return 2;
            }
        } else if (arg == "-r" && has_value) {
            root = argv[++i];
        } else {
            std::cerr << "unknown or incomplete option: " << arg << "\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        std::cerr << "web root is not a directory: " << root << "\n";
        return 1;
    }

    // SIGINT (Ctrl-C) / SIGTERM: ask the accept loop to stop. No SA_RESTART,
    // so blocking calls like poll() return EINTR and we notice right away.
    struct sigaction sa {};
    sa.sa_handler = handle_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    // Writing to a socket the client already closed raises SIGPIPE, whose
    // default action kills the process. Ignore it and handle EPIPE instead.
    std::signal(SIGPIPE, SIG_IGN);

    Server server(static_cast<std::uint16_t>(port), root, static_cast<std::size_t>(threads));
    return server.run(g_running);
}
