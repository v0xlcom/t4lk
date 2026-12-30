#!/bin/bash
# The only part of t4lk that uses the internet. Downloads the speech models once and checks them.
set -euo pipefail
cd "$(dirname "$0")/../models"
hub=https://huggingface.co
[ -f nemotron-3.5-asr-streaming-0.6b-f16.gguf ] || curl -fL -C - -O $hub/mudler/parakeet-cpp-gguf/resolve/main/nemotron-3.5-asr-streaming-0.6b-f16.gguf
[ -f tdt-0.6b-v3-f16.gguf ] || curl -fL -C - -O $hub/mudler/parakeet-cpp-gguf/resolve/main/tdt-0.6b-v3-f16.gguf
[ -f ggml-large-v3-turbo.bin ] || curl -fL -C - -O $hub/ggerganov/whisper.cpp/resolve/main/ggml-large-v3-turbo.bin
sha256sum -c --ignore-missing SHA256SUMS
