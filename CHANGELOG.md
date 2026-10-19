# Changelog

## Unreleased

### Added
- Locked Nix native/CPU/Pascal build inputs and a generated dependency-version manifest.
- Hash-pinned uv tooling groups and generated conversion requirements.
- Exact CUDA Debian archive versions/checksums, verification tooling and lock CI.
- C++17 HTTP job API, durable SQLite queue, worker and local CLI.
- Idempotent uploads, bounded admission, durable result commits and failure recovery.
- Independent API/worker systemd units and versioned deployment snapshots.
- Native service integration tests runnable without a model or GPU.
- Pinned model/dependency metadata and reproducible validation tooling.

### Changed
- Long-context decoder prefill operates in chunks with continuous absolute positions.
- Default CLI KV is F16 with tiled attention and explicit memory budgeting.
- Token-limit truncation and missing EOS fail rather than becoming successful results.

### Experimental
- Q8 KV precision gate currently fails and Q8 KV is not the serving default.
- Pascal measurements are cold single-request observations, not production SLA.
