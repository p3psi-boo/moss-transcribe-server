#!/usr/bin/env bash
# HOST=root@your-host scripts/incus-lab.sh create|sync|bootstrap|build|fetch|test|service
set -euo pipefail
: "${HOST:?Set HOST to the SSH destination}"
INSTANCE=${INSTANCE:-moss-longform}
GPU_PROFILE=${GPU_PROFILE:-gpu1}
[[ "$INSTANCE" =~ ^[a-z][a-z0-9-]*$ ]]
[[ "$GPU_PROFILE" =~ ^gpu[01]$ ]]
cd "$(dirname "$0")/.."
remote() {
  local command
  printf -v command '%q ' "$@"
  ssh -o BatchMode=yes "$HOST" "$command"
}
exec_in() { remote incus exec "$INSTANCE" -- "$@"; }
case "${1:-}" in
  create)
    remote incus launch images:ubuntu/24.04 "$INSTANCE" -p default -p "$GPU_PROFILE" \
      -c limits.memory=5GiB -c limits.cpu=6 -c user.moss-longform.managed=true
    ;;
  sync)
    [[ "$(remote incus config get "$INSTANCE" user.moss-longform.managed)" == true ]]
    exec_in mkdir -p /opt/moss-longform
    tar --exclude=.git --exclude=build --exclude='./build-*' --exclude=models \
      --exclude=artifacts --exclude=data --exclude=.venv --exclude=__pycache__ \
      --exclude=./releases --exclude=./current --exclude=./previous -czf - . |
      remote incus exec "$INSTANCE" -- tar -xzf - -C /opt/moss-longform
    ;;
  bootstrap) exec_in bash /opt/moss-longform/scripts/bootstrap-ubuntu.sh ;;
  build) exec_in bash /opt/moss-longform/scripts/build-pascal.sh ;;
  fetch) exec_in python3 /opt/moss-longform/scripts/fetch-smoke-model.py ;;
  service)
    [[ "$(remote incus config get "$INSTANCE" user.moss-longform.managed)" == true ]]
    exec_in bash /opt/moss-longform/scripts/install-service.sh
    remote incus config set "$INSTANCE" boot.autostart=true
    ;;
  test)
    exec_in env MTD_TEST_GGUF=/opt/moss-longform/models/moss-transcribe-f16.gguf \
      MTD_DEVICE=cuda MTD_THREADS=2 ctest --test-dir /opt/moss-longform/build-pascal \
      -R 'test_attention|test_decoder_chunking' --output-on-failure
    ;;
  *) echo 'usage: incus-lab.sh create|sync|bootstrap|build|fetch|test|service' >&2; exit 2 ;;
esac
