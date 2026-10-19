#!/usr/bin/env bash
# Ubuntu convenience path: CUDA Debian archives are exact-version/hash locked.
# For a fully locked compiler/system-library closure, use flake.nix instead.
# Never installs a GPU kernel driver.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
cd "$(dirname "$0")/.."
. /etc/os-release
[[ "$ID:$VERSION_ID" == ubuntu:24.04 ]]
apt-get update
apt-get install -y --no-install-recommends build-essential cmake ninja-build git \
  curl ca-certificates python3 ffmpeg time libsqlite3-dev libssl-dev jq
# No mutable NVIDIA apt repository or unverified keyring installer is needed:
# download each NVIDIA archive by its locked URL and verify size and SHA-256.
manifest=$(mktemp)
trap 'rm -f "$manifest"' EXIT
python3 scripts/cuda-toolchain.py fetch > "$manifest"
mapfile -t debs < "$manifest"
(( ${#debs[@]} > 0 ))
apt-get install -y --no-install-recommends "${debs[@]}"
python3 scripts/cuda-toolchain.py verify-installed
mkdir -p artifacts
dpkg-query -W > artifacts/packages.tsv
/usr/local/cuda-12.6/bin/nvcc --version
nvidia-smi
