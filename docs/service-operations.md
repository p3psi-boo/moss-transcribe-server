# Service installation and operations

The serving runtime is native C++: `moss-service serve` handles HTTP and
`moss-service work` consumes the SQLite queue and supervises inference children.
See [native-api.md](native-api.md) for protocol details.

## Deployment contract

The supplied installer is intentionally opinionated: Ubuntu 24.04, systemd,
application root `/opt/moss-longform`, and exactly one visible NVIDIA GPU.
The repository name is `moss-transcribe-server`; legacy runtime paths and unit
names remain stable for compatibility. It can be used inside a dedicated Incus
container. Install/configure the NVIDIA driver on the host, not inside a container.

The API defaults to `127.0.0.1:18090` inside that environment. There is no automatic
firewall opening, service-discovery registration, reverse proxy or TLS endpoint.

## Locked build option

[Dependency locking](dependency-locking.md) describes the canonical Nix closure,
optional uv tooling groups and exact CUDA archive verification. The following apt
path remains for the existing Ubuntu/systemd deployment layout; general Ubuntu
compiler/system packages are not an equivalent full lock. New Nix artifacts need
their Nix runtime closure on the target; this does not replace a running release.

## Build prerequisites

In the deployment environment:

```bash
sudo apt-get install --no-install-recommends \
  build-essential cmake ninja-build libssl-dev libsqlite3-dev jq curl python3
cd /opt/moss-longform
git submodule update --init --recursive
scripts/build-pascal.sh          # CUDA 12.6 and sm_61 inference target
python3 scripts/fetch-smoke-model.py
scripts/build-service.sh         # Native API / queue / worker
```

`bootstrap-ubuntu.sh` is an optional Ubuntu 24.04 CUDA-toolchain setup helper. It
installs development packages and hash-verified CUDA archives; review it before
using it on a machine that already has its own CUDA packaging policy. It installs
no GPU kernel driver.

For a managed Incus lab, `incus-lab.sh` supports create/sync/bootstrap/build/fetch/
service/test. Set `HOST` to your SSH destination, `INSTANCE` to the container name
(default `moss-longform`), and `GPU_PROFILE` to your existing single-GPU profile.
The default profiles must already exist. The sync/service commands require the
instance's managed label; they do not modify unrelated instances or GPU profiles.

```bash
export HOST=HOST
export INSTANCE=moss-longform
export GPU_PROFILE=gpu1
scripts/incus-lab.sh sync
ssh "$HOST" incus exec "$INSTANCE" -- bash /opt/moss-longform/scripts/build-service.sh
scripts/incus-lab.sh service
```

The installation helper currently expects the inference build directory
`build-pascal` and pinned Q8 model filename. Other hardware can build the inference
library, but the supplied serving deployment path is the tested NVIDIA target,
not a claim of equivalent service support on every ggml backend.

## Install and upgrade

Inside the dedicated environment, as root:

```bash
cd /opt/moss-longform
scripts/install-service.sh
systemctl status moss-worker moss-api
```

The installer does not build, fetch weights, install a driver or erase the queue.
It:

1. Acquires a deployment lock, stops API admission and requires the queue to drain.
2. Copies inference/service binaries, ggml libraries and units into a root-owned
   `releases/<digest>` directory; verifies library resolution and model hashes.
3. Stops the worker and makes a cold backup of the complete state directory under
   `/var/backups/moss-longform/`.
4. Atomically updates `current`, keeps `previous`, and enables/restarts both units.
5. Attempts code rollback if activation fails; it does not reset task data.

Do not submit through local CLI during maintenance. Preserve old release paths:
queued jobs pin their execution snapshot. Change a model by adding a new immutable
file/path and updating configuration, not overwriting a running model in place.
The legacy SQLite schema and successful artifacts are readable by the native
implementation; runtime Python source is not installed into new releases.

The installer generates a token at `/etc/moss-longform/api-token` if absent,
root:moss 0640. Configuration is generated from prior operator limits or defaults;
[`deploy/config.example.json`](../deploy/config.example.json) documents its shape
and contains placeholders, not a ready-to-run secret/configuration.

## Submit and query locally

```bash
ffmpeg -i INPUT -ac 1 -ar 16000 -c:a pcm_s16le /tmp/meeting.wav
chmod 0644 /tmp/meeting.wav
mossctl submit /tmp/meeting.wav --max-new 20000 --key meeting-001
mossctl show meeting-001
mossctl list
journalctl -u moss-worker -u moss-api -f
```

`mossctl` drops root to the `moss` service account. Native commands operate on the
same queue as HTTP. Input is durably copied before a local submission returns.
Completed results are in `jobs/<uuid>/attempt-NNN/`, relative to the state directory.
Consume only a `succeeded` job with a complete committed result, not arbitrary
partial stdout from an unsuccessful attempt.

To call HTTP without putting the token value in command arguments:

```bash
header=$(mktemp)
chmod 600 "$header"
trap 'rm -f "$header"' EXIT
printf 'Authorization: Bearer %s\n' "$(cat /etc/moss-longform/api-token)" > "$header"
curl --fail-with-body -H "@$header" http://127.0.0.1:18090/readyz
```

## Persistence and recovery

```text
queued -> running -> succeeded
                 -> failed
                 -> queued (bounded retry after timeout/signal interruption)
```

SQLite uses WAL and `synchronous=FULL`. Files and parent directories are synced
before admission, and successful results are atomically written before the state
commit. Execution is **at least once**, not exactly-once GPU computation. An
interrupted attempt starts over; there is no token-level checkpoint.

The worker holds a process lock inherited by inference children. A replacement
worker will not run alongside a surviving child. On systemd failure,
`KillMode=control-group` reaps children before recovery. Each job starts with two
attempts; deterministic input/hash/EOS/exit-code failures are terminal. Eligible
interruptions use a 30 s retry delay. `mossctl retry ID` is a local operator action
for failed jobs and grants two additional attempt slots.

Stopping the worker terminates an active inference and consumes the same retry
budget. Normal upgrades should drain rather than repeatedly interrupt work.

## Limits and isolation

| Item | Default |
|---|---|
| Service account | `moss`, nologin, no capabilities |
| Worker readiness/watchdog | Type=notify; watchdog 30 s |
| API readiness | Type=notify; no API watchdog configured |
| Worker resource limits | MemoryHigh 3 GiB, MemoryMax 4 GiB, CPUQuota 400%, no swap |
| API resource limits | MemoryHigh 256 MiB, MemoryMax 512 MiB, CPUQuota 100%, no swap |
| Worker restart | 10 s; burst limit 5 / 300 s |
| API restart | 5 s; burst limit 5 / 300 s |
| Input | Mono 16 kHz PCM S16 WAV; 128 MiB; 3600 s |
| Admission | At most 20 queued + running jobs; at most 2 active HTTP uploads |
| Spool | 20 GiB admission cap; at least 5 GiB free disk reserve |
| Per-attempt inference timeout | 3600 s; hash checks are additional startup work |
| Output | Default 16384 tokens, maximum 32768; must fit model context/KV |
| KV | F16; 8192 MiB budget, excluding weights and workspace |
| GPU access | Worker has injected GPU devices; API uses PrivateDevices=yes |

MemoryMax governs host RAM, not VRAM. An hour of input and a large output budget
can exceed the KV limit. A successful EOS does not certify recognition accuracy.

Incus may inject `zzz-lxc-service.conf` and override some systemd hardening.
The included per-service `zzzz-moss-hardening.conf` restores NoNewPrivileges.
Check effective values with `systemctl show`; do not infer effective container
protection just from unit source. Worker PrivateDevices must remain disabled to
see the injected NVIDIA devices; API PrivateDevices remains enabled.

## Backup, retention and rollback

- Stop both units and exclude local submitters before backing up the complete
  `/var/lib/moss-longform`, including SQLite sidecars and all job artifacts. Keep
  referenced binaries/libraries and immutable model files with the backup.
- Results and audio are not automatically deleted. Archive completed jobs and
  manage old releases/backups before disk limits are reached. Do not remove
  running jobs, SQLite/WAL files, or releases still referenced by snapshots.
- Unreferenced directories can remain after an interrupted admission. Diagnose
  and archive them; automatic deletion is intentionally limited to API-owned
  incomplete upload staging.
- To roll code back, drain, stop both units, repoint `current` to `previous`, restore
  that release's two units, drop-ins and `mossctl`, daemon-reload, then start.
  When reverting to an older Python-era release, disable the newer API unit and
  restore only that release's worker. Retain the live queue in place.
- After a start-limit failure, inspect logs/hash/GPU state, then use
  `systemctl reset-failed` and start the affected unit.

## Validation scope

The native service passed 18 model-free integration tests. On the reference
single-TITAN-Xp environment, HTTP admission and result retrieval worked with real
11 s audio and a 300 s podcast. Restarting API preserved worker execution;
SIGKILL of worker was followed by child cleanup, systemd restart and success on
attempt 2 (about 29.52 s inference-process wall time; 85 parsed segments).
Earlier persistent data and successful results remained readable.

Those checks are not watchdog-stall, real OOM, power-loss or 24-72 h soak results.
GPU quarantine, production alerting, multi-tenancy and automatic retention remain
future work. Raw local acceptance logs are excluded from the public source tree.
