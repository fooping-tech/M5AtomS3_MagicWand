#!/usr/bin/env bash
# One-time workspace setup (macOS / Linux). See docs/setup.md for details.
#   WORKSPACE defaults to the parent directory of this application.
set -euo pipefail
APP_DIR="$(cd "$(dirname "$0")/.." && pwd)"
WORKSPACE="${WORKSPACE:-$(cd "$APP_DIR/.." && pwd)}"
SDK_VER=1.0.1
cd "$WORKSPACE"
command -v uv >/dev/null || { echo "install uv (https://docs.astral.sh/uv/) or adapt to python -m venv"; exit 1; }
[ -d .venv ] || uv venv --python 3.12 .venv
source .venv/bin/activate
uv pip install west
[ -d .west ] || west init -l "$(basename "$APP_DIR")"
west update --narrow -o=--depth=1
west zephyr-export
uv pip install -r zephyr/scripts/requirements-base.txt
uv pip install esptool pyserial numpy pytest
west blobs fetch hal_espressif
if [ ! -d "$HOME/zephyr-sdk-$SDK_VER" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64) HOST=macos-aarch64 ;;
    Darwin-x86_64) HOST=macos-x86_64 ;;
    Linux-x86_64) HOST=linux-x86_64 ;;
    Linux-aarch64) HOST=linux-aarch64 ;;
  esac
  URL=https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v$SDK_VER
  curl -L "$URL/zephyr-sdk-${SDK_VER}_${HOST}_minimal.tar.xz" | tar xJ -C "$HOME"
  (cd "$HOME/zephyr-sdk-$SDK_VER" && ./setup.sh -t xtensa-espressif_esp32s3_zephyr-elf -c)
fi
echo "workspace ready: $WORKSPACE"
