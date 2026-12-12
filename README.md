# cpp-http-server

A multithreaded HTTP/1.1 static file server written from scratch in C++17. It uses raw POSIX sockets, a hand-built thread pool, and a hand-written request parser, with no third-party libraries.

On an Apple M4 it serves roughly **35–50k requests/sec** with **0 failed requests** at 100 concurrent connections.

```
$ make run
Serving /path/to/www on http://localhost:8080 with 10 worker threads (Ctrl-C to stop)
GET    /                                        200      995B    0.22ms
GET    /style.css                               200      979B    1.56ms
GET    /favicon.ico                             404      440B    0.20ms
GET    /../../etc/passwd                        403      127B    0.04ms
POST   /                                        405      145B    0.04ms
```

## Features

- **Dual-stack networking:** a single IPv6 socket accepts both IPv4 and IPv6 clients.
- **Thread pool:** a fixed set of workers shares a `std::mutex` + `std::condition_variable` work queue.
- **HTTP/1.1 parser:**
  - reads the request line, headers (case-insensitive) and query string;
  - percent-decodes the path;
  - requires `Host` for HTTP/1.1.
- **Correct status codes:** `200`, `400`, `403`, `404`, `405` (with `Allow`), `408`, `431`, `500`.
- **GET and HEAD**, with a `Content-Type` looked up from a MIME table of 15 types.
- **Path traversal protection:** every path is canonicalized and must stay inside the web root.
- **Partial-write-safe sending:** files are streamed in 64 KiB chunks.
- **Hardening:**
  - 8 KiB header limit;
  - 5 s receive and 10 s send timeouts;
  - SIGPIPE-safe writes.
- **Graceful shutdown on Ctrl-C / SIGTERM:** in-flight requests finish before exit.
- **Custom 404 page** and per-request access log (`-q` turns logging off).

## Quick start

Requirements: a C++17 compiler (clang or gcc), CMake ≥ 3.16, and macOS or Linux.

```bash
make build        # Release build -> build/http_server
make run          # serve ./www on port 8080
make test         # end-to-end smoke tests (24 checks)
make test-debug   # same tests against a sanitizer build
make bench        # load test with ApacheBench
```

Or run the binary directly:

```bash
./build/http_server -p 8080 -r ./www -t 8
```

| Flag | Meaning | Default |
|------|---------|---------|
| `-p <port>` | Port to listen on | `8080` |
| `-r <dir>` | Directory to serve | `./www` |
| `-t <n>` | Worker threads | number of CPU cores |
| `-q` | Don't log each request | off |
| `-h` | Help | |

Example:

```
$ curl -i http://localhost:8080/
HTTP/1.1 200 OK
Server: cpp-http-server/1.0
Content-Type: text/html; charset=utf-8
Content-Length: 995
Connection: close
```

## Architecture

```
                 ┌──────────────────────── main thread ───────────────────────┐
  client ──TCP──▶│ poll(listen_fd, 500ms) ─▶ accept() ─▶ pool.submit(client_fd)│
                 └─────────────────────────────────────────┬──────────────────┘
                                                           ▼
                                      ┌───────── std::queue<int> ─────────┐
                                      │  guarded by mutex + condvar       │
                                      └───────┬──────────┬──────────┬─────┘
                                              ▼          ▼          ▼
                                          worker 1   worker 2 … worker N
                                              │
          handle_client(fd):                  ▼
            1. read_request   recv() until "\r\n\r\n"   (8 KiB cap, 5 s timeout)
            2. parse_request  method / target / version / headers   → 400 if malformed
            3. method check   GET or HEAD only                       → 405
            4. resolve path   weakly_canonical(root / path) in root? → 403
            5. find file      directory → index.html, missing        → 404
            6. respond        headers + streamed file body via send_all()
            7. close(fd)
```

| File | Responsibility |
|------|----------------|
| [src/main.cpp](src/main.cpp) | CLI flags, signal handling (`sigaction`, SIGPIPE), startup |
| [src/server.cpp](src/server.cpp) | Listener socket, accept loop, routing, path resolution, logging |
| [src/thread_pool.cpp](src/thread_pool.cpp) | Producer/consumer queue of client file descriptors |
| [src/http_request.cpp](src/http_request.cpp) | Reading the socket until the end of headers, parsing, URL decoding |
| [src/http_response.cpp](src/http_response.cpp) | Status line/headers, MIME types, `send_all`, chunked file streaming |
| [tests/smoke_test.sh](tests/smoke_test.sh) | 24 end-to-end checks with `curl` and `nc` |
| [scripts/bench.sh](scripts/bench.sh) | ApacheBench at 10/50/100 concurrency |

## Security

- **Path traversal.** The web root is canonicalized once at startup. Each request then goes through four steps:
  1. Percent-decode the path, so `%2e%2e` becomes `..` before any checks.
  2. Join it to the root.
  3. Resolve it with `std::filesystem::weakly_canonical`, which collapses `..` and follows symlinks.
  4. Check that the result is still inside the root, comparing whole path components, so `/srv/www-evil` does not match `/srv/www`.

  All of these return `403`: `/../../etc/passwd`, `/%2e%2e/etc/passwd`, `//etc/passwd`, and symlinks that point outside the root.
- **NUL bytes.** A `%00` in a path is rejected, because C APIs would truncate the string at that byte.
- **Resource limits.** Headers over 8 KiB get `431`. Clients that connect and send nothing are cut off after 5 s with `408`, which stops slowloris-style attacks from tying up workers. A client that stops reading is cut off after 10 s.
- **SIGPIPE.** Writing to a socket the client has closed normally kills the process. Here it is ignored and becomes an `EPIPE` error instead, using `SO_NOSIGPIPE` on macOS and `MSG_NOSIGNAL` on Linux.

## Testing

`make test` starts the server on a random port and runs 24 checks:

- status codes and content types;
- traversal attempts (`curl --path-as-is` and raw `nc` requests);
- malformed request lines, a bad HTTP version, a missing `Host`, bad `%` escapes;
- oversized headers;
- HEAD returning no body;
- `Content-Length` matching the file size;
- 50 concurrent requests;
- a clean exit on SIGTERM.

```
$ make test
  PASS  GET / -> 200
  PASS  traversal ../ -> 403
  PASS  encoded traversal %2e%2e -> 403
  PASS  garbage request -> 400
  PASS  oversized headers -> 431
  PASS  50 concurrent requests -> 200
  ...
24 passed, 0 failed
```

**Memory and threading checks:**

- **macOS:** `leaks --atExit -- ./build/http_server` reported **0 leaks** after 400 requests and a Ctrl-C shutdown. `make test-debug` runs the suite under UBSan.
- **Linux (GitHub Actions):** [CI](.github/workflows/ci.yml) runs the suite under ASan with LeakSanitizer and under TSan, to catch memory errors and data races. The original plan called for Valgrind, which doesn't run on Apple Silicon, and Apple clang's ASan/TSan runtimes hang or crash on macOS 26, so these checks only run on Linux.

## Benchmarks

ApacheBench, 20,000 requests per run against `index.html` (995 B). Every request is a fresh TCP connection (`Connection: close`). Measured on an Apple M4 (10 cores), macOS 26, Release build, logging off, 10 worker threads.

| Concurrency | Requests/sec | p50 | p99 | Failed |
|------------:|-------------:|----:|----:|-------:|
| 10  | ~39,000 | 0 ms | 1 ms | 0 |
| 50  | ~34,000–39,000 | 1 ms | 3–4 ms | 0 |
| 100 | ~47,000–50,000 | 2 ms | 2–3 ms | 0 |

Throughput is mostly bounded by setting up and tearing down a TCP connection per request: the server and `ab` share one machine, and there's no keep-alive. Rare max-latency spikes (~50–80 ms) at c=50 are probably scheduler or `TIME_WAIT` noise; p99 stays low. Reproduce with `make bench`.

## What I learned

**Sockets (Phase 1)**
- A server socket goes through `socket()` → `setsockopt()` → `bind()` → `listen()` → `accept()`. `accept()` returns a *new* fd for each client, while the listening fd keeps listening.
- `SO_REUSEADDR` matters in practice. Without it, restarting the server fails with "Address already in use" while old connections sit in `TIME_WAIT`.
- Setting `IPV6_V6ONLY = 0` on an `AF_INET6` socket gives dual-stack for free. IPv4 clients show up as `::ffff:127.0.0.1`.
- `recv()` returns "some bytes", not "a message". TCP is a byte stream, so a request can arrive split across several reads, or a read can hold more than one thing. You have to loop until you find your own delimiter (`\r\n\r\n`).
- `send()` can also write fewer bytes than you asked for when the kernel buffer is full. My first version ignored the return value; `send_all()` loops until everything is out.
- `EINTR`: a signal can interrupt any blocking syscall, so it has to be retried rather than treated as an error.

**Concurrency (Phase 2)**
- A thread pool is a producer/consumer queue. The accept loop produces fds, and the workers consume them.
- `condition_variable::wait` must take a predicate. It handles spurious wakeups and the race where `notify` fires before anyone is waiting.
- Hold the mutex only while touching the queue, never while handling a request. Otherwise the pool behaves like a single thread.
- To shut down cleanly: set `stop_` under the lock, `notify_all()`, let workers drain the queue, then `join()`. RAII means the pool's destructor does this automatically when `run()` exits.
- Signal handlers can only safely write a `volatile sig_atomic_t` (or a lock-free atomic). My first draft declared the handler *inside* `main`, which isn't legal C++.
- A blocking `accept()` never checks the shutdown flag. Wrapping it in `poll()` with a 500 ms timeout makes Ctrl-C responsive.
- Logging from many threads needs a mutex, or lines interleave mid-line.

**HTTP (Phase 3)**
- HTTP/1.1 is plain text: `METHOD SP TARGET SP VERSION CRLF`, then `Name: value` header lines, then an empty line. A small parser goes a long way, but every rule you skip becomes a bug or a hole.
- Header names are case-insensitive, so store them lowercased. `Host` is mandatory in 1.1 but not 1.0.
- Validate strictly and answer with the specific status: `400` for bad syntax, `405` plus an `Allow` header for unsupported methods, `431` for headers that are too large.
- Never trust input sizes. Without a header cap and a receive timeout, one client can use up memory or hold a thread forever.

**Files and security (Phase 4)**
- Path traversal is the classic static-server bug. A simple string check like `path.find("..")` isn't enough: URL encoding, absolute paths (`root / "/etc/passwd"` *replaces* the root in `std::filesystem`), and symlinks all get past it. The reliable approach is to resolve the final path first and then check that it's inside the root, comparing whole path components.
- Decode first, then validate. Validating the encoded form misses `%2e%2e`.
- `Content-Type` comes from a small extension → MIME table. Without it, browsers won't apply CSS, for example.

**Responses (Phase 5)**
- `Content-Length` must exactly match the body. HEAD sends the same headers as GET but no body.
- Stream files in chunks instead of reading them into memory, so a 2 GB file doesn't need 2 GB of RAM.
- SIGPIPE: if the client disconnects mid-response, the next `send()` raises a signal whose default action kills the whole server. You have to opt out.
- Write the handler so that every path closes the fd exactly once. A leaked fd per request eventually causes `EMFILE`.

**Testing and tooling (Phase 6)**
- End-to-end tests with `curl` and `nc` caught bugs that only show up on the wire. `curl --path-as-is` is needed to test traversal, because curl normally cleans up `..` itself before sending.
- Bugs I hit in my own test script:
  - `printf "$input"` treated `%zz` as a format directive.
  - Collecting `curl -w '%{http_code}'` output from parallel jobs without newlines made `grep -c` count one line instead of 50.
- Tooling is platform-specific. Valgrind doesn't support Apple Silicon. Apple's ASan hangs during startup and its TSan segfaults on an empty program on macOS 26. So I used `leaks` and UBSan locally and moved ASan and TSan to Linux CI.
- Benchmark numbers need context. With `Connection: close` I'm mostly measuring TCP handshakes. Keep-alive would be the biggest throughput improvement.

## Limitations and future work

- **No keep-alive.** Every response closes the connection. Persistent connections would need request framing over a long-lived socket and a per-connection idle timeout.
- **Thread-per-request model.** Each worker blocks on one client. Scaling to 10k+ idle connections would need an event loop (`kqueue` on macOS, `epoll` on Linux) with non-blocking sockets.
- **Copies files through userspace.** `sendfile()` would let the kernel copy the file directly.
- **Unbounded queue.** Under overload the queue keeps growing. A bounded queue that returns `503` would apply backpressure.
- **Missing HTTP features:**
  - request bodies, so no POST or uploads;
  - `Range` requests;
  - chunked transfer encoding;
  - `If-Modified-Since` / `ETag` caching;
  - directory listings;
  - TLS.
- **No unit tests.** The parser is a good candidate for unit tests and fuzzing (libFuzzer) alongside the end-to-end script.

## Roadmap

- [x] **Phase 1:** Single-threaded server: `socket` / `bind` / `listen` / `accept` / `recv` / `send`
- [x] **Phase 2:** Thread pool with `std::thread`, `std::queue<int>`, `std::mutex`, `std::condition_variable`
- [x] **Phase 3:** HTTP/1.1 request parsing with `400 Bad Request` on malformed input
- [x] **Phase 4:** File routing, MIME types, `std::filesystem` path-traversal protection (`403`)
- [x] **Phase 5:** Valid response framing, partial-write-safe sends, always closing the client fd
- [x] **Phase 6:** Leak checking, sanitizers, load testing at 10/50/100 concurrency

## License

[MIT](LICENSE)
