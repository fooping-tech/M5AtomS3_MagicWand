# Hardware checklist (M5Stack AtomS3)

Status legend: **OK** = checked on the device and the result recorded;
**PENDING** = not checked yet (cannot be read from serial output, needs a person
looking at or handling the device); **N/A** = not applicable.

Device used: AtomS3 (ESP32-S3FN8, MAC/USB `/dev/cu.usbmodem1101`), USB-CDC
console, Zephyr v4.4.2 default firmware (`scripts/build.sh`). Date: 2026-12-08.

## 1. Pins (from M5Stack documentation and the Zephyr board files)

| Function | Pin | Source | Status |
|---|---|---|---|
| LCD MOSI / SCK / CS / DC / RST / BL | G21 / G17 / G15 / G33 / G34 / G16 | M5Stack docs, Zephyr board DTS | **OK** (text readable, orientation checked by the user) |
| IMU SDA / SCL (I2C0, MPU6886 @0x68) | G38 / G39 | M5Stack docs, Zephyr board DTS | **OK** (WHO_AM_I 0x19) |
| Button (front screen button) | G41 | schematic Sch_M5_AtomS3_v1.0 (USER_BUT = MTDI = GPIO41), Zephyr DTS `gpio1 9` (its comment says G42, which is wrong) | **OK** (short press used for ~120 samples) |
| USB console | USB-Serial/JTAG | Zephyr board | **OK** |

## 2. Checks done (read on the serial console)

| # | Check | Result | Status |
|---|---|---|---|
| 1 | Flash with `scripts/flash.sh` | flashed, boots | **OK** |
| 2 | MPU6886 detected, config read back | `WHO_AM_I=0x19`, FS +-2 g / +-2000 dps, ODR 100 Hz, DLPF 20/21 Hz | **OK** |
| 3 | Gyro calibration while lying still | bias -4.5, -2.1, 0.7 dps; still check passed | **OK** |
| 4 | Accelerometer magnitude at rest | approx. 9.8 m/s^2 (checked by the stillness test) | **OK** |
| 5 | Display driver init | `display 128x128 fmt 0x10` logged, no error | **OK** (driver only) |
| 6 | CNN self-test (`t`) | 16/16 argmax, max diff 2e-9; canvas 11/11 bit-exact | **OK** |
| 7 | Inference time (`b`) | 0.49 .. 12.0 ms (see inference report) | **OK** |
| 8 | IMU period, 100 ms | 99,996 .. 100,004 us (20 min) | **OK** |
| 9 | 20 min soak | PASS: IMU errors 0, pose drops 0, overruns 0, heap 60 B constant (`soak_result.json`) | **OK** |
| 10 | Data collection (`s` via `tools/collect_dataset.py`) | CSV + JSON saved, CRC OK | **OK** |
| 11 | Thread stack usage (`d`) | see `memory_report.md` section 3 | **OK** |

## 3. Checks still needed (need a person at the device)

### 3.1 LCD content - partly checked (orientation and text OK; colours/offset not reviewed)
1. Flash the default firmware, power the AtomS3.
2. Expected right after boot: black screen, status `CAL` at the top right,
   then `RUN` after ~1 s (keep the device still during calibration).
3. Move the device: white trajectory pixels appear in the 84x84 square at the
   top left (each canvas cell = 3x3 screen pixels); the number below the
   status counts set pixels; the label line shows `CIRCLE`/`EIGHT` and the
   confidence; the last line shows the inference time and the number of
   confirmed gestures.
4. Look for: wrong colours (red/blue swapped -> RGB/BGR setting), image
   shifted by a few pixels (panel offset in the board DTS), mirrored image
   (MADCTL), garbled text.
5. Record a photo and the result here.

### 3.2 Button and shake reset - OK (short press, shake); long / double press PENDING
* Short press (G41): confirmed by the user and by the data set collection
  (`collect_dataset.py --button`, ~120 presses, one record per press, no
  bounce duplicates seen).
* Shake reset (`CONFIG_APP_SHAKE_*`, threshold | |a| - g | > 7 m/s^2, 3 samples
  within 1 s): user check "shaking resets, drawing a circle does not"; detected
  peaks 10.4..19.7 m/s^2. Offline check on 20 recordings of normal gestures:
  0 false triggers at 7 m/s^2 (1 at 6 m/s^2, a 413 dps swing).
* Long press (>= 0.7 s, re-calibration) and double press (debug view): not
  checked yet - procedure: long press -> serial `long press: re-initialising
  attitude estimation` + `gyro cal #1`; double press -> bottom line shows
  `R+.. H..`.

### 3.3 IMU axis orientation - OK (2026-12-08)
Wand pose (decided by the user): **screen up, USB-C toward the user, pointing
forward**. Measured with `tools/collect_dataset.py` (IMU time series) while
the user moved the device:

* raw MPU6886 frame in this pose: +X = right, +Y = forward (away from the
  USB-C connector), +Z = up (az = +9.8 m/s^2 at rest)
* tip left (yaw, rotation about the vertical) -> gz > 0 -> heading +55 deg
  -> left part of the image; tip up -> roll > 0 -> upper part of the image
* so the identity mapping (`axis-order <0 1 2>`, `axis-invert <0 0 0>`) is
  correct; the panel was upside down in this pose, which made the drawing
  look mirrored. Fixed by `CONFIG_APP_DISPLAY_ROTATE_180=y` (software).
* user check after the fix: left/right and up/down are drawn in the right
  direction, text is readable.

Notes from the measurements
* Tilting the device left/right (bank, rotation about the forward axis) is
  pitch, which the original algorithm does not draw. Near +-90 deg of bank the
  Euler angles become singular (gimbal lock) and roll/heading jump (seen:
  roll 125 deg, heading 128 deg). Draw by swinging the tip (yaw), as with the
  original wand.
* Fast swings (gyro peaks of 460 dps) are under-sampled at 10 Hz single
  reads: heading did not return to 0 after a swing (+43 deg left over).
  `CONFIG_APP_IMU_PERIOD_MS=10` + `CONFIG_APP_IMU_OVERSAMPLE=10` averages the
  gyro over each 100 ms step (not the default, to stay close to the original).

### 3.4 BLE - PENDING (build only)
1. `scripts/build.sh ble && scripts/flash.sh ble`.
2. A phone app such as nRF Connect: scan for `AtomS3-Wand`.
3. Connect; service `7a1e0001-5a1d-4e2b-9c43-6d61676963aa`, characteristic
   `7a1e0002-...` (read, notify). Enable notifications.
4. Short-press the button (or wait for a confirmed gesture): an 8-byte
   notification `[class u8][conf % u8][time us u16 LE][event no u32 LE]`.
5. Check that IMU timing stays at 100 ms while connected (`d`).

### 3.5 Long-run with real motion - PENDING
The soak run was done with the device lying on the desk (canvas and
inference were still exercised: ~10 canvas updates/s from sensor noise). Repeat for 20 min
while moving the device, then `d`.

## 4. Known limitations
* GC9107 panel driven with the ST7789V driver from the official board
  definition; colour/offset are as configured upstream.
* Temperature in the MPU6886 driver uses the datasheet formula
  (raw / 326.8 + 25 degC), not checked against a thermometer.
