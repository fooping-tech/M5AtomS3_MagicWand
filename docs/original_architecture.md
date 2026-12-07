# Phase 0: Analysis of the original Spresense magic wand

Source analysed: <https://github.com/fooping-tech/Spresense_6dof_add_on>, commit
`dbd56c5608ef4483abc17bd5cce58c263a44004d` (2025-08-16),
`example/Spresense_magic_wand/` and `example/Spresense_magic_wand_ir_transmission/`.
The original sources are not modified or copied into this project. Only
`model/model.nnb` is copied to `models/original/model.nnb`.

## 1. Files

| File | Role |
|---|---|
| `Spresense_magic_wand.ino` | setup/loop, DNNRT inference (`CheckCommand`), mode handling, LEDs |
| `FUNC.ino` | timer ISR with Madgwick update, gyro "calibration", canvas reset, serial commands, CSV save |
| `IMU.ino` | BMI270 configuration, reading, 3-sample gyro moving average, still detection |
| `CANVAS.h/.cpp` | trajectory canvas (240x240 virtual, 28x28 output) |
| `SW.h` | button helper (change detection, short/long/double) |
| `BMI270_Arduino.*`, `bmi2*.c/h`, `I2Cdev.*` | Bosch BMI270 driver |
| `model/model.nnb` | NNabla C Runtime network (4,928 bytes) |

Both example directories contain the **same** `model.nnb` (byte identical,
SHA-256 `701b69d2d73bf348ecc2c828b65110fb6838db5c7b91894dd372ded8f2a0ca30`).
The IR variant differs only in the trigger logic (it sends `'1'..'3'` over
`Serial2` at 2400 baud, modulated at 37.9 kHz, when the wand stops after a
fast motion) and in NeoPixel effects. **Training data and the NNC/NNP training
project are not in the repository**, so the dataset, the training settings and
the meaning of the class order cannot be checked against their source.

## 2. The CNN (from model.nnb)

The format was decoded from the NNabla C Runtime sources
(`sony/nnabla-c-runtime` commit `3841b62c`, `include/nnablart/network.h`,
`src/runtime/runtime.c`, `src/runtime/function_context.c`) with
`tools/nnb.py`, and cross-checked with the official runtime's own
`nnablart dump`.

Header: NNB version **2**, api_level **1** (legacy function ids), 50 index
entries, 4,672 byte data area, 2 activation buffers.

| # | Function (type id) | Input | Output | Arguments | MACs |
|---|---|---|---|---|---|
| f0 | Convolution (1 = CONVOLUTION_0) | x[1,1,28,28], W[10,1,7,7], b[10] | [1,10,22,22] | base_axis 1, pad (0,0), stride (1,1), dilation (1,1), group 1 | 237,160 |
| f1 | MaxPooling (5 = MAX_POOLING_0) | [1,10,22,22] | [1,10,5,5] | kernel (4,4), stride (4,4), ignore_border 1, pad (0,0) | 0 |
| f2 | ReLU (14) | [1,10,5,5] | [1,10,5,5] | inplace 1 | 0 |
| f3 | Affine (0) | [1,10,5,5] (flatten C,H,W = 250), W[250,2], b[2] | [1,2] | base_axis 1 | 500 |
| f4 | Softmax (16) | [1,2] | [1,2] | axis 1 | 0 |

* Total **237,660 MACs** for the dense formulation; **1,002 FP32 parameters
  (4,008 bytes)**.
* Activation: ReLU after pooling, Softmax output.
* Pooling with ignore_border drops conv rows/cols 20 and 21.
* RAM of the original runtime: two buffers of 784 and 4,840 floats
  (3,136 + 19,360 = 22,496 bytes) plus runtime contexts. On the ESP32-S3 the
  measured heap use of the official runtime is 24,072 bytes
  (`docs/inference_report.md`).

### 2.1 Affine weights are stored transposed

The `.nnb` exporter transposes Affine weights
(`nnabla/python/src/nnabla/utils/converter/nnablart/utils.py`,
`affine_transpose_weight()`, registered in `NNB_PREPROCESS_LIST`), while the
declared variable shape stays `[250, 2]`. The C runtime reads
`w[j * n_in + i]` (`affine_generic.c`). Reading the data in the declared
shape gives wrong results (argmax agreed in only 2/16 test images before this
was handled). `tools/nnb.py` undoes the transpose; after that the numpy
reference, the official NNabla C Runtime and the native engine agree
(`docs/inference_report.md`).

### 2.2 Output classes: 2, not 4

The sketch declares `labels[4] = {"EIGHT", "CIRCLE", "MINUS", "NON"}`, but the
network output is `[1,2]`. Only indices 0 (EIGHT) and 1 (CIRCLE) can be
produced; `maxIndex()` never returns MINUS or NON with this model.

Probing the model (synthetic trajectories from the original canvas
algorithm, amplitude 20..80 deg, 15..60 points, also transposed images):
* every circle / eight / minus / still trajectory -> class 1 (CIRCLE),
  P(EIGHT) <= 0.006;
* class 0 (EIGHT) only appears for dense blobs (e.g. a filled 7x7 block in
  the lower centre, or random images with >= 70-80 % pixels set, or the
  all-ones image).

So the public `model.nnb` does not separate the gestures that the sketch
names. Possible explanations (cannot be verified without the training
project): it is an early/placeholder model, or it was trained on data whose
appearance differs from what the published canvas code produces. **The port
preserves the weights exactly, but recognition quality cannot be better than
this model.** See `README.md` "Model limitations" for the alternative
(collect data with the new serial collection mode and retrain).

## 3. Input image

* `CANVAS` stores `output[x * 28 + y]` (x = heading axis, y = roll axis).
* `CheckCommand()` copies `dnnbuf[count++] = output[i + 28 * j]` with `i`
  outer, `j` inner, i.e. `dnnbuf[i*28 + j] = pixel(x = j, y = i)`.
  The network therefore sees a **row-major image, row = y (roll),
  column = x (heading)**. `PrintSerial28()` and the CSV writer use the same
  order, so the CSV files are images in the natural orientation.
* Pixel values are 0 or 1 (int converted to float).

## 4. Trajectory generation (`CANVAS::WandDraw28`)

```
x1 = (int)(-1 * (heading + 0) * 1.4f + 120)      // virtual 240x240 plane
y1 = (int)(-1 * (roll    + 0) * 1.4f + 120)
cell = v * 28 / 240                              // C integer division (toward 0)
DrawPointsOnLine(prev_cell, cell, 5 points, t = 0, .25, .5, .75, 1)
x0, y0 = x1, y1                                  // starts at (120,120) after reset
```
Points outside 0..27 are dropped; virtual coordinates in (-240/28, 0)
truncate to cell 0 (C semantics), this is reproduced. `WandDraw28` is called
every `loop()` iteration with the latest heading/roll; repeated calls with an
unchanged pose only redraw the same pixel, so drawing once per attitude
update is equivalent.

## 5. IMU, units and Madgwick

* BMI270 configuration: accel ODR 200 Hz, +-2 g, avg4, performance mode;
  gyro ODR 100 Hz, +-2000 dps, normal mode.
* `bmi2_get_sensor_float()` returns **accel in m/s^2** (`lsb_to_mps2`,
  GRAVITY_EARTH 9.80665) and **gyro in deg/s** (`lsb_to_dps`).
* Accel corrections: gain X,Y = 1.0101, offset Y = -0.01 (m/s^2) - negligible
  for the filter because Madgwick normalises the accelerometer vector.
* Gyro: 3-sample moving average of the readings taken in `loop()` (loop rate
  is not fixed; it includes the DNN inference), minus `IMU_offset*` which is
  set once in `IMU_Init()` to the moving average of the first samples.
* Madgwick: Arduino `MadgwickAHRS` library 1.2.0, `begin(1000000/INTERVAL)` =
  10 Hz, beta 0.1 (library default), `update(gx,gy,gz,ax,ay,az,0,0,0)` with
  zero magnetometer -> IMU-only update; gyro expected in deg/s.
  `getRoll()/getPitch()` in degrees, `getYaw()` = yaw*57.29578 + 180.
* Offsets: `roll0/pitch0/head0` are read from a **fresh** filter, i.e. 0, 0,
  180. Hence `heading = yaw_deg + 180 - 180 = atan2(...)` in (-180, 180],
  `roll` in degrees. Only `heading` and `roll` are drawn.
* Sampling: the timer interrupt (`attachTimerInterrupt`, 100,000 us) runs the
  Madgwick update every 100 ms **in interrupt context**.
* Axis convention of the add-on board: see the "センサ方向" picture in the
  repository README; the mapping to the AtomS3 is hardware dependent (see
  `docs/hardware_checklist.md`).

## 6. Problems in the original code (and how the port handles them)

| Problem | Port |
|---|---|
| `MadgWick_Init()` does `filter = new Madgwick()` on every reset without `delete` (leak) | filter state is a static struct re-initialised in place |
| `new CANVAS(240,240,…)` allocates 240*240 ints (230,400 bytes) per reset, only 784 entries used | static 784-byte `uint8_t` canvas |
| `GyroInit()` sums `gyrox` 100 times without reading new samples; `MadgWick_Init()` zeroes the result; `gyrox0` is never used | bias = mean of 100 fresh samples (10 ms apart) with a stillness check, applied as Sensor API `SENSOR_ATTR_OFFSET` |
| Sensor read, filter update (ISR) and inference/drawing (loop) share globals without synchronisation; `filter` pointer replaced while the ISR may use it | sensor thread owns the filter; pose sent by `k_msgq`; canvas/result under `k_mutex`; reset requests via `k_event` and an in-band reset marker |
| Timer interrupt attached before the filter/canvas exist | timer started by the sensor thread after calibration and filter init; threads created after all modules |
| Heavy work (I2C via averages, Madgwick) in interrupt context | ISR only gives a semaphore |
| `SW_Check()` triggers on press **and** release | debounced short/long/double state machine |
| `IMU_checkSensorValues() < AccValue` compares a bool with 0.04 | still detection not ported (unused) |

## 7. Serial / data collection (original)

`s` save CSV `<label><number>.csv` to SD (28 rows x 28 comma separated
values), `l` label++ (wraps after 5), `p` print the 28x28 image, `r` reset
canvas. Ported over USB serial (README "データ収集").
