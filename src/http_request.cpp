#include "http_request.hpp"

#include <sys/socket.h>
#include <sys/time.h>

#include <algorithm>
#include <cctype>
#include <cerrno>

namespace {

std::string to_lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string::npos) return "";
    const auto last = s.find_last_not_of(" \t");
    return s.substr(first, last - first + 1);
}

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// RFC 9110 "token" characters, used for the method and header names.
bool is_token(const std::string& s) {
    if (s.empty()) return false;
    static const std::string extra = "!#$%&'*+-.^_`|~";
    return std::all_of(s.begin(), s.end(), [](unsigned char c) {
        return std::isalnum(c) || extra.find(static_cast<char>(c)) != std::string::npos;
    });
}

}  // namespace

ReadStatus read_request(int fd, std::string& out) {
    // Without a timeout, a client that connects and never sends anything would
    // occupy a worker thread forever (a "slowloris" style attack).
    timeval tv{};
    tv.tv_sec = RECV_TIMEOUT_SECONDS;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    out.clear();
    char buf[4096];
    for (;;) {
        const ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n > 0) {
            // Only search the region that could contain a newly completed "\r\n\r\n".
            const std::size_t search_from = out.size() >= 3 ? out.size() - 3 : 0;
            out.append(buf, static_cast<std::size_t>(n));
            const auto end = out.find("\r\n\r\n", search_from);
            if (end != std::string::npos) {
                return end + 4 > MAX_HEADER_BYTES ? ReadStatus::TooLarge : ReadStatus::Ok;
            }
            if (out.size() > MAX_HEADER_BYTES) return ReadStatus::TooLarge;
            continue;
        }
        if (n == 0) return ReadStatus::Closed;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return ReadStatus::Timeout;
        return ReadStatus::Error;
    }
}

std::optional<std::string> url_decode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '%') {
            out += in[i];
            continue;
        }
        if (i + 2 >= in.size()) return std::nullopt;
        const int hi = hex_value(in[i + 1]);
        const int lo = hex_value(in[i + 2]);
        if (hi < 0 || lo < 0) return std::nullopt;
        const char c = static_cast<char>(hi * 16 + lo);
        if (c == '\0') return std::nullopt;  // NUL would truncate paths in C APIs
        out += c;
        i += 2;
    }
    return out;
}

std::optional<HttpRequest> parse_request(const std::string& raw) {
    const auto head_end = raw.find("\r\n\r\n");
    if (head_end == std::string::npos) return std::nullopt;

    HttpRequest req;

    // --- Request line: METHOD SP TARGET SP VERSION ---
    const auto line_end = raw.find("\r\n");
    const std::string line = raw.substr(0, line_end);
    const auto sp1 = line.find(' ');
    if (sp1 == std::string::npos) return std::nullopt;
    const auto sp2 = line.find(' ', sp1 + 1);
    if (sp2 == std::string::npos || line.find(' ', sp2 + 1) != std::string::npos) {
        return std::nullopt;
    }

    req.method = line.substr(0, sp1);
    req.target = line.substr(sp1 + 1, sp2 - sp1 - 1);
    req.version = line.substr(sp2 + 1);

    if (!is_token(req.method)) return std::nullopt;
    if (req.version != "HTTP/1.1" && req.version != "HTTP/1.0") return std::nullopt;
    if (req.target.empty() || req.target[0] != '/') return std::nullopt;

    // Split off the query string, then percent-decode the path.
    const auto q = req.target.find('?');
    const std::string raw_path = req.target.substr(0, q);
    if (q != std::string::npos) req.query = req.target.substr(q + 1);
    auto decoded = url_decode(raw_path);
    if (!decoded) return std::nullopt;
    req.path = std::move(*decoded);

    // --- Headers: NAME ":" OWS VALUE OWS CRLF ---
    std::size_t pos = line_end + 2;
    while (pos < head_end) {
        const auto eol = raw.find("\r\n", pos);
        const std::string header = raw.substr(pos, eol - pos);
        pos = eol + 2;

        const auto colon = header.find(':');
        if (colon == std::string::npos) return std::nullopt;
        const std::string name = header.substr(0, colon);
        if (!is_token(name)) return std::nullopt;  // also rejects "Name :" (whitespace)

        req.headers[to_lower(name)] = trim(header.substr(colon + 1));
    }

    // HTTP/1.1 requires a Host header.
    if (req.version == "HTTP/1.1" && req.headers.find("host") == req.headers.end()) {
        return std::nullopt;
    }

    return req;
}
