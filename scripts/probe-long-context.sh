#!/usr/bin/env bash
# Synthetic decoder capacity only: not end-to-end audio throughput or accuracy.
set -euo pipefail
cd "$(dirname "$0")/.."
if [[ $# != 4 ]]; then
  echo 'usage: probe-long-context.sh MODEL TOKENS f16|q8_0 OUTPUT_DIRECTORY' >&2
  exit 2
fi
model=$1 tokens=$2 kv=$3 out=$4
[[ "$tokens" =~ ^[1-9][0-9]*$ && "$kv" =~ ^(f16|q8_0)$ ]]
mkdir "$out"  # Preserve evidence from earlier runs: output must be new.
binary=build-pascal/tests/prefill_probe
printf '%q ' env MTD_DEVICE=cuda "$binary" "$model" "$tokens" "$kv" > "$out/command.txt"
printf '\n' >> "$out/command.txt"
sha256sum "$binary" "$model" > "$out/sha256.txt"
nvidia-smi --query-gpu=timestamp,uuid,memory.used,utilization.gpu,power.draw \
  --format=csv,noheader,nounits --loop-ms=1000 > "$out/gpu.csv" &
monitor=$!
cleanup() { kill "$monitor" 2>/dev/null || true; wait "$monitor" 2>/dev/null || true; }
trap cleanup EXIT
code=0
/usr/bin/time -f 'MTD_RESOURCE {"max_rss_kib":%M,"wall_seconds":%e}' \
  timeout --signal=TERM --kill-after=10s "${PROBE_TIMEOUT:-1800}s" \
  env MTD_DEVICE=cuda "$binary" "$model" "$tokens" "$kv" \
  > "$out/result.json" 2> "$out/stderr.log" || code=$?
printf '%s\n' "$code" > "$out/exit_code.txt"
cat "$out/result.json"
exit "$code"
