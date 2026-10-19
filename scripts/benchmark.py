#!/usr/bin/env python3
"""Single-request benchmark. Token-limit truncation is never successful throughput."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import time
import wave


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("audio", type=Path)
    parser.add_argument("--model", type=Path, default=Path("models/moss-transcribe-q8_0.gguf"))
    parser.add_argument("--binary", type=Path, default=Path("build-pascal/moss-transcribe"))
    parser.add_argument("--kv-type", choices=["f32", "f16", "q8_0"], default="f16")
    parser.add_argument("--attention", choices=["eager", "tiled"], default="tiled")
    parser.add_argument("--prefill-chunk", type=int, default=512)
    parser.add_argument("--max-new", type=int, default=4096)
    parser.add_argument("--timeout", type=int, default=3600)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=False)
    with wave.open(str(args.audio)) as audio:
        duration = audio.getnframes() / audio.getframerate()
    command = [str(args.binary.resolve()), "transcribe", str(args.model.resolve()),
               str(args.audio.resolve()), "--kv-type", args.kv_type,
               "--attention", args.attention, "--prefill-chunk", str(args.prefill_chunk),
               "--max-new", str(args.max_new)]
    resource_format = 'MTD_RESOURCE {"max_rss_kib":%M,"wall_seconds":%e}'
    monitor = None
    with (args.out / "gpu.csv").open("w") as gpu, \
         (args.out / "transcript.txt").open("w") as stdout, \
         (args.out / "stderr.log").open("w") as stderr:
        try:
            monitor = subprocess.Popen([
                "nvidia-smi", "--query-gpu=timestamp,uuid,memory.used,utilization.gpu,power.draw",
                "--format=csv,noheader,nounits", "--loop-ms=500"], stdout=gpu, stderr=subprocess.DEVNULL)
        except FileNotFoundError:
            pass
        started = time.monotonic()
        proc = subprocess.Popen(["/usr/bin/time", "-f", resource_format, *command],
                                stdout=stdout, stderr=stderr, start_new_session=True)
        timed_out = False
        try:
            code = proc.wait(timeout=args.timeout)
        except subprocess.TimeoutExpired:
            import os
            import signal
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
            timed_out, code = True, 124
        finally:
            wall = time.monotonic() - started
            if monitor:
                monitor.terminate()
                monitor.wait()
    result = {"command": command, "audio_seconds": duration, "wall_seconds": wall,
              "exit_code": code, "timeout": timed_out, "complete": False,
              "note": "Single cold process; wall includes model loading. No accuracy claim."}
    for line in (args.out / "stderr.log").read_text().splitlines():
        for prefix, key in [("MTD_METRICS ", "engine"), ("MTD_RESOURCE ", "resources"),
                            ("MTD_GENERATION ", "generation")]:
            if line.startswith(prefix):
                result[key] = json.loads(line[len(prefix):])
    result["complete"] = code == 0 and result.get("engine", {}).get("complete", False)
    result["successful_audio_s_per_wall_s"] = duration / wall if result["complete"] else 0.0
    samples = []
    for line in (args.out / "gpu.csv").read_text().splitlines():
        try:
            samples.append(float(line.split(",")[2]))
        except (ValueError, IndexError):
            pass
    result["sampled_peak_gpu_mib"] = max(samples) if samples else None
    for name, path in [("binary", args.binary), ("audio", args.audio), ("model", args.model)]:
        with path.open("rb") as f:
            result[name + "_sha256"] = hashlib.file_digest(f, "sha256").hexdigest()
    (args.out / "result.json").write_text(json.dumps(result, indent=2) + "\n")
    print(json.dumps(result, indent=2))
    return 0 if result["complete"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
