# SPDX-License-Identifier: MIT
cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(zephyr_magic_wand LANGUAGES C)

# Out-of-tree MPU6886 driver (binding in dts/bindings, Kconfig in ./Kconfig).
# Built as part of the app target so it depends on the generated headers.
target_sources_ifdef(CONFIG_MPU6886 app PRIVATE drivers/sensor/mpu6886/mpu6886.c)

target_include_directories(app PRIVATE
  src/app
  src/ahrs
  src/canvas
  src/inference
  src/event
  src/datalog
  models/converted
  tests/golden
)

target_sources(app PRIVATE
  src/main.c
  src/imu/sensor_thread.c
  src/imu/shake.c
  src/ahrs/madgwick.c
  src/canvas/wand_canvas.c
  src/canvas/canvas_thread.c
  src/inference/inference_thread.c
  src/inference/cnn_selftest.c
  models/converted/wand_model_data.c
  tests/golden/wand_golden_data.c
  src/display/display_thread.c
  src/event/button.c
  src/event/event_thread.c
  src/datalog/datalog.c
)

target_sources_ifdef(CONFIG_APP_BLE app PRIVATE src/communication/ble_wand.c)

target_compile_definitions(app PRIVATE
  WAND_CNN_SKIP_ZERO=$<IF:$<BOOL:${CONFIG_APP_CNN_SKIP_ZERO}>,1,0>)

# The CNN inner loops spill registers at -Os on Xtensa; optimise this file for speed.
set_source_files_properties(src/inference/wand_cnn.c PROPERTIES COMPILE_OPTIONS "-O2")

# ---- inference backend ----
if(CONFIG_APP_INFER_BACKEND_NNABLART)
  # Method C (evaluation): official NNabla C Runtime executing models/trained/model.nnb
  set(NNABLART_DIR ${ZEPHYR_BASE}/../modules/lib/nnabla-c-runtime)
  if(NOT EXISTS ${NNABLART_DIR}/src/runtime/runtime.c)
    message(FATAL_ERROR "nnabla-c-runtime not found at ${NNABLART_DIR} (west update)")
  endif()
  set(NNRT_SRC
    src/runtime/runtime.c src/runtime/runtime_internal.c src/runtime/function_context.c
    src/functions/utilities/accessor.c src/functions/utilities/fixedpoint.c
    src/functions/utilities/list.c src/functions/utilities/shape.c
    src/functions/implements/neural_network/pooling.c
    src/functions/implements/neural_network/max_pooling.c
    src/functions/implements/neural_network/affine/affine.c
    src/functions/implements/neural_network/affine/affine_fixed8.c
    src/functions/implements/neural_network/affine/affine_fixed16.c
    src/functions/implements/neural_network/affine/affine_generic.c
    src/functions/implements/neural_network/convolution/convolution.c
    src/functions/implements/neural_network/convolution/convolution_generic.c
    src/functions/implements/neural_network/convolution/convolution_float.c
    src/functions/implements/neural_network/convolution/convolution_int8.c
    src/functions/implements/neural_network/convolution/convolution_int16.c
    src/functions/implements/neural_network/convolution/convolution_common.c
    src/functions/implements/activation/relu.c
    src/functions/implements/activation/softmax.c
  )
  list(TRANSFORM NNRT_SRC PREPEND ${NNABLART_DIR}/)
  # Compiled into the app target; third-party warnings silenced.
  target_sources(app PRIVATE ${NNRT_SRC})
  # Zephyr's CONFIG_LOG (logging subsystem) collides with nnabla's CONFIG_LOG
  # (the Log function); it is the only overlapping macro name, so undefine it.
  set_source_files_properties(${NNRT_SRC} PROPERTIES COMPILE_OPTIONS "-w;-include;${CMAKE_CURRENT_SOURCE_DIR}/src/inference/nnablart_cfg/nnablart_undef.h")
  # reduced config.h first, so only the five functions above are referenced
  target_include_directories(app PRIVATE src/inference/nnablart_cfg ${NNABLART_DIR}/include)
  target_sources(app PRIVATE src/inference/nnablart_backend.c)
  generate_inc_file_for_target(app ${CMAKE_CURRENT_SOURCE_DIR}/models/trained/model.nnb
    ${ZEPHYR_BINARY_DIR}/include/generated/model_nnb.inc)
else()
  # Method A (default): native engine
  target_sources(app PRIVATE src/inference/wand_cnn.c)
endif()
