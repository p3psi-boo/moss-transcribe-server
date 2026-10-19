#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ -n "${CUDACXX:-}" ]]; then
  # nix develop .#cuda exports the compiler from the pinned CUDA closure.
  expected=$(python3 -c 'import json; print(json.load(open("build-dependencies.lock.json"))["cuda_nvcc"])')
  "$CUDACXX" --version | grep -F "V$expected" >/dev/null
else
  # Reject silently updated Debian toolkit components before compiling.
  python3 scripts/cuda-toolchain.py verify-installed
  CUDACXX=/usr/local/cuda-12.6/bin/nvcc
fi
export PATH="$(dirname "$CUDACXX"):$PATH"
cmake -S . -B build-pascal -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CUDA_COMPILER="$CUDACXX" \
  -DCMAKE_CUDA_ARCHITECTURES=61 \
  -DMT_GGML_CUDA=ON -DMT_BUILD_TESTS=ON \
  -DGGML_CUDA_FORCE_MMQ=ON -DGGML_NATIVE=OFF
cmake --build build-pascal --parallel "${BUILD_JOBS:-2}"
MTD_DEVICE=cuda ctest --test-dir build-pascal -LE model --output-on-failure
