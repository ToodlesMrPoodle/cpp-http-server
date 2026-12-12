#!/usr/bin/env bash
# Load test with ApacheBench (ships with macOS; `apt install apache2-utils` on Linux).
# Usage: scripts/bench.sh <path-to-server-binary> [requests]
set -eu

BIN="${1:-./build/http_server}"
REQUESTS="${2:-20000}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)/www"
PORT=$((20000 + RANDOM % 20000))
URL="http://127.0.0.1:$PORT/index.html"

"$BIN" -p "$PORT" -r "$ROOT" -q > /dev/null &
PID=$!
trap 'kill $PID 2>/dev/null; wait $PID 2>/dev/null' EXIT
sleep 0.5

echo "Benchmarking $URL ($REQUESTS requests per run, Connection: close)"
printf "\n%-12s %12s %10s %10s %10s %8s\n" "concurrency" "req/sec" "p50 (ms)" "p99 (ms)" "max (ms)" "failed"
for C in 10 50 100; do
  OUT=$(ab -q -n "$REQUESTS" -c "$C" "$URL" 2>&1)
  RPS=$(awk '/Requests per second/ {print $4}' <<< "$OUT")
  FAILED=$(awk '/Failed requests/ {print $3}' <<< "$OUT")
  P50=$(awk '$1 == "50%" {print $2}' <<< "$OUT")
  P99=$(awk '$1 == "99%" {print $2}' <<< "$OUT")
  MAX=$(awk '$1 == "100%" {print $2}' <<< "$OUT")
  printf "%-12s %12s %10s %10s %10s %8s\n" "$C" "$RPS" "$P50" "$P99" "$MAX" "$FAILED"
done
