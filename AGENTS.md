# moss-transcribe-server

Independent long-recording service downstream of localai-org/moss-transcribe.cpp.

- Retain the upstream MIT license, copyright notices and dependency attribution.
- Keep ggml pinned as a submodule; record model and vendored dependency revisions.
- Preserve the audio frontend, timestamps, absolute positions and global speaker
  context. Chunked prefill is not independent chunk transcription.
- Serving runtime is C++17: HTTP, queue, worker and CLI. Python is tooling only.
- The ggml allocator is process-global: one inference per child process, one
  active inference per worker. Separate API admission from GPU execution.
- Default to precision-first behavior. Quantized KV remains experimental until
  representative numerical and annotated-audio checks pass.
- Retain eager/F32 reference paths. Never count truncation or failed EOS as success.
- Initial GPU reference: CUDA 12.6, sm_61. Never install a GPU kernel driver inside
  a container or change other workloads' GPU allocations during testing.
- Keep weights, downloaded audio/subtitles, credentials, queue databases, build
  products and raw validation logs out of Git.
- Document limitations and distinguish synthetic capacity, cold-request speed,
  steady-state throughput and recognition/diarization accuracy.
- Run scripts/check-public.py before preparing a public commit. Deployment examples
  use placeholders, not infrastructure addresses or personal home directories.

- Prefer `nix flake check --no-update-lock-file` for canonical model-free validation.
- Python tools use `uv sync --locked`; serving has no Python package dependency.
- Keep flake, version manifest, uv export and CUDA lock mutually consistent;
  dependency upgrades are deliberate reviewed changes, never an implicit build step.
