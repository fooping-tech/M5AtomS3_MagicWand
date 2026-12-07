# Memory report

All numbers are from builds made on 2026-12-08 (Zephyr v4.4.2, SDK 1.0.1,
`m5stack_atoms3/esp32s3/procpu`). Run-time numbers are from the device
(`d` command) and the 20-minute soak (`docs/soak_result.json`).
Full reports: `docs/reports/ram_report.txt`, `docs/reports/rom_report.txt`
(`west build -d build/fw -t ram_report` / `rom_report`).

## 1. Firmware variants (linker summary)

| Variant | Command | FLASH (image) | iram0_0_seg | dram0_0_seg |
|---|---|---|---|---|
| default (method A, no BLE), 2-class public model | `scripts/build.sh` | 164,068 B | 47,612 B | 94,176 B |
| default, 4-class retrained model + shake reset + collect mode (current) | `scripts/build.sh` | 166,324 B | - | 94,280 B |
| dense conv (reference) | `scripts/build.sh dense` | 164,068 B | 47,612 B | 94,176 B |
| BLE GATT | `scripts/build.sh ble` | 382,580 B | 65,424 B | 164,512 B |
| method C (NNabla C Runtime) | `scripts/build.sh nnablart` | 231,220 B | 47,628 B | 139,304 B |

Available: FLASH 8 MiB (no PSRAM, PSRAM not configured), iram0 415,492 B,
dram0 399,108 B. The dense variant differs in code but its image size is
identical after alignment.

`dram0_0_seg` includes `.dram0.dummy` (31,232 B), the D-bus alias of the
IRAM area, which is not usable data RAM. Static data RAM of the default build:

| Section | Bytes |
|---|---|
| .dram0.data | 7,820 |
| .dram0.bss | 30,816 |
| .dram0.noinit (thread stacks, heap) | 22,932 |
| kernel object areas, log, ISR table | ~1,400 |
| **total** | **~62,900** |

## 2. Application RAM (default build, from `nm`)

| Object | Bytes | Note |
|---|---|---|
| IMU log ring (`ring`) | 10,240 | 256 x 40 B, `CONFIG_APP_DATALOG_RECORDS` (set 0..N to trade RAM for log length) |
| LCD strip buffer | 4,096 | one stripe, no frame buffer |
| CNN scratch (inference thread) | 2,608 | conv 400 floats + features 250 + logits |
| CNN scratch (self-test) | 2,608 | separate so `t` can run while inference runs |
| shared state `app` (canvas 784 B + result + stats) | 900 | under `k_mutex` |
| canvas / image snapshots (infer, display, event, selftest) | 6 x 784..796 | copies taken under the lock, used outside it |
| SPI driver data, misc. | < 1 KB | |
| thread stacks (app) | 10,240 | sensor 2048, canvas 1024, infer 2048, display 2048, event 3072 |
| main stack | 4,096 | |
| system heap | 4,180 | 60 B allocated (system); application does not allocate |

The trajectory itself is **784 B** (28 x 28 `uint8_t`), as required.
The 240x240 `int` canvas of the original (230,400 B per reset, leaked) is gone.

Flash (rodata) of the application: CNN weights 3,960 B + biases, golden
self-test vectors 1,856 B images + expected outputs. The CFB font table
contributes ~13.8 KB of unused larger fonts (`cfb_font_1524`, `cfb_font_2032`);
they could be removed with a custom font table if flash ever matters (8 MiB is
available, so this was not done).

## 3. Stack usage (measured on device, `d` command)

| Thread | Size | Max used | Margin |
|---|---|---|---|
| sensor | 2,048 | 1,088 | 47 % |
| canvas | 1,024 | 400 | 61 % |
| infer | 2,048 | 448 | 78 % |
| display | 2,048 | 896 | 56 % |
| event | 3,072 | 832 | 73 % |

Measured with `CONFIG_INIT_STACKS` + `k_thread_stack_space_get()` after the
self-test, the benchmark (`b`), a data dump (`s`) and the soak run. The event
stack is larger because it runs the self-test, the benchmark and the dump
formatting. Sizes are kept with >= ~50 % margin; they can be reduced through
`CONFIG_APP_*_STACK_SIZE` once more code paths (BLE notify, error paths) have
been measured on hardware.

## 4. Heap / leaks

* Application: no `k_malloc`/`malloc` in the default build (static only).
* System heap allocated bytes (`sys_heap_runtime_stats_get`): **60 B in all
  20 samples of the 20-min soak** (max_allocated 72 B), i.e. no growth
  (`soak_result.json`: imu_errors 0, pose_drops 0, sensor_overruns 0).
* Method C needs 24,072 B heap for the NNabla runtime
  (`HEAP_MEM_POOL_SIZE=49152` in `overlay-nnablart.conf`).

## 5. Targets vs measured

| Target | Measured |
|---|---|
| no PSRAM | none used/configured |
| trajectory buffer 784 B | 784 B |
| static allocation | yes; heap 60 B (system) constant |
| no leaks | no growth over 20 min |
