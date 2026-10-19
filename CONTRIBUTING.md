# Contributing

Start with the [architecture and API](docs/native-api.md), then the
[long-recording execution design](docs/longform-design.md).

## Locked checks

Use `nix flake check --no-update-lock-file` for the canonical toolchain and all
model-free checks. See [dependency locking](docs/dependency-locking.md) before
changing a dependency. Python tooling uses `uv sync --locked` with opt-in groups;
`scripts/requirements.txt` is generated, not an independently maintained input.

## Manual compatibility checks

Ubuntu 24.04, a C++17 compiler, CMake, OpenSSL 3 development headers, SQLite
headers and Python 3.11+ are sufficient for the native service checks:

```bash
cmake -S service/native -B build-service \
  -DCMAKE_BUILD_TYPE=Release -DMOSS_SERVICE_TESTS=ON
cmake --build build-service --parallel 2
python3 tests/service/test_native.py
python3 scripts/check-public.py
```

The root CMake project builds inference. Initialize submodules and run the CPU
model-independent checks described in the README. Model-backed and GPU checks
are separate: include their exact model revision, binary hash, flags and hardware
when proposing an inference change. A skipped model test is not a passing model test.

## Invariants

- Keep serving code native C++; do not move GPU work into an HTTP handler.
- Preserve durable commit before 202, atomic queue claims and bounded retries.
- State execution semantics as at-least-once, not exactly-once GPU computation.
- Preserve EOS and exit-code completion gates. Retain failure artifacts locally.
- Keep absolute token positions/global speaker context across prefill chunks.
- Treat Q8 weights, Q8 KV and Q4 weights as separate numerical changes.
- Keep API responses free of internal paths, commands and execution snapshots.
- Changes to public request/result schemas need tests and changelog entries.

## Pull requests

Explain the problem, scope and validation. Include regression tests for persistence,
concurrency and recovery changes. Benchmark reports should give input duration,
output budget, model/binary hashes, EOS state, loading policy and memory sampling
method. Distinguish speed from accuracy and synthetic context from real audio.

Keep local configurations, credentials, personal recordings, downloaded model
weights and raw validation logs outside the source tree's publishable files.
Do not post audio or transcripts in issues without appropriate sharing rights.
