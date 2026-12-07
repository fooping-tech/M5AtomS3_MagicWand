#!/usr/bin/env bash
# Build the firmware.
#   scripts/build.sh                 default (native CNN, no BLE)
#   scripts/build.sh ble             + BLE GATT service
#   scripts/build.sh nnablart        method C evaluation (NNabla C Runtime)
#   scripts/build.sh dense           native CNN, dense convolution (reference)
set -euo pipefail
source "$(dirname "$0")/env.sh"
VARIANT="${1:-default}"
EXTRA=()
case "$VARIANT" in
  default)  BUILD_DIR="$APP_DIR/build/fw" ;;
  ble)      BUILD_DIR="$APP_DIR/build/fw_ble";  EXTRA=(-DEXTRA_CONF_FILE=overlay-ble.conf) ;;
  nnablart) BUILD_DIR="$APP_DIR/build/fw_nnrt"; EXTRA=(-DEXTRA_CONF_FILE=overlay-nnablart.conf) ;;
  dense)    BUILD_DIR="$APP_DIR/build/fw_dense"; EXTRA=(-DCONFIG_APP_CNN_SKIP_ZERO=n) ;;
  *) echo "unknown variant $VARIANT"; exit 2 ;;
esac
cd "$WORKSPACE"
west build -p auto -b "$BOARD" -d "$BUILD_DIR" "$APP_DIR" -- ${EXTRA[@]+"${EXTRA[@]}"}
echo "built: $BUILD_DIR/zephyr/zephyr.bin"
