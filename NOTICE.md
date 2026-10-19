# Attribution and dependency notices

## Project lineage

`moss-transcribe-server` is an independent downstream of
[localai-org/moss-transcribe.cpp](https://github.com/localai-org/moss-transcribe.cpp),
originally checked out at `190a569c13b4b247450f2fb3b2a431244e84833e`.
The upstream implementation and LocalAI contributors are credited for the base
C++ inference port. This project adds long-context execution work and native
HTTP, durable queue, worker, administration and deployment components.

The model originates from
[OpenMOSS/MOSS-Transcribe-Diarize](https://github.com/OpenMOSS/MOSS-Transcribe-Diarize).
This repository is not affiliated with or endorsed as an official OpenMOSS service.

The upstream MIT `LICENSE` is retained verbatim, including its original copyright
line. No upstream copyright is reassigned or replaced by this project.

## Dependencies

| Dependency | Source / provenance | License location |
|---|---|---|
| ggml | Pinned submodule in `third_party/ggml`; revision in `models.lock.json` | `third_party/ggml/LICENSE` |
| cpp-httplib | Vendored exact commit and SHA-256 in `third_party/http/sources.json` | `third_party/http/httplib.LICENSE` |
| nlohmann/json | Vendored exact commit and SHA-256 in `third_party/http/sources.json` | `third_party/http/json.LICENSE` |
| dr_wav | Upstream vendored header, version and origin inside header | License statements in `third_party/dr_wav.h` |
| OpenSSL libcrypto | Linked system library; distribution supplies version | https://www.openssl.org/source/license.html |
| SQLite | Linked system library; distribution supplies version | https://www.sqlite.org/copyright.html |

Optional inference backends and development dependencies retain their own notices.
Binary distributions should include the notices appropriate to the libraries they bundle.

## Models and audio

`models.lock.json` records model sources, revisions and checksums, not permission
to relicense model weights. Weights are fetched separately; consult their model
cards and licenses at the pinned revisions. The pinned original model card declares
Apache-2.0; that is separate from this repository's MIT code license.

`corpus/podcasts.json` contains source links and excerpt definitions only. Downloaded
podcasts, subtitles, transcripts and metadata are excluded from Git. They are not
redistributed under the code license.

The small WAV fixtures and benchmark graphics/video under `tests/fixtures`,
`assets` and `benchmarks/media` were inherited from the public upstream tree.
The inherited upstream development plan identifies the short fixture as the
`whisper.cpp` JFK sample; the long fixture repeats that short sample four times.
Their presence is not a new recording, dataset release or endorsement by the
speakers. Upstream CPU/Blackwell benchmark material is historical and is not a
performance claim for this server or its Pascal configuration.
