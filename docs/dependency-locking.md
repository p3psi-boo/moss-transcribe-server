# Dependency locking and reproducible build inputs

The canonical locked build is **Nix on x86_64 Linux**. Manual apt/CMake builds
remain a compatibility path, not an equivalent claim of a fully locked system.
The native serving runtime still has no Python dependency.

## Lock layers

| Layer | Source of truth | Enforcement |
|---|---|---|
| GCC, CMake, Ninja, OpenSSL, SQLite, Python, uv, transitive Nix closure | `flake.nix` + `flake.lock` | Immutable nixpkgs revision/NAR hash; Nix derivations and runtime RPATHs |
| ggml | Git submodule, `models.lock.json`, `flake.lock` `ggml-src` input | Equal commit IDs and fetched NAR hash |
| Vendored HTTP/JSON headers | `third_party/http/sources.json` | Exact commit, file SHA-256 and offline checks |
| Python conversion/benchmark tools | `pyproject.toml` + `uv.lock` | Exact transitive versions, artifact hashes, `--locked` / `uv lock --check` |
| NVIDIA Ubuntu toolkit archives | `cuda.lock.json` | Exact versions, archive URLs, lengths and SHA-256; installed-version check |
| Human-readable Nix versions | `build-dependencies.lock.json` | CI compares to `nix eval .#dependencyVersions.x86_64-linux --json` |
| CI bootstrap | Workflow action commit SHAs + `nix/ci-bootstrap.lock.json` | Nix installer script version/hash checked before execution |
| GGUF weights | `models.lock.json` | Immutable revision, length and SHA-256 checked at fetch |

`flake.lock` records the **transitive build inputs**, not only top-level version
strings. `build-dependencies.lock.json` is a generated summary, not a replacement
for that lock graph. Root source and checked-in `dr_wav` are pinned by the project
commit. Nix fetches the same ggml commit separately so a shallow/uninitialized
working-tree submodule cannot silently change or break a package build.

Current reference versions include GCC 13.5.0, CMake 4.4.3, OpenSSL 3.5.8,
SQLite 3.53.3, Python 3.12.14 and uv 0.12.17. The pinned CUDA set uses NVCC
12.6.85 and cudart/CCCL 12.6.77; exact cuBLAS and host-compiler versions are
recorded alongside them in the manifest.
The manifest, not this paragraph, is authoritative when dependencies are upgraded.

## Locked native and CPU builds

With Nix installed:

```bash
nix build --no-update-lock-file .#moss-service
nix build --no-update-lock-file .#moss-transcribe-cpu
nix flake check --no-update-lock-file --print-build-logs
```

The service package runs all 18 native-process integration tests while building.
The CPU package runs the 6 model-independent inference tests. Neither downloads
weights nor needs GPU access. `checks.dependency-locks` validates lock consistency,
checks the uv lock offline, compares the generated requirements export and runs
CUDA-lock/fetcher tests without installing a toolkit.

```bash
nix develop --no-update-lock-file
scripts/build-service.sh
uv sync --locked                       # Empty default Python group
uv lock --check
```

The shell supplies the locked compiler, native libraries, Python and uv. It sets
`UV_PYTHON_DOWNLOADS=never`; it does not resolve a fresh Python interpreter from
the machine. `.python-version` matches the Python patch version in the Nix manifest.
The shell supplies native runtime libraries needed by manylinux tooling wheels
on NixOS. Normal Ubuntu service/inference builds remain available for portability.

Nix artifacts depend on their Nix store closure. Copying only a Nix-built executable
into a bare Ubuntu container does not carry its interpreter/libraries with it.
The native packages include the standard `/run/opengl-driver/lib` runtime lookup
for the host-provided GPU driver. Non-NixOS environments must arrange a compatible
driver-library search path separately. Use Nix on the target or transfer the closure
with `nix copy`; the existing
FHS/systemd installer continues to use the Ubuntu-built release layout. This
change does not migrate a running deployment or alter its host driver.

## Python development tools

Only Linux x86_64 / Python 3.12 is resolved for these optional tooling groups:

```bash
nix develop -c uv sync --locked --group convert
nix develop -c uv run --locked --group convert python \
  scripts/convert_moss_transcribe_to_gguf.py --help
nix develop -c uv sync --locked --group benchmark
```

The conversion group explicitly selects **CPU PyTorch 2.8.0** from the PyTorch
CPU index. It does not install a CUDA-enabled Python stack or imply recent
PyTorch CUDA wheels support Pascal. The benchmark group contains yt-dlp and
matplotlib; ffmpeg remains an external tool (available via your deployment tools).
Native API tests use Python standard library only, not either optional group.

`scripts/requirements.txt` is a hash-pinned export for existing pip workflows:

```bash
nix develop -c uv export --locked --offline --only-group convert --no-header \
  --emit-index-url --output-file scripts/requirements.txt
# Legacy pip consumers must enforce the exported hashes:
python3 -m pip install --require-hashes -r scripts/requirements.txt
```

Prefer `uv sync --locked`: the uv lock preserves explicit per-package index
selection; requirements format flattens indexes globally. The exported versions
and hashes still constrain pip artifacts. Do not hand-maintain a second list of
floating requirements. Lock creation/checking is not proof of numerical parity
against every newly selected tooling version; conversion changes still need their
normal model-backed regression checks.

## CUDA build and toolkit verification

```bash
# Host driver/devices are not required merely to compile this target.
nix build --no-update-lock-file .#moss-transcribe-cuda --cores 2
# For an interactive locked CUDA toolchain:
nix develop --no-update-lock-file .#cuda
```

The pinned nixpkgs revision has a CUDA redist/multiple-outputs hook mismatch.
`nix/cuda.nix` preserves array handling in the output-propagation hooks; it keeps
ELF fixups and dependency propagation enabled, without changing vendor archives.
That packaging override is versioned in the project and recorded in the manifest.

The package fixes CUDA 12.6, a compatible GCC host compiler, architecture 61,
`GGML_CUDA_FORCE_MMQ=ON` and `GGML_NATIVE=OFF`. CUDA runtime libraries are Nix
closure inputs. A CUDA package build does not execute GPU numerical tests; those
need a real compatible driver and exposed hardware. No kernel driver is installed
or replaced by the flake.

The Ubuntu convenience path reads `cuda.lock.json`, downloads each archive into
ignored `artifacts/cuda-debs/`, verifies size/hash, and installs those local archives.
It no longer fetches an unchecked keyring package or follows the latest NVIDIA
apt package versions. The 14 locked NVIDIA packages include NVCC's CUDA runtime,
CRT/NVVM, cuBLAS and toolkit-config dependencies. They are userspace SDK packages,
not the host's GPU driver. General Ubuntu apt dependencies are still mutable;
use the Nix path for the locked compiler and system-library closure.

```bash
python3 scripts/cuda-toolchain.py fetch
python3 scripts/cuda-toolchain.py verify-installed
```

`build-pascal.sh` verifies every installed locked CUDA Debian version before using
`/usr/local/cuda-12.6/bin/nvcc`. In the Nix CUDA shell it uses the exported locked
`CUDACXX` instead. `--package NAME` fetches a selected archive for verification
without installing it. If an archive disappears or mismatches its locked hash,
fetch fails rather than selecting a newer toolkit. Preserve an artifact mirror
for deployments requiring availability independent of upstream retention.

## Updating locks

Treat dependency updates as code changes with review and CI:

1. Select/review a new immutable nixpkgs revision in `flake.nix`, then run
   `nix flake lock` explicitly. Keep ggml's three recorded revisions consistent.
2. Regenerate the version summary:
   `nix eval .#dependencyVersions.x86_64-linux --json | python3 -m json.tool > build-dependencies.lock.json`.
   Compare JSON values, not formatting, in CI; update `.python-version` if needed.
3. Update `pyproject.toml` as appropriate, then use the pinned uv with
   `uv lock --upgrade-package NAME` (or a deliberate full `--upgrade`). Regenerate
   the requirements export and run `uv lock --check`.
4. When changing CUDA, review official package-index metadata, exact archive URLs,
   hashes and the complete NVIDIA dependency set in `cuda.lock.json`. Match core
   component versions against the Nix manifest. Run actual Pascal regression tests
   before declaring a replacement validated.
5. Run `scripts/check-dependencies.py`, tooling tests, `nix flake check`, CUDA
   compilation/real-GPU checks as applicable, and the public-source/secret checks.

CI includes both locked Nix checks and manual Ubuntu compatibility builds. The
GitHub runner image, kernel, host NVIDIA driver and hardware are outside the Nix
application closure; they remain separately managed deployment prerequisites.
The locks establish fixed inputs, not a cross-host bit-for-bit binary or accuracy
claim without the corresponding reproducibility/numerical experiments.


## Initial lock validation (2026-10-19)

- Locked Nix native service: 18 integration tests passed; runtime closure contains
  no Python. OpenSSL/SQLite discovery matched the pinned versions.
- Locked CPU inference: all 6 model-independent tests passed.
- Offline lock consistency, generated requirements export and 6 CUDA fetcher/drift
  tests passed. CPU PyTorch/tool imports and converter `--help` ran successfully
  inside the pinned development shell; this was not a full model conversion test.
- The CUDA 12.6 / architecture-61 Nix inference package compiled successfully after
  the documented output-propagation compatibility fix. No new GPU numerical/accuracy
  run is claimed for that artifact, and the existing production binary/driver was
  not replaced.
- A real NVCC Debian archive was fetched and its locked size/SHA-256 verified.
  Read-only verification found all 14 reference-environment package versions equal
  to the Debian lock. No apt upgrade/install was performed on the running service.
- Hosted CI includes a new locked-build job; local validation is distinct from the
  eventual GitHub-hosted result after this change is pushed.
