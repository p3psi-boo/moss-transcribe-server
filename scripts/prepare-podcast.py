#!/usr/bin/env python3
"""Acquire a public podcast's audio and prepare an auditable contiguous test excerpt."""
import argparse
import hashlib
import json
import shlex
import subprocess
import wave
from datetime import datetime, timezone
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def sha256(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def main():
    corpus = json.loads((ROOT / "corpus/podcasts.json").read_text())
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("name", choices=corpus)
    p.add_argument("--yt-dlp", default="yt-dlp", help="Executable or quoted command, e.g. 'python3 artifacts/tools/yt-dlp'")
    p.add_argument("--ffmpeg", default="ffmpeg")
    p.add_argument("--skip-download", action="store_true", help="Use already acquired source audio and info.json")
    args = p.parse_args()
    item = corpus[args.name]
    out = ROOT / "data/podcasts" / args.name
    out.mkdir(parents=True, exist_ok=True)
    download = [*shlex.split(args.yt_dlp), "--ignore-config", "--no-playlist", "--no-progress",
                "--socket-timeout", "20", "--retries", "3", "--max-filesize", "512M",
                "-f", "bestaudio", "--write-info-json", "-o", str(out / "source.%(ext)s"), item["url"]]
    if not args.skip_download:
        with (out / "download.log").open("w") as log:
            subprocess.run(download, stdout=log, stderr=subprocess.STDOUT, check=True)
    info = json.loads((out / "source.info.json").read_text())
    sources = [f for f in out.glob("source.*") if f.suffix in {".m4a", ".webm", ".opus", ".mp3", ".ogg", ".mp4"}]
    if len(sources) != 1:
        raise ValueError(f"Expected exactly one source audio, found {len(sources)}")
    source = sources[0]
    start, duration = item["start_seconds"], item["duration_seconds"]
    if float(info["duration"]) + 1 < start + duration:
        raise ValueError("Source is shorter than the declared contiguous excerpt")
    audio = out / "audio.wav"
    if audio.exists():
        raise FileExistsError(f"Output already exists: {audio}")
    command = [args.ffmpeg, "-hide_banner", "-loglevel", "error", "-nostdin", "-n",
               "-ss", str(start), "-i", str(source), "-t", str(duration), "-map", "0:a:0",
               "-ac", "1", "-ar", "16000", "-c:a", "pcm_s16le", str(audio)]
    subprocess.run(command, check=True)
    with wave.open(str(audio)) as w:
        actual = w.getnframes() / w.getframerate()
        if w.getnchannels() != 1 or w.getframerate() != 16000 or w.getsampwidth() != 2:
            raise ValueError("Unexpected output audio format")
        if abs(actual - duration) > 1:
            raise ValueError("Unexpected output duration")
    manifest = dict(item, downloaded_video_id=info.get("id"), uploader=info.get("uploader"),
                    source_duration_seconds=info.get("duration"), format_id=info.get("format_id"),
                    actual_duration_seconds=actual, prepared_at=datetime.now(timezone.utc).isoformat(),
                    source_sha256=sha256(source), audio_sha256=sha256(audio),
                    preparation_command=command, download_command=download if not args.skip_download else None,
                    yt_dlp_version=subprocess.check_output([*shlex.split(args.yt_dlp), "--version"], text=True).strip(),
                    ffmpeg_version=subprocess.check_output([args.ffmpeg, "-version"], text=True).splitlines()[0],
                    note="Contiguous excerpt; no VAD, silence removal, ad skipping or time compression. Timestamps are excerpt-relative.")
    (out / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")
    print(audio)


if __name__ == "__main__":
    main()
