#!/usr/bin/env bash
# Common environment for the helper scripts. Source it or let the scripts do it.
#   WORKSPACE : west workspace (contains .west/, zephyr/, modules/)
#   VENV      : Python virtualenv with west + Zephyr requirements
#   PORT      : serial port of the AtomS3 (USB Serial/JTAG)
APP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORKSPACE="${WORKSPACE:-$(cd "$APP_DIR/.." && pwd)}"
VENV="${VENV:-$WORKSPACE/.venv}"
BOARD="${BOARD:-m5stack_atoms3/esp32s3/procpu}"
export ZEPHYR_SDK_INSTALL_DIR="${ZEPHYR_SDK_INSTALL_DIR:-$HOME/zephyr-sdk-1.0.1}"
if [ -z "${PORT:-}" ]; then
  PORT="$(ls /dev/cu.usbmodem* /dev/ttyACM* 2>/dev/null | head -n1 || true)"
fi
# shellcheck disable=SC1091
source "$VENV/bin/activate"
