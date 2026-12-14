#!/usr/bin/env bash
# Driver 2 networked demo: launches the Exchange and the EMSX as two processes talking over
# UDP (market data) + TCP 1 (orders/reports) + TCP 2 (retransmit recovery). Self-terminating.
#
#   scripts/run_net_demo.sh [build_dir] [num_messages]
set -uo pipefail

BUILD="${1:-build/release}"
N="${2:-20000}"
PACED="${3:-0}"   # 3rd arg != 0 -> replay at the stream's timestamps (100k/s then 20k/s)
EX="$BUILD/exchange_simulator/app/exchange_server"
EMSX="$BUILD/trading_system/app/emsx_client"

if [[ ! -x "$EX" || ! -x "$EMSX" ]]; then
  echo "binaries not found under $BUILD — build first:  make build" >&2
  exit 1
fi

echo "== Driver 2 networked demo (messages=$N, paced=$PACED) =="
"$EX" "$N" "$PACED" &
EX_PID=$!
sleep 0.3           # let the exchange bind its listeners
"$EMSX" &
EMSX_PID=$!

# Watchdog: never hang the demo.
( sleep 90; kill "$EX_PID" "$EMSX_PID" 2>/dev/null ) &
WD_PID=$!

wait "$EMSX_PID" 2>/dev/null || true
wait "$EX_PID" 2>/dev/null || true
kill "$WD_PID" 2>/dev/null || true
echo "== demo complete =="
