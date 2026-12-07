# Architecture

## 1. Layers

```
+-------------------------------------------------------------+
| app (src/main.c, src/*/..._thread.c)   Zephyr threads, msgq, |
|                                         events, mutex        |
+-------------------+-------------------+---------------------+
| hardware layer     | portable core (no RTOS, no heap, C99)   |
|  drivers/sensor/   |  src/ahrs/madgwick.c    attitude        |
|   mpu6886 (Sensor  |  src/canvas/wand_canvas.c  28x28 image  |
|   API driver)      |  src/inference/wand_cnn.c  CNN          |
|  src/display/      |  src/event/button.c     button gestures |
|                    |  src/imu/shake.c        shake detection |
|   (Display API)    |  models/converted/*     weights (const) |
|  src/event/ (GPIO) |                                         |
|  src/communication/|                                         |
|   (BLE GATT)       |                                         |
+-------------------+-----------------------------------------+
| Zephyr v4.4.2: board m5stack_atoms3/esp32s3/procpu          |
+-------------------------------------------------------------+
```

The portable core is compiled unchanged on the PC (`tests/host`) and is the
part that moves to other boards. Everything board specific is reached
through Zephyr APIs and devicetree aliases (`accel0`, `sw0`,
`zephyr,display`, `zephyr,console`).

### Porting to XIAO nRF52840 Sense (not done, plan)
* IMU is an LSM6DS3TR-C: Zephyr has `st,lsm6dsl`/`st,lsm6ds3tr-c` drivers;
  only `accel0` alias and the axis mapping are needed - the sensor thread
  uses the generic Sensor API (m/s^2, rad/s).
* No LCD: `display_module_init()` fails gracefully and the display thread
  exits; results are available on serial and BLE.
* Button: the board has no user button on all variants; `sw0` alias needed or
  `event_module_init()` reports `-ENODEV` and serial commands remain.
* BLE: same GATT code (Zephyr host), controller = SoftDevice/Zephyr LL.
* Cortex-M4F: `CONFIG_FPU_SHARING=y` is also required there.

## 2. Threads and data flow

| Thread | Prio | Period / trigger | Work | Stack (size / measured used) |
|---|---|---|---|---|
| sensor | 2 | `k_timer` 100 ms -> `k_sem` | Sensor API fetch, unit conversion, gyro bias, shake detection (`src/imu/shake.c` -> `EV_REQ_RESET`), Madgwick, pose -> `pose_q` | 2048 / 1088 |
| canvas | 3 | `k_msgq_get(pose_q)` | `wand_canvas_draw()` under `app.lock` | 1024 / 400 |
| event | 4 | GPIO IRQ -> `k_event` or 10 ms poll | button state machine, serial commands, data dump | 3072 / 832 |
| infer | 6 | `k_timer_status_sync` 100 ms | snapshot (784 B copy), CNN outside the lock, result | 2048 / 448 |
| display | 7 | 100 ms | snapshot, draw changed regions only | 2048 / 896 |

Stack "used" values are the high-water marks reported by the `d` command
(`k_thread_stack_space_get`, `CONFIG_INIT_STACKS`) after the benchmark and
20-minute soak (`soak_result.json`).

```
k_timer ISR --give--> sensor --pose_q (k_msgq, 16)--> canvas --mutex--> app.canvas
                         ^                                                 |
                         | k_event EV_REQ_RESET / EV_REQ_RECAL              | snapshot
GPIO ISR --k_event--> event --------------------------------> infer --mutex--> app.result
UART poll ----------> event                                     display <-- snapshots
                                                                 BLE notify (event)
```

Rules
* Interrupt handlers only give a semaphore or post an event. No I2C, SPI or
  float in ISRs.
* The sensor thread has the highest priority and never waits on long
  locks: `app.lock` is held only for copies (<= 900 B); the data log ring is
  frozen (not locked) while being dumped.
* Reset ordering: the event thread posts `EV_REQ_RESET`; the sensor thread
  re-initialises the filter, purges `pose_q` and sends a reset marker through
  `pose_q`, so the canvas is cleared exactly between the last old and the
  first new pose.
* Inference copies the 784-byte image, then runs without holding the lock.
* `CONFIG_FPU_SHARING=y`: three threads use float (see inference report).
* Threads are created in `main()` after all modules are initialised; the
  sampling timer is started by the sensor thread after calibration.

## 3. Units and axes

| Stage | accel | gyro | angles |
|---|---|---|---|
| MPU6886 driver (Sensor API) | m/s^2 | rad/s | - |
| sensor thread -> Madgwick | m/s^2 (normalised) | **deg/s** (x 57.29578) | - |
| Madgwick output | - | - | deg; yaw + 180 like Arduino lib |
| canvas | - | - | heading = yaw - 180, roll |

The original BMI270 path delivered m/s^2 and deg/s, so the filter inputs
are numerically compatible. Axis remapping is done in the driver from
devicetree (`axis-order`, `axis-invert`). For the wand pose "screen up,
USB-C toward the user, pointing forward" the raw MPU6886 frame is already
+X right, +Y forward, +Z up, so the mapping is identity (measured on the
device, `hardware_checklist.md` 3.3). In this pose the panel is upside down;
`CONFIG_APP_DISPLAY_ROTATE_180` rotates the output in software (each stripe is
reversed and its position mirrored before `display_write`).

## 4. MPU6886 driver

`invensense,mpu6886` (`dts/bindings/sensor/invensense,mpu6886.yaml`,
`drivers/sensor/mpu6886/mpu6886.c`). The board file declares the chip as
`invensense,mpu6050`; the upstream MPU6050 driver accepts WHO_AM_I 0x19, but
it does not reset the chip, configure the DLPF/`ACCEL_CONFIG2`, support
sampling-frequency/offset attributes or axis remapping, and its temperature
formula is the MPU6050 one. The overlay switches the node to the new driver.

* init: bus ready, WHO_AM_I (5 tries, must be 0x19), DEVICE_RESET and wait,
  CLKSEL=1, all axes on, DLPF, FS, SMPLRT_DIV; every write is read back
  (error -> `-EIO` with log)
* fetch: 14-byte burst 0x3B..0x48; error counter
* attributes: `SAMPLING_FREQUENCY` (4..1000 Hz), `FULL_SCALE` (accel m/s^2,
  gyro rad/s), `OFFSET` (accel/gyro, output frame, SI units)
* defaults (overlay): +-2 g, +-2000 dps (as the original BMI270), ODR 100 Hz,
  gyro DLPF 20 Hz, accel DLPF 21.2 Hz

## 5. Display

ST7789V-compatible driver from the board definition (the AtomS3 panel IC is
a GC9107 per M5Stack documentation; Zephyr drives it with `sitronix,st7789v`
and panel-specific init parameters), 128x128 RGB565 over MIPI-DBI SPI. No
LVGL, no frame buffer: one 4 KiB strip buffer; regions are re-sent only when
their content changes. Glyphs are read from Zephyr's CFB 10x16 font table.

```
+--------------------------+-----+
| 84x84 trajectory (x3)    | RUN |   status: INI/CAL/RUN/ERR
|                          | 123 |   number of set pixels
+--------------------------+-----+
| CIRCLE  99%                    |   label + confidence
| 1.79ms #3                      |   inference time + confirmed gestures
+--------------------------------+   (debug view: R+12.3 H-45.0)
```

## 6. Memory policy
* No heap use by the application (heap 4 KiB, 60 B allocated by the system).
* Weights and golden vectors are `const` (flash, XIP).
* Static buffers: canvas 784 B (+ snapshots), CNN scratch 2,608 B, LCD strip
  4,096 B, IMU log ring 10,240 B (256 records, `CONFIG_APP_DATALOG_RECORDS`).
* Networking/Wi-Fi off; BLE only with `overlay-ble.conf`.
