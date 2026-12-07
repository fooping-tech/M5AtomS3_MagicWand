# Host (PC) tests for the hardware independent modules.
#   cmake -S tests/host -B build/host -G Ninja && cmake --build build/host && ctest --test-dir build/host
cmake_minimum_required(VERSION 3.20)
project(wand_host_tests C)

set(CMAKE_C_STANDARD 11)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)
add_compile_options(-Wall -Wextra -Werror -O2)

add_library(wandcore STATIC
  ${ROOT}/src/inference/wand_cnn.c
  ${ROOT}/models/converted/wand_model_data.c
  ${ROOT}/src/canvas/wand_canvas.c
  ${ROOT}/src/ahrs/madgwick.c
)
target_include_directories(wandcore PUBLIC
  ${ROOT}/src/inference ${ROOT}/models/converted ${ROOT}/src/canvas ${ROOT}/src/ahrs)
find_library(M_LIB m)
if(M_LIB)
  target_link_libraries(wandcore PUBLIC ${M_LIB})
endif()

add_executable(native_infer native_infer.c)
target_link_libraries(native_infer wandcore)

add_executable(test_golden test_golden.c ${ROOT}/tests/golden/wand_golden_data.c)
target_include_directories(test_golden PRIVATE ${ROOT}/tests/golden)
target_link_libraries(test_golden wandcore)

add_executable(bench_host bench_host.c ${ROOT}/tests/golden/wand_golden_data.c)
target_include_directories(bench_host PRIVATE ${ROOT}/tests/golden)
target_link_libraries(bench_host wandcore)

enable_testing()
add_test(NAME golden COMMAND test_golden)

add_executable(test_button test_button.c ${ROOT}/src/event/button.c)
target_include_directories(test_button PRIVATE ${ROOT}/src/event)
add_test(NAME button COMMAND test_button)

add_executable(test_shake test_shake.c ${ROOT}/src/imu/shake.c)
target_include_directories(test_shake PRIVATE ${ROOT}/src/imu)
target_link_libraries(test_shake PRIVATE m)
add_test(NAME shake COMMAND test_shake)
