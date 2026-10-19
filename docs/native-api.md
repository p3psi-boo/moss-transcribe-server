# Native C++ job API

## Runtime boundary

`moss-service` is a standalone C++17 executable. Its `serve`, `work`, and local
queue commands share one native SQLite implementation. No Python queue, HTTP
framework, subprocess bridge, Redis, or Celery is used at runtime.

```
HTTP -> moss-service serve -> SQLite WAL + durable audio spool
                                      ^
                                      |
                      moss-service work -> moss-transcribe -> GPU1
```

The two long-running processes are managed by separate systemd units. The API
never loads a model or accesses CUDA. The worker starts one inference child per
job: the ggml global allocator is not thread-safe and is not embedded in the
HTTP thread pool. Model residency and continuous batching are not implemented.

HTTP is HTTP/1.1 with cpp-httplib's **blocking I/O and a bounded thread pool**,
not an epoll coroutine server. The API is asynchronous at the job level: a new
job returns 202 after upload validation, file fsync and database commit, without
waiting for inference. There are 6 HTTP threads, 16 pending connections, and at
most 2 active uploads. Defaults: 10 s read/write inactivity timeout and 120 s
upload-body deadline (checked on body chunks). This is not a comprehensive
slow-header/edge rate-limiting implementation; use a suitably configured ingress
before exposure to untrusted clients.

## Build and dependency provenance

The canonical locked build is `nix build .#moss-service`; see
[dependency-locking.md](dependency-locking.md) for pinned compilers, OpenSSL,
SQLite and optional Python tooling. The following is the manual compatibility path.

Inside Ubuntu 24.04:

```sh
apt-get install --no-install-recommends build-essential cmake libssl-dev libsqlite3-dev jq
scripts/build-service.sh
```

No CUDA build is needed for `moss-service`. CUDA 12.6 / sm_61 remains required to
build the separate inference executable. Vendored cpp-httplib v0.62.0 and
nlohmann/json v3.12.0 have exact commit IDs, file hashes and licenses recorded in
`third_party/http/sources.json`. OpenSSL libcrypto provides SHA-256, randomness
and token comparison; SQLite uses the distribution library. The API does not
currently terminate TLS.

## Configuration and exposure

The existing worker config gains:

```json
{
  "require_gpu": true,
  "http": {
    "host": "127.0.0.1",
    "port": 18090,
    "token_file": "/etc/moss-longform/api-token"
  }
}
```

Installation generates a 256-bit token only when absent; it is root:moss 0640,
not in Git or the release manifest. Services share the trusted local `moss`
account and spool. This is a **single trusted principal** API, not a multi-tenant
permission boundary. All job endpoints and `/readyz` require Bearer auth;
`/healthz` exposes only basic availability. Token rotation requires API restart.

The deployed listener is **container-local 127.0.0.1:18090**. The installer does not configure host ports, service discovery or external
ingress. Before registering a service-discovery name, choose a stable reachable
service address and configure network access control in your deployment system.
Keep a single source of truth for the endpoint. Do not advertise this
loopback address to remote clients. Use TLS or an appropriately protected
transport for credentials/audio outside the trusted service network.

## API v1

| Method / path | Response |
|---|---|
| `POST /v1/jobs?max_new=16384` | 202 new job; 200 identical existing job |
| `GET /v1/jobs/{id}` | sanitized state, attempts, timestamps, duration |
| `GET /v1/jobs/{id}/result` | schema_version=1, complete, segments and raw transcript |
| `GET /v1/jobs/{id}/transcript` | raw MOSS text with timestamp/speaker markers |
| `GET /healthz` | 200 if API/database reachable; Consul check candidate |
| `GET /readyz` | worker heartbeat + lock, disk reserve and queue capacity; 503 otherwise |

Uploads are a raw `audio/wav` request body, not multipart or base64. Only mono,
16 kHz, signed 16-bit PCM RIFF WAV is accepted. Chunked HTTP transfer works;
actual byte counts are checked. Compressed HTTP bodies, arbitrary source URLs,
server-side paths and caller-supplied executable/model parameters are rejected.
Audio format conversion and podcast downloading remain separate tooling.

`Idempotency-Key` is optional, restricted to 1-64 ASCII letters, digits, `_` and
`-`. The same key + audio hash + execution snapshot returns the same task;
a different input/config returns 409. Without a key, content plus snapshot
produces the ID. Snapshot identity retains legacy Python serialization and
includes immutable binary/model paths: callers must not assume automatic
cross-release deduplication. A future semantic request-version identity can
separate that from execution version without silently changing old IDs.

202 is only returned after durable commit. If the response is lost, retry with
the same key and request. Interrupted uploads leave no queued job. On restart,
the API removes its own incomplete upload staging files under an exclusive lock;
it does not delete worker results or guess which orphaned job directories to erase.

Errors are JSON `{ "error": { "code": "...", "message": "..." } }`:
401 auth, 404 unknown job, 409 key conflict/result not ready, 413 byte limit,
415 media type, 422 invalid WAV/options, 429 upload/queue limit, 503 unavailable.
429/503 responses include Retry-After where emitted by the error path. A full
queue affects admission, not `/healthz` or result retrieval. No remote list,
retry, cancel or delete endpoint is included; trusted operators use mossctl.

`segments` reuses the existing C++ MOSS transcript parser. No private command,
filesystem path or model spec is returned over HTTP. EOS is a completion gate,
not a claim of human-verified transcript/diarization accuracy.

## Example (inside the container as root)

Keep the token out of shell history and curl's process arguments:

```bash
header=$(mktemp)
chmod 600 "$header"
trap 'rm -f "$header"' EXIT
printf 'Authorization: Bearer %s\n' "$(cat /etc/moss-longform/api-token)" > "$header"

curl --fail-with-body -H "@$header" \
  -H 'Content-Type: audio/wav' -H 'Idempotency-Key: meeting-001' \
  --data-binary @meeting.wav \
  'http://127.0.0.1:18090/v1/jobs?max_new=20000'

curl --fail-with-body -H "@$header" http://127.0.0.1:18090/v1/jobs/meeting-001
curl --fail-with-body -H "@$header" http://127.0.0.1:18090/v1/jobs/meeting-001/result
```

Poll state rather than holding a long HTTP request. `duration` means input audio
seconds, not a percentage or completion estimate.

## Tests

```sh
cmake -S service/native -B build-service -DCMAKE_BUILD_TYPE=Release -DMOSS_SERVICE_TESTS=ON
cmake --build build-service -j2
python3 tests/service/test_native.py
```

The test driver uses Python's standard library only. The API, queue, worker,
CLI and fake inference child under test are compiled C++. The 18 integration
tests cover persistence, legacy identity/schema, framing/auth/validation,
concurrent deduplication, interrupted upload cleanup, API restart, worker-lock
inheritance across SIGKILL, bounded timeout recovery, input/model hashes, and
EOS/exit-code completion gates. GPU acceptance is recorded separately in
`artifacts/native-service-20261019/` and the operations runbook.
