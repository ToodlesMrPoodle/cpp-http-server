#include "http_response.hpp"

#include <sys/socket.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <fstream>
#include <unordered_map>

namespace {

#ifdef MSG_NOSIGNAL
constexpr int SEND_FLAGS = MSG_NOSIGNAL;  // Linux: don't raise SIGPIPE on a closed socket
#else
constexpr int SEND_FLAGS = 0;             // macOS: handled with SO_NOSIGPIPE on the socket
#endif

constexpr std::size_t FILE_CHUNK_SIZE = 64 * 1024;

}  // namespace

void HttpResponse::set_header(const std::string& name, const std::string& value) {
    for (auto& [k, v] : headers) {
        if (k == name) {
            v = value;
            return;
        }
    }
    headers.emplace_back(name, value);
}

std::string HttpResponse::serialize_headers() const {
    std::string out = "HTTP/1.1 " + std::to_string(status) + " " + status_text(status) + "\r\n";
    for (const auto& [k, v] : headers) {
        out += k;
        out += ": ";
        out += v;
        out += "\r\n";
    }
    out += "\r\n";
    return out;
}

const char* status_text(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 403: return "Forbidden";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 408: return "Request Timeout";
        case 431: return "Request Header Fields Too Large";
        case 500: return "Internal Server Error";
        default:  return "Unknown";
    }
}

std::string mime_type(const std::filesystem::path& path) {
    static const std::unordered_map<std::string, std::string> types = {
        {".html", "text/html; charset=utf-8"},
        {".htm",  "text/html; charset=utf-8"},
        {".css",  "text/css; charset=utf-8"},
        {".js",   "text/javascript; charset=utf-8"},
        {".json", "application/json"},
        {".txt",  "text/plain; charset=utf-8"},
        {".svg",  "image/svg+xml"},
        {".png",  "image/png"},
        {".jpg",  "image/jpeg"},
        {".jpeg", "image/jpeg"},
        {".gif",  "image/gif"},
        {".webp", "image/webp"},
        {".ico",  "image/x-icon"},
        {".wasm", "application/wasm"},
        {".pdf",  "application/pdf"},
    };
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto it = types.find(ext);
    return it != types.end() ? it->second : "application/octet-stream";
}

bool send_all(int fd, const char* data, std::size_t len) {
    // send() may write fewer bytes than asked when the kernel's socket buffer is
    // full, so keep going from wherever the last call stopped.
    std::size_t sent = 0;
    while (sent < len) {
        const ssize_t n = send(fd, data + sent, len - sent, SEND_FLAGS);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            return false;  // EPIPE, ECONNRESET, send timeout, ...
        }
    }
    return true;
}

bool send_all(int fd, const std::string& data) {
    return send_all(fd, data.data(), data.size());
}

std::int64_t send_file(int fd, const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return -1;

    // Stream in chunks rather than loading the whole file into memory.
    std::vector<char> buf(FILE_CHUNK_SIZE);
    std::int64_t total = 0;
    while (file) {
        file.read(buf.data(), static_cast<std::streamsize>(buf.size()));
        const auto n = static_cast<std::size_t>(file.gcount());
        if (n == 0) break;
        if (!send_all(fd, buf.data(), n)) return -1;
        total += static_cast<std::int64_t>(n);
    }
    return total;
}
