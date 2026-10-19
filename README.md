# moss-transcribe-server

**A C++ server for MOSS transcription and speaker diarization, with a durable job queue and an asynchronous HTTP API.**

[简体中文](README.zh-CN.md) · [API](docs/native-api.md) · [Operations](docs/service-operations.md) · [Validation](docs/pascal-validation.md) · [Dependency locks](docs/dependency-locking.md)

Built on [localai-org/moss-transcribe.cpp](https://github.com/localai-org/moss-transcribe.cpp)
and [ggml](https://github.com/ggml-org/ggml), for the
[OpenMOSS MOSS-Transcribe-Diarize](https://github.com/OpenMOSS/MOSS-Transcribe-Diarize) model.
This is an independent downstream project, not an official OpenMOSS service.

## What it does

- Joint transcription, speaker labels and timestamps over a recording's global context.
- Native C++17 HTTP server, SQLite queue, worker and local administration CLI.
- Durable admission, content hashes, idempotent submission and bounded retries.
- Separate API and worker processes: restarting the API does not interrupt inference.
- One inference child per worker, with process locking and systemd supervision.
- Chunked decoder prefill, tiled attention and configurable KV memory budgets.
- A tested NVIDIA Pascal path: CUDA 12.6, `sm_61`, Q8 weights and F16 KV.

No Python, PyTorch, Redis or Celery is used by the serving runtime. Python 3.11+
remains a development tool for model downloads, benchmark scripts and test drivers.

## Architecture

```text
HTTP client
    |
    v
moss-service serve       <- moss-api.service
    |
    v
SQLite WAL + audio spool + committed results
    ^
    |
moss-service work        <- moss-worker.service
    |
    v
moss-transcribe child -> ggml -> one GPU
```

The API returns `202 Accepted` after the upload is validated and durably queued.
Clients poll for completion. HTTP uses blocking I/O with a bounded thread pool;
“asynchronous” describes the job API, not a non-blocking socket implementation.

The inference allocator is process-global. A worker executes **one inference at
a time**. Multiple GPUs need separate processes and state directories; automatic
multi-GPU scheduling, continuous batching and resident model serving are not implemented.

## Locked builds and development

```bash
nix build --no-update-lock-file .#moss-service
nix build --no-update-lock-file .#moss-transcribe-cpu
nix flake check --no-update-lock-file --print-build-logs
nix develop -c uv sync --locked --group convert
```

`flake.lock` pins the C++ toolchain/system-library closure; `uv.lock` pins optional
Python tooling and hashes. `cuda.lock.json` pins the Ubuntu CUDA archive set;
`nix build .#moss-transcribe-cuda` builds Pascal inference with locked Nix CUDA
components. See [dependency locking](docs/dependency-locking.md) for scope,
updates, CUDA checks and runtime-closure deployment.

## Manual Ubuntu build and test without a GPU or model

This is the portability/compatibility path; apt package versions follow the OS
repositories rather than the canonical Nix lock.

Linux is the supported service platform; Ubuntu 24.04 is the tested deployment environment.

```bash
# From a checkout of this repository:
git submodule update --init --recursive
sudo apt-get update
sudo apt-get install --no-install-recommends \
  build-essential cmake ninja-build libssl-dev libsqlite3-dev python3 curl jq

cmake -S service/native -B build-service \
  -DCMAKE_BUILD_TYPE=Release -DMOSS_SERVICE_TESTS=ON
cmake --build build-service --parallel 2
python3 tests/service/test_native.py
```

This builds the real API/queue/worker plus a small C++ fake inference executable.
The 18 integration tests run without downloading weights or accessing a GPU.
To test the model-independent inference components as well:

```bash
cmake -S . -B build-cpu -G Ninja \
  -DMT_BUILD_TESTS=ON -DGGML_NATIVE=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build-cpu --parallel 2
MTD_DEVICE=cpu ctest --test-dir build-cpu -LE model --output-on-failure
```

## Run real inference on NVIDIA Pascal

Use an existing, compatible NVIDIA host driver. The following build expects a
CUDA 12.6 toolkit and a GPU supporting `sm_61`:

```bash
scripts/build-pascal.sh
python3 scripts/fetch-smoke-model.py

MTD_DEVICE=cuda build-pascal/moss-transcribe transcribe \
  models/moss-transcribe-q8_0.gguf tests/fixtures/short.wav \
  --prefill-chunk 512 --kv-type f16 --attention tiled --max-new 2048
```

The fetch helper checks the pinned model revision, byte count and SHA-256 from
[`models.lock.json`](models.lock.json). Model weights are downloaded separately
and are not part of the code distribution. Conversion instructions are in
[docs/conversion.md](docs/conversion.md).

Pascal has no Tensor Cores; this project does not equate INT4 storage with native
INT4 acceleration. **Q8 weights and quantized KV are different choices.** F16 KV
is the default; Q8 KV remains experimental and has a failing numerical precision
gate. See [the execution design](docs/longform-design.md).

## Deploy the service

The supplied installer targets a dedicated Ubuntu/systemd environment, including
an Incus container exposing exactly one NVIDIA GPU. It retains these runtime
names for compatibility with existing installations:

| Resource | Default |
|---|---|
| Application and immutable releases | `/opt/moss-longform` |
| Queue, audio and results | `/var/lib/moss-longform` |
| API credentials | `/etc/moss-longform/api-token` |
| Units | `moss-api.service`, `moss-worker.service` |
| Listener | Container-local `127.0.0.1:18090` |

After building inference and fetching the model, build the service with
`scripts/build-service.sh`, then follow the [installation and upgrade runbook](docs/service-operations.md).
The installer generates configuration and a token; it never downloads a model,
installs a GPU driver or opens a host firewall port.

### Submit a recording

Input must be mono, 16 kHz, PCM S16 RIFF WAV. Conversion preserves the timeline:

```bash
ffmpeg -i INPUT -ac 1 -ar 16000 -c:a pcm_s16le meeting.wav

curl --fail-with-body 'http://HOST:PORT/v1/jobs?max_new=20000' \
  -H 'Authorization: Bearer TOKEN' \
  -H 'Idempotency-Key: meeting-001' \
  -H 'Content-Type: audio/wav' \
  --data-binary @meeting.wav

curl --fail-with-body -H 'Authorization: Bearer TOKEN' \
  'http://HOST:PORT/v1/jobs/meeting-001'
curl --fail-with-body -H 'Authorization: Bearer TOKEN' \
  'http://HOST:PORT/v1/jobs/meeting-001/result'
```

`HOST`, `PORT` and `TOKEN` are placeholders. The runbook shows how to load the
credential from a restricted file instead of placing it in command arguments.
A successful result contains `schema_version`, `complete`, `segments` with
`start`, `end`, `speaker`, `text`, and the raw MOSS transcript.

| Endpoint | Purpose |
|---|---|
| `POST /v1/jobs` | Durable upload/admission; 202 new, 200 duplicate |
| `GET /v1/jobs/{id}` | State and attempt information |
| `GET /v1/jobs/{id}/result` | Committed structured result |
| `GET /v1/jobs/{id}/transcript` | Raw timestamped transcript |
| `GET /healthz` | API/database availability; no authentication |
| `GET /readyz` | Admission readiness; authentication required |

See [API behavior and limits](docs/native-api.md) for authentication, errors,
idempotency, upload bounds and recovery semantics.

## Validation status

On a single TITAN Xp 12 GiB, Q8 weights + F16 KV + tiled attention + chunked
prefill completed a 30-minute English interview in 352.188 s and a 36.8-minute
Chinese podcast in 272.421 s. These are **single-request measurements**, including
model loading, not a steady-state throughput guarantee or an accuracy certification.
Sources, output budgets, memory peaks and quality caveats are recorded in the
[validation report](docs/pascal-validation.md).

Native service checks include API restart isolation, SIGKILL recovery, legacy
queue compatibility, upload interruption, concurrent idempotency and EOS gates.
The service is early-stage: multi-tenancy, task cancellation, streaming ASR,
GPU fault quarantine, automatic result retention and long-duration soak testing
remain open work. A completed EOS alone does not establish recognition accuracy.

## Project map

- `src/`, `include/`: inference engine and C/C++ interfaces.
- `service/native/`: HTTP, SQLite persistence, worker and administration commands.
- `deploy/`, `scripts/`: systemd units, installation and reproducible tooling.
- `tests/`: model-independent, model-backed and native service tests.
- `docs/`, `corpus/`: design, validation and source-only corpus definitions.
- `third_party/`: pinned ggml submodule and vendored HTTP/JSON headers with licenses.

## License and attribution

Code is distributed under the inherited [MIT license](LICENSE), with upstream
copyright notices retained. See [NOTICE.md](NOTICE.md) for project provenance and
dependency licensing. Model weights and external audio retain their own terms.
Benchmark media inherited from upstream are not server performance claims.

[Contributing](CONTRIBUTING.md) · [Security](SECURITY.md) · [Changelog](CHANGELOG.md)
