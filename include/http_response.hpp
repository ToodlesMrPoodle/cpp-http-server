#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

struct HttpResponse {
    int status = 200;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;

    void set_header(const std::string& name, const std::string& value);

    // "HTTP/1.1 <code> <reason>\r\n" + headers + "\r\n". Body is not included.
    std::string serialize_headers() const;
};

const char* status_text(int status);

// Content-Type for a file, based on its extension.
std::string mime_type(const std::filesystem::path& path);

// send() in a loop until every byte is written (handles partial writes and EINTR).
// Returns false if the connection failed.
bool send_all(int fd, const char* data, std::size_t len);
bool send_all(int fd, const std::string& data);

// Stream a file to the socket in fixed-size chunks. Returns bytes sent, or -1 on error.
std::int64_t send_file(int fd, const std::filesystem::path& path);
