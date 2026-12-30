cmake_minimum_required(VERSION 3.25)
project(t4lk CXX)

# tools/build.sh builds the two speech engines first.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
add_compile_options(-Wall -Wextra)

find_package(PkgConfig REQUIRED)
pkg_check_modules(UI REQUIRED IMPORTED_TARGET gtk+-3.0 gio-unix-2.0 x11 xi xtst libpulse)
find_library(XAPP NAMES libxapp.so.1 REQUIRED)

set(EXT ${CMAKE_SOURCE_DIR}/third_party)
set(BUILT ${CMAKE_SOURCE_DIR}/build)

add_library(t4lk-parakeet SHARED src/engine_parakeet.cpp)
target_include_directories(t4lk-parakeet PRIVATE ${EXT}/parakeet.cpp/include)
target_link_libraries(t4lk-parakeet PRIVATE ${BUILT}/parakeet/libparakeet.so)

add_library(t4lk-whisper SHARED src/engine_whisper.cpp)
target_include_directories(t4lk-whisper PRIVATE ${EXT}/whisper.cpp/include ${EXT}/whisper.cpp/ggml/include)
target_link_libraries(t4lk-whisper PRIVATE ${CMAKE_SOURCE_DIR}/build/whisper/bin/libwhisper.so)

add_executable(t4lk src/main.cpp src/config.cpp src/control.cpp src/engine.cpp src/headset.cpp src/lockdown.cpp src/microphone.cpp
                    src/worker.cpp src/x11_input.cpp)
target_compile_definitions(t4lk PRIVATE T4LK_LIB_DIR="${CMAKE_BINARY_DIR}" T4LK_MODEL_DIR="${CMAKE_SOURCE_DIR}/models"
                                        T4LK_ICON_DIR="${CMAKE_SOURCE_DIR}/data/icons")
target_link_libraries(t4lk PRIVATE PkgConfig::UI ${XAPP} dl pthread)

add_executable(t4lk-bench bench/bench.cpp src/engine.cpp src/lockdown.cpp)
target_link_libraries(t4lk-bench PRIVATE dl pthread)

add_executable(hold_key EXCLUDE_FROM_ALL tests/hold_key.cpp src/x11_input.cpp)
target_link_libraries(hold_key PRIVATE PkgConfig::UI)
add_executable(dictate EXCLUDE_FROM_ALL tests/dictate.cpp)
target_link_libraries(dictate PRIVATE PkgConfig::UI)
add_executable(spelling_test EXCLUDE_FROM_ALL tests/spelling_test.cpp)
add_executable(lock_test EXCLUDE_FROM_ALL tests/lock_test.cpp src/lockdown.cpp)

add_executable(t4lk-mcp mcp/main.cpp src/control.cpp)
target_compile_definitions(t4lk-mcp PRIVATE T4LK_APP="${CMAKE_BINARY_DIR}/t4lk"
    T4LK_NOTES="${CMAKE_SOURCE_DIR}/mcp/NOTES.md")
