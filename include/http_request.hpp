#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <unordered_map>

constexpr std::size_t MAX_HEADER_BYTES = 8 * 1024;   // 8 KiB, like nginx's default
constexpr int RECV_TIMEOUT_SECONDS = 5;

struct HttpRequest {
    std::string method;    // "GET"
    std::string target;    // "/docs/a%20b.html?x=1" exactly as sent
    std::string path;      // "/docs/a b.html" (percent-decoded, no query)
    std::string query;     // "x=1"
    std::string version;   // "HTTP/1.1"
    std::unordered_map<std::string, std::string> headers;  // keys lowercased
};

enum class ReadStatus {
    Ok,             // found the end of the headers (\r\n\r\n)
    Closed,         // peer closed before sending a full request
    Timeout,        // no data within RECV_TIMEOUT_SECONDS
    TooLarge,       // headers exceeded MAX_HEADER_BYTES -> 431
    Error,          // recv() failed
};

// Read from `fd` until the blank line that ends the HTTP headers.
// On Ok, `out` holds the request line and headers (and any extra bytes read).
ReadStatus read_request(int fd, std::string& out);

// Parse the request line and headers. Returns std::nullopt if malformed (-> 400).
std::optional<HttpRequest> parse_request(const std::string& raw);

// Decode %XX escapes. Returns std::nullopt for bad escapes or embedded NUL bytes.
std::optional<std::string> url_decode(const std::string& in);
