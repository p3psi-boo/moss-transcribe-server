#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH=/usr/local/cuda-12.6/bin:$PATH
cmake -S . -B build-pascal -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CUDA_COMPILER=/usr/local/cuda-12.6/bin/nvcc \
  -DCMAKE_CUDA_ARCHITECTURES=61 \
  -DMT_GGML_CUDA=ON -DMT_BUILD_TESTS=ON \
  -DGGML_CUDA_FORCE_MMQ=ON -DGGML_NATIVE=OFF
cmake --build build-pascal --parallel "${BUILD_JOBS:-2}"
MTD_DEVICE=cuda ctest --test-dir build-pascal -LE model --output-on-failure
