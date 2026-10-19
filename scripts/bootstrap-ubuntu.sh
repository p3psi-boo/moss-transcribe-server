#!/usr/bin/env bash
# Run inside an Ubuntu 24.04 Incus GPU container; never installs a GPU driver.
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
. /etc/os-release
[[ "$ID:$VERSION_ID" == ubuntu:24.04 ]]
apt-get update
apt-get install -y --no-install-recommends build-essential cmake ninja-build git \
  curl ca-certificates python3 ffmpeg time libsqlite3-dev libssl-dev jq
keyring=$(mktemp --suffix=.deb)
trap 'rm -f "$keyring"' EXIT
curl --fail --location --retry 3 \
  https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/cuda-keyring_1.1-1_all.deb \
  -o "$keyring"
dpkg -i "$keyring"
apt-get update
apt-get install -y --no-install-recommends cuda-nvcc-12-6 cuda-cudart-dev-12-6 \
  cuda-driver-dev-12-6 libcublas-dev-12-6 cuda-cccl-12-6 cuda-cuobjdump-12-6 cuda-nvdisasm-12-6
mkdir -p /opt/moss-longform/artifacts
dpkg-query -W > /opt/moss-longform/artifacts/packages.tsv
/usr/local/cuda-12.6/bin/nvcc --version
nvidia-smi
