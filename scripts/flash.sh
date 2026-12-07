#!/usr/bin/env bash
# Flash the firmware over USB (esptool via west).  scripts/flash.sh [variant]
set -euo pipefail
source "$(dirname "$0")/env.sh"
VARIANT="${1:-default}"
case "$VARIANT" in
  default)  BUILD_DIR="$APP_DIR/build/fw" ;;
  ble)      BUILD_DIR="$APP_DIR/build/fw_ble" ;;
  nnablart) BUILD_DIR="$APP_DIR/build/fw_nnrt" ;;
  dense)    BUILD_DIR="$APP_DIR/build/fw_dense" ;;
esac
[ -n "$PORT" ] || { echo "no serial port found; set PORT=/dev/..."; exit 1; }
cd "$WORKSPACE"
west flash -d "$BUILD_DIR" --esp-device "$PORT"
