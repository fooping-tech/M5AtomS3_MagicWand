#!/usr/bin/env bash
# Capture the serial console.
#   scripts/monitor.sh                    reset + 10 s boot log
#   scripts/monitor.sh 30 "t,d"           30 s, send self-test + diagnostics
set -euo pipefail
source "$(dirname "$0")/env.sh"
SECS="${1:-10}"
SEND="${2:-}"
[ -n "$PORT" ] || { echo "no serial port found; set PORT=/dev/..."; exit 1; }
if [ -z "$SEND" ]; then
  python "$APP_DIR/tools/serial_log.py" --port "$PORT" --reset --seconds "$SECS"
else
  python "$APP_DIR/tools/serial_log.py" --port "$PORT" --seconds "$SECS" --send "$SEND" --send-delay 1 --gap 2
fi
