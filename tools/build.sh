#!/bin/bash
# Builds the speech engines (first time about 10 minutes) and t4lk.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p third_party build
fetch() { # folder, tag, address
  [ -d "third_party/$1" ] || git -c advice.detachedHead=false clone -q --depth 1 --recurse-submodules --shallow-submodules -b "$2" "$3" "third_party/$1"
}
fetch parakeet.cpp v0.6.1 https://github.com/mudler/parakeet.cpp
fetch whisper.cpp v1.9.6 https://github.com/ggml-org/whisper.cpp
grep -q T4LK_LOOKAHEAD third_party/parakeet.cpp/src/model_loader.cpp || git -C third_party/parakeet.cpp apply ../../patches/parakeet-lookahead.patch
# The driver library is named because an old one in nvidia/current would be found first.
common=(-DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=gcc-12 -DCMAKE_CXX_COMPILER=g++-12 -DCMAKE_CUDA_HOST_COMPILER=g++-12
        -DCMAKE_CUDA_ARCHITECTURES=75 -DGGML_NATIVE=ON -DCUDA_cuda_driver_LIBRARY=/usr/lib/x86_64-linux-gnu/libcuda.so -DCMAKE_POSITION_INDEPENDENT_CODE=ON)
cmake -S third_party/parakeet.cpp -B build/parakeet "${common[@]}" -DPARAKEET_SHARED=ON -DPARAKEET_GGML_CUDA=ON \
  -DPARAKEET_BUILD_SERVER=OFF -DPARAKEET_WITH_CED=OFF -DPARAKEET_WITH_VOICEDETECT=OFF >/dev/null
cmake --build build/parakeet -j"$(($(nproc) - 4))"
cmake -S third_party/whisper.cpp -B build/whisper "${common[@]}" -DGGML_CUDA=ON -DWHISPER_BUILD_TESTS=OFF -DWHISPER_BUILD_SERVER=OFF >/dev/null
cmake --build build/whisper -j"$(($(nproc) - 4))" --target whisper-cli
cmake -S . -B build/app -DCMAKE_CXX_COMPILER=g++-12 >/dev/null
cmake --build build/app -j8
