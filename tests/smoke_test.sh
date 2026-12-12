#!/usr/bin/env bash
# End-to-end tests: start the server, hit it with curl/nc, check status codes and headers.
# Usage: tests/smoke_test.sh <path-to-server-binary>
set -u

BIN="${1:-./build/http_server}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)/www"
PORT=$((20000 + RANDOM % 20000))
BASE="http://127.0.0.1:$PORT"
PASS=0
FAIL=0

"$BIN" -p "$PORT" -r "$ROOT" -t 4 -q &
PID=$!
trap 'kill $PID 2>/dev/null; wait $PID 2>/dev/null' EXIT

# Wait for the server to start listening.
for _ in $(seq 1 50); do
  curl -s -o /dev/null "$BASE/" && break
  sleep 0.1
done

check() {  # check <name> <expected> <actual>
  if [[ "$2" == "$3" ]]; then
    echo "  PASS  $1"; PASS=$((PASS + 1))
  else
    echo "  FAIL  $1 (expected '$2', got '$3')"; FAIL=$((FAIL + 1))
  fi
}

status() { curl -s -o /dev/null -w '%{http_code}' "$@"; }
ctype()  { curl -s -o /dev/null -w '%{content_type}' "$@"; }
raw()    { printf "%b" "$1" | nc -w 2 127.0.0.1 "$PORT" | head -1 | tr -d '\r'; }

echo "Testing $BIN on port $PORT"

check "GET / -> 200"                     200 "$(status "$BASE/")"
check "GET / is text/html"               "text/html; charset=utf-8" "$(ctype "$BASE/")"
check "GET /index.html -> 200"           200 "$(status "$BASE/index.html")"
check "GET /style.css is text/css"       "text/css; charset=utf-8" "$(ctype "$BASE/style.css")"
check "query string ignored"             200 "$(status "$BASE/index.html?v=1")"
check "missing file -> 404"              404 "$(status "$BASE/nope.html")"
check "404 uses custom page"             1 "$(curl -s "$BASE/nope" | grep -c 'Not found.')"
check "traversal ../ -> 403"             403 "$(status --path-as-is "$BASE/../../../../etc/passwd")"
check "encoded traversal %2e%2e -> 403"  403 "$(status --path-as-is "$BASE/%2e%2e/%2e%2e/etc/passwd")"
check "absolute path //etc/passwd -> 403" 403 "$(status --path-as-is "$BASE//etc/passwd")"
check "traversal via raw socket -> 403"  "HTTP/1.1 403 Forbidden" "$(raw 'GET /../../etc/passwd HTTP/1.1\r\nHost: x\r\n\r\n')"
check "POST -> 405"                      405 "$(status -X POST -d x "$BASE/")"
check "405 sends Allow header"           1 "$(curl -s -D - -o /dev/null -X DELETE "$BASE/" | grep -ci '^allow: GET, HEAD')"
check "garbage request -> 400"           "HTTP/1.1 400 Bad Request" "$(raw 'NOT A VALID REQUEST\r\n\r\n')"
check "bad version -> 400"               "HTTP/1.1 400 Bad Request" "$(raw 'GET / HTTP/9.9\r\nHost: x\r\n\r\n')"
check "missing Host on 1.1 -> 400"       "HTTP/1.1 400 Bad Request" "$(raw 'GET / HTTP/1.1\r\n\r\n')"
check "bad percent escape -> 400"        "HTTP/1.1 400 Bad Request" "$(raw 'GET /%zz HTTP/1.1\r\nHost: x\r\n\r\n')"
check "HTTP/1.0 without Host -> 200"     "HTTP/1.1 200 OK" "$(raw 'GET / HTTP/1.0\r\n\r\n')"

BIG_HEADER=$(head -c 10000 /dev/zero | tr '\0' 'a')
check "oversized headers -> 431"         431 "$(status -H "X-Big: $BIG_HEADER" "$BASE/")"

check "HEAD -> 200"                      200 "$(status -I "$BASE/")"
check "HEAD has no body"                 0 "$(curl -s -I "$BASE/" -o /dev/null -w '%{size_download}')"

EXPECTED_SIZE=$(wc -c < "$ROOT/index.html" | tr -d ' ')
check "Content-Length matches file"      "$EXPECTED_SIZE" "$(curl -s -o /dev/null -w '%{size_download}' "$BASE/")"

# 50 concurrent requests should all succeed.
OK=$(for _ in $(seq 1 50); do curl -s -o /dev/null -w "%{http_code}\n" "$BASE/" & done | grep -c 200; wait)
check "50 concurrent requests -> 200"    50 "$OK"

# Graceful shutdown on SIGTERM.
kill -TERM $PID
wait $PID
check "SIGTERM -> clean exit code 0"     0 "$?"
trap - EXIT

echo
echo "$PASS passed, $FAIL failed"
[[ $FAIL -eq 0 ]]
