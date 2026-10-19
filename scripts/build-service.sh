#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -S service/native -B build-service -DCMAKE_BUILD_TYPE=Release
cmake --build build-service --parallel 2
