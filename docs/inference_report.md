# Inference: porting methods, accuracy and performance

All numbers below were **measured**; anything not measured is marked as such.
Device: M5Stack AtomS3 (ESP32-S3FN8, 240 MHz, no PSRAM), Zephyr v4.4.2,
Zephyr SDK 1.0.1 (GCC 14.3.0). Times use the CPU cycle counter
(`k_cycle_get_32`, 240 MHz). Measured on 2026-12-08.

## 1. PC reference ("golden") chain

`tools/reference_inference.py` runs the same 16 inputs through

1. a numpy FP64/FP32 re-implementation of the graph (`tools/nnb.py`),
2. the **official NNabla C Runtime** CLI (`nnablart infer`, built from
   `sony/nnabla-c-runtime` 3841b62c on macOS) - the runtime family used by
   Spresense DNNRT, taken as the reference,
3. the native engine (`src/inference/wand_cnn.c`) compiled for the host.

Inputs: 9 synthetic trajectories (circle/eight/minus, 3 sizes each, drawn with
a bit-accurate model of `CANVAS::WandDraw28`), a single point, a clipping
trajectory, 3 random binary images (5/15/50 %), all-zeros, all-ones.

| Implementation | max abs diff vs NNabla C Runtime | argmax agreement |
|---|---|---|
| numpy FP64 | 7.99e-08 | 16/16 |
| numpy FP32 | 2.91e-09 | 16/16 |
| native C engine (host) | 2.79e-09 | 16/16 |
| TFLite FP32 (method B, host) | 1.12e-08 | 16/16 |
| TFLite INT8 (method B, host) | 3.91e-03 | 16/16 |

The expected probabilities are stored in `tests/golden/` and used by the
host C tests (`tests/host/test_golden.c`) and the on-target self-test.

## 2. Methods compared

| | A. Native C engine (adopted) | B. TensorFlow Lite (Micro) | C. NNabla C Runtime |
|---|---|---|---|
| Model source | weights extracted from .nnb, bit-exact (`tools/convert_model.py`) | Keras model rebuilt with the .nnb weights (`tools/convert_tflite.py`) | `model.nnb` as is |
| Status | **on target** | PC only (conversion + TFLite interpreter); **not run on target** | **on target** (evaluation build `overlay-nnablart.conf`) |
| Model size | 4,008 B of `const float` in flash | 6,180 B (FP32 .tflite), 3,808 B (INT8) | 4,928 B .nnb in flash |
| Accuracy vs reference (target) | max 2e-9, argmax 16/16 | (host) 1.1e-8 FP32 / 3.9e-3 INT8 | 0 (bit identical), argmax 16/16 |
| Inference time (target) | 0.49 ms (empty) .. 2.3 ms (typical) .. 12.0 ms (all pixels set); dense variant 12.4 ms | not measured | 57.6 .. 60.8 (avg) .. 106.9 ms |
| RAM for inference | 2,608 B static scratch + 784 B snapshot, no heap | not measured (tensor arena) | 24,072 B heap after init (+ contexts) |
| Flash (whole firmware) | 164,068 B | not measured | 231,140 B (+67 KB) |
| External dependency | none | TensorFlow (conversion), tflite-micro module + C++ runtime | sony/nnabla-c-runtime (Apache-2.0), heap, a `CONFIG_LOG` macro clash with Zephyr had to be worked around |
| Maintainability | ~180 lines, fixed topology (converter rejects other graphs) | generic, but NCHW->NHWC weight re-ordering needed | generic, runs any supported .nnb unchanged |

Method B on target was not built: `tflite-micro` is **not part of the Zephyr
v4.4.2 manifest** (`zephyr/west.yml` has no tflite-micro entry), so it would
have to be added as an external west project with its own CMake integration
(C++, flatbuffers), plus an operator resolver with Conv2D/MaxPool2D/Relu/
FullyConnected/Softmax and a tuned arena. Given that A already meets every
target with no heap and exact results, the work was not done; the steps are
listed in section 5. ESP-NN (Espressif's optimised kernels) is an ESP-IDF
component; neither `zephyr/west.yml` v4.4.2 nor `hal_espressif` contains it,
so it was not used.

**Decision: method A** (smallest RAM, no heap, fastest, exact).

## 3. Native engine details (method A)

* Topology is fixed; `tools/convert_model.py` refuses any other graph.
* Conv + MaxPool fused: only the 20x20 convolution outputs used by pooling
  are computed, one channel at a time (1,600 B buffer), no [10,22,22] buffer.
* Input is binary: the "scatter" kernel adds the 7x7 kernel to the outputs
  of each set pixel. The accumulation order per output is identical to the
  dense loop, so results are **bit-identical** to the dense form (verified on
  56 images on the host); cost is proportional to the number of set pixels.
* Compiled with `-O2` for this file (at `-Os` the Xtensa inner loop spills
  registers: dense 12-15 ms).
* Per-image times on target (`b` command, 20 repetitions each):

| image | set pixels | avg us |
|---|---|---|
| zeros | 0 | 493 |
| still (1 point) | 1 | 521 |
| minus_a40 | 14 | 871 |
| circle_a30 | 39 | 1,561 |
| circle_a40 | 49 | 1,795 |
| eight_a40 | 51 | 1,853 |
| eight_a55 | 74 | 2,258 |
| rand15 | 107 | 1,920 |
| rand50 | 368 | 5,948 |
| ones | 784 | 11,990 |

### Problem found on target: FPU context

The first on-target self-test failed (max diff 7e-5, later 1e-1, varying
between runs for the same input). Cause: `CONFIG_FPU_SHARING` was off, so
the Xtensa FP registers were not saved on context switch
(`arch/xtensa/core/xtensa_asm2_util.S`) and the CNN was corrupted when the
sensor thread (Madgwick, float) preempted it. With `CONFIG_FPU_SHARING=y` the
result is deterministic and matches the reference.

## 4. Targets vs measured

| Item | Target | Measured |
|---|---|---|
| CNN inference time | <= 50 ms | 0.49-12.0 ms (method A), typical trajectories 0.9-2.3 ms |
| IMU period | 100 ms | 99.996-100.004 ms (min/max over the 20 min soak, 0 overruns; sensor work max 1.67 ms) |
| Trajectory buffer | 784 B | 784 B (`struct wand_canvas.px`) |
| PSRAM | 0 B | 0 B (AtomS3 has none; no PSRAM config) |
| Agreement with FP32 model | same class | argmax 16/16, max diff 2e-9 vs official runtime |
| Memory leak | none | heap allocated constant (60 B, system) over the 20 min soak; see `memory_report.md` |
| Recognition accuracy | - | **cannot be evaluated**: no labelled data set is available and the public model outputs CIRCLE for all synthetic gestures (`original_architecture.md` 2.2) |

## 4b. Retrained 4-class model (current firmware model)

The public `model.nnb` has 2 outputs (official `nnablart dump`: Affine
`(250 2)`, output `(1 2)`), so a 4-class model (EIGHT/CIRCLE/MINUS/NON) with the
same topology was trained on data collected on the AtomS3 (README "モデル",
`tools/train_model.py`, `docs/reports/train_report.json`) and written as
`models/trained/model.nnb` with the original layout (`tools/nnb_write.py`).

| Check | Result |
|---|---|
| Hold-out (20 % of samples, 4 seeds) | 95/96 correct |
| Derived NON (rotated lines / arcs from held-out samples) | 82-87 % |
| Keras vs exported .nnb | 6e-8 |
| official NNabla C Runtime vs numpy reference (16 golden inputs) | 0 diff, 16/16 |
| native C engine (host) | max 3.6e-7, 16/16 |
| native C engine (target self-test) | max 1.19e-7, 16/16, PASS |
| target inference time | 0.5 .. 12.1 ms (unchanged, 238,160 MACs) |
| user check on device | "almost correct" for circle / line / eight / still / vertical line |

Limitations: 119 samples from one person; accuracy for other people and
drawing styles is not measured.

## 5. How to reproduce

```
scripts/host_test.sh                                 # PC tests (+ NNABLART=path for the official runtime)
python tools/convert_tflite.py --report docs/reports/tflite_eval.json   # needs tensorflow
scripts/build.sh && scripts/flash.sh
python tools/benchmark.py --port /dev/cu.usbmodem1101  # on target, method A
scripts/build.sh nnablart && scripts/flash.sh nnablart # method C, then send 't' / 'd'
```
Method B on target (not done): add tensorflow/tflite-micro as a west project
with a Zephyr CMake wrapper (not in the v4.4.2 manifest), enable C++, embed
`models/converted/wand_model.tflite`, register the 5 operators with
`MicroMutableOpResolver<5>`, size the arena with `RecordingMicroInterpreter`.
