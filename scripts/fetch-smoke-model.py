#!/usr/bin/env python3
"""Fetch only the pinned smoke artifact, verifying length and SHA-256 before use."""
import hashlib
import json
from pathlib import Path
import subprocess
import argparse

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument("--parity", action="store_true", help="Fetch F16 weights for numerical control tests")
args = parser.parse_args()
spec = json.loads((root / "models.lock.json").read_text())["parity_model" if args.parity else "smoke_model"]
target = root / "models" / spec["filename"]
target.parent.mkdir(exist_ok=True)


def valid(path):
    if not path.exists() or path.stat().st_size != spec["bytes"]:
        return False
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest() == spec["sha256"]


if not valid(target):
    partial = target.with_suffix(".partial")
    url = f'https://huggingface.co/{spec["repo"]}/resolve/{spec["revision"]}/{spec["filename"]}'
    subprocess.run(["curl", "--fail", "--location", "--retry", "3", "--output", str(partial), url], check=True)
    if not valid(partial):
        raise SystemExit("download checksum/length mismatch; partial file retained for diagnosis")
    partial.replace(target)
print(target)
