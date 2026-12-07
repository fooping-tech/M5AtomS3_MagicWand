# Development environment

Verified on macOS 26 (Apple Silicon) on 2026-12-08. Linux follows the same
steps with the matching SDK archive.

| Component | Version | Notes |
|---|---|---|
| Zephyr | **v4.4.2** (pinned in `west.yml`) | patch release of 4.4; v4.5.0 also has the board |
| Zephyr SDK | **1.0.1** (`zephyr/SDK_VERSION`) | minimal bundle + `xtensa-espressif_esp32s3_zephyr-elf` (GCC 14.3.0) |
| hal_espressif | revision from Zephyr v4.4.2 manifest | + binary blobs (`west blobs fetch hal_espressif`) |
| mbedtls, tf-psa-crypto | from Zephyr v4.4.2 manifest | only needed for the BLE build |
| nnabla-c-runtime | 3841b62c | only for the method C evaluation build |
| Python | 3.12 (venv) | west, Zephyr requirements-base, esptool, pyserial, numpy, pytest |
| Host tools | cmake >= 3.20, ninja, dtc | Homebrew: `brew install cmake ninja dtc` |

Board: `m5stack_atoms3/esp32s3/procpu` - the official definition in
`zephyr/boards/m5stack/m5stack_atoms3/` (AtomS3, not AtomS3R).

## Steps

```bash
brew install cmake ninja dtc uv           # or your distribution's packages
mkdir wand-ws && cd wand-ws
git clone https://github.com/fooping-tech/M5AtomS3_MagicWand.git zephyr_magic_wand   # directory name must match west.yml self.path
zephyr_magic_wand/scripts/setup_workspace.sh
```

`setup_workspace.sh` creates `.venv`, runs `west init -l zephyr_magic_wand`,
`west update`, installs the Python requirements, fetches the Espressif blobs
and installs Zephyr SDK 1.0.1 with the ESP32-S3 toolchain into
`~/zephyr-sdk-1.0.1`.

Workspace layout (T2 topology, the application is the manifest repository):

```
wand-ws/
  .west/  .venv/
  zephyr/                      v4.4.2
  modules/hal/espressif/  modules/crypto/{mbedtls,tf-psa-crypto}/  modules/lib/nnabla-c-runtime/
  zephyr_magic_wand/           this project
```

## Build / flash / log

```bash
cd zephyr_magic_wand
scripts/build.sh            # build/fw   (variants: ble, nnablart, dense)
scripts/flash.sh            # PORT=/dev/cu.usbmodemXXXX if not auto-detected
scripts/monitor.sh          # reset + boot log
scripts/monitor.sh 5 "t,d"  # self-test + diagnostics
scripts/host_test.sh        # PC tests
```

Equivalent raw commands:

```bash
west build -b m5stack_atoms3/esp32s3/procpu -d build/fw .
west flash -d build/fw --esp-device /dev/cu.usbmodem1101
west build -d build/fw -t ram_report      # / rom_report
```

If the AtomS3 does not enter the bootloader automatically, hold the reset
button for ~2 s until the internal green LED lights, then flash.

Notes
* Without `west blobs fetch hal_espressif` the default build works but the
  BLE build fails with "Blob ... libphy.a missing".
* The PC golden comparison against the official NNabla C Runtime needs the
  `nnablart` CLI: build `modules/lib/nnabla-c-runtime` with
  `cmake -G Ninja -DCMAKE_POLICY_VERSION_MINIMUM=3.5 <src> && ninja`, then
  `NNABLART=<build>/src/nnablart/nnablart scripts/host_test.sh`.
* Method B (`tools/convert_tflite.py`) needs `pip install tensorflow` in a
  separate venv; it is not needed for the firmware.
