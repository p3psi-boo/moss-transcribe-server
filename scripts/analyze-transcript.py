#!/usr/bin/env python3
"""Structural diagnostics and optional subtitle-proxy WER, never a quality certificate."""
import argparse
import html
import json
import re
from pathlib import Path

SEGMENT = re.compile(r"\[(\d+(?:\.\d+)?)\]\[(S\d+)\](.*?)\[(\d+(?:\.\d+)?)\]", re.S)
CUE = re.compile(r"(\d\d:\d\d:\d\d\.\d+)\s+-->\s+(\d\d:\d\d:\d\d\.\d+)[^\n]*\n(.*?)(?=\n\s*\n|\Z)", re.S)


def words(text):
    return re.findall(r"\w+(?:['’]\w+)*", html.unescape(text).lower())


def seconds(value):
    h, m, s = value.split(":")
    return 3600 * int(h) + 60 * int(m) + float(s)


def edit_distance(a, b):
    # Exact Levenshtein distance; O(min(N,M)) memory. Intended for English words.
    if len(a) < len(b):
        a, b = b, a
    previous = list(range(len(b) + 1))
    for i, x in enumerate(a, 1):
        current = [i]
        for j, y in enumerate(b, 1):
            current.append(min(current[-1] + 1, previous[j] + 1, previous[j - 1] + (x != y)))
        previous = current
    return previous[-1]


def analyze(text, duration):
    matches = list(SEGMENT.finditer(text))
    segments = [(float(m[1]), m[2], m[3].strip(), float(m[4])) for m in matches]
    end = max((s[3] for s in segments), default=0)
    result = {
        "segments": len(segments),
        "speaker_labels": sorted({s[1] for s in segments}),
        "speaker_switches": sum(a[1] != b[1] for a, b in zip(segments, segments[1:])),
        "first_start_seconds": segments[0][0] if segments else None,
        "last_end_seconds": end,
        "tail_gap_seconds": max(0, duration - end),
        "invalid_intervals": sum(s[0] > s[3] or s[3] > duration + 0.5 for s in segments),
        "start_time_regressions": sum(b[0] + 0.05 < a[0] for a, b in zip(segments, segments[1:])),
        "adjacent_identical_texts": sum(words(a[2]) == words(b[2]) for a, b in zip(segments, segments[1:])),
        "unparsed_nonwhitespace_characters": len(re.sub(r"\s", "", SEGMENT.sub("", text))),
        "note": "Labels and timing structure only. Tail gaps can be silence; repeated text can be genuine. No DER/CER or human-verified accuracy conclusion."
    }
    return result, " ".join(s[2] for s in segments)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("transcript", type=Path)
    p.add_argument("--duration", required=True, type=float)
    p.add_argument("--vtt", type=Path)
    p.add_argument("--source-offset", type=float, default=0)
    p.add_argument("--out", required=True, type=Path)
    args = p.parse_args()
    if args.duration <= 0 or args.source_offset < 0:
        p.error("duration must be positive; source offset must be nonnegative")
    result, hypothesis = analyze(args.transcript.read_text(), args.duration)
    if args.vtt:
        selected = []
        for start, end, text in CUE.findall(args.vtt.read_text()):
            if seconds(end) > args.source_offset and seconds(start) < args.source_offset + args.duration:
                selected.append(re.sub(r"<[^>]+>", "", text))
        ref, hyp = words(" ".join(selected)), words(hypothesis)
        distance = edit_distance(ref, hyp)
        result["subtitle_proxy"] = {
            "kind": "platform_subtitles_not_verified_ground_truth",
            "reference_words": len(ref), "hypothesis_words": len(hyp),
            "word_edit_distance": distance, "wer": distance / len(ref) if ref else None,
            "normalization": "lowercase Unicode words, preserve intra-word apostrophes; ignore punctuation and speaker labels",
            "boundary": "Include intersecting cues; boundary words may extend outside excerpt. Rolling/repeated cues are not deduplicated."
        }
    args.out.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n")
    print(json.dumps(result, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
