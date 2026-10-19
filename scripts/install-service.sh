#!/usr/bin/env bash
# Native runtime deployment inside the managed Ubuntu Incus container only.
set -euo pipefail
[[ $(id -u) == 0 ]]
cd "$(dirname "$0")/.."
root=$PWD
[[ "$root" == /opt/moss-longform ]]
command -v jq >/dev/null
exec 9>/run/moss-install.lock
flock -n 9
state=/var/lib/moss-longform
old=$(readlink "$root/current" || true)
test -x build-pascal/moss-transcribe
test -x build-service/moss-service
test -s models/moss-transcribe-q8_0.gguf
# Operators must not submit through mossctl during maintenance. HTTP admissions
# are stopped below; fail rather than interrupt a running inference.
api_was_active=false
if systemctl is-active --quiet moss-api; then api_was_active=true; systemctl stop moss-api; fi
if [[ -n "$old" ]]; then
    if ! build-service/moss-service --config "$old/config.json" health |
        jq -e '((.counts.queued // 0) + (.counts.running // 0)) == 0' >/dev/null; then
        $api_was_active && systemctl start moss-api
        echo 'Drain queued and running tasks before installing' >&2
        exit 1
    fi
fi
id moss >/dev/null 2>&1 || useradd --system --home-dir "$state" --shell /usr/sbin/nologin moss
install -d -m 0700 -o moss -g moss "$state"
mkdir -p releases
stage=$(mktemp -d "$root/releases/.stage-XXXXXX")
changed=false
rollback() {
    code=$?
    rm -rf "$stage"
    if (( code != 0 )); then
        if $changed; then
            systemctl stop moss-api moss-worker || true
            if [[ -n "$old" ]]; then
                ln -sfn "$old" "$root/.current-new"; mv -Tf "$root/.current-new" "$root/current"
                install -m 0644 "$old/moss-worker.service" /etc/systemd/system/moss-worker.service
                install -m 0755 "$old/mossctl" /usr/local/bin/mossctl
                if [[ -f "$old/moss-api.service" ]]; then
                    install -m 0644 "$old/moss-api.service" /etc/systemd/system/moss-api.service
                else
                    systemctl disable moss-api || true
                    rm -f /etc/systemd/system/moss-api.service
                fi
                systemctl daemon-reload
                systemctl restart moss-worker || true
            fi
        fi
        if $api_was_active; then systemctl restart moss-api || true; fi
    fi
    exit "$code"
}
trap rollback EXIT
mkdir -p "$stage"/{bin,lib}
cp build-pascal/moss-transcribe build-service/moss-service "$stage/bin/"
find build-pascal/third_party/ggml -name 'libggml*.so*' -exec cp -a {} "$stage/lib/" \;
cp deploy/moss-worker.service deploy/moss-api.service deploy/zzzz-moss-hardening.conf deploy/mossctl scripts/install-service.sh "$stage/"
(cd "$stage"; find bin lib -type f -print0 | sort -z | xargs -0 sha256sum; sha256sum *.service *.conf mossctl install-service.sh) > "$stage/SHA256SUMS"
release=$(sha256sum "$stage/SHA256SUMS" | cut -c1-20)
dest="$root/releases/$release"
# Preserve operator limits and the immutable model path across upgrades.
if [[ -n "$old" ]]; then cp "$old/config.json" "$stage/base.json"; else
    cat > "$stage/base.json" <<'JSON'
{"timeout_seconds":3600,"kv_budget_mib":8192,"prefill_chunk":512,"max_input_bytes":134217728,"max_audio_seconds":3600,"max_output_tokens":32768,"max_pending":20,"min_free_bytes":5368709120,"max_spool_bytes":21474836480}
JSON
fi
model=$(jq -r --arg default "$root/models/moss-transcribe-q8_0.gguf" '.model // $default' "$stage/base.json")
jq --arg dest "$dest" --arg state "$state" --arg model "$model" \
    --arg binary_sha "$(sha256sum "$stage/bin/moss-transcribe" | cut -d' ' -f1)" \
    --arg model_sha "$(sha256sum "$model" | cut -d' ' -f1)" \
    '. + {binary:($dest+"/bin/moss-transcribe"),library_path:($dest+"/lib"),state_dir:$state,model:$model,binary_sha256:$binary_sha,model_sha256:$model_sha,require_gpu:true} |
     .http = (.http // {host:"127.0.0.1",port:18090,token_file:"/etc/moss-longform/api-token"})' "$stage/base.json" > "$stage/config.json"
rm "$stage/base.json"
if [[ -e "$dest" ]]; then
    diff "$stage/config.json" "$dest/config.json"
    (cd "$dest"; sha256sum -c SHA256SUMS >/dev/null)
else
    mv "$stage" "$dest"
    stage=$(mktemp -d "$root/releases/.stage-XXXXXX")
fi
chown -R root:root "$dest"
find "$dest" -type d -exec chmod 0755 {} +
find "$dest" -type f -exec chmod a+r,go-w {} +
for bin in moss-transcribe moss-service; do
    LD_LIBRARY_PATH="$dest/lib" ldd "$dest/bin/$bin" > "$dest/$bin.ldd.txt"
    ! grep -qE 'not found|/build-pascal/' "$dest/$bin.ldd.txt"
done
"$dest/bin/moss-service" --config "$dest/config.json" check-config
mkdir -p "$stage/verify"
for unit in moss-worker moss-api; do
    sed "s|$root/current/|$dest/|g" "$dest/$unit.service" > "$stage/verify/$unit.service"
done
systemd-analyze verify "$stage/verify/moss-worker.service" "$stage/verify/moss-api.service"
install -d -m 0750 -o root -g moss /etc/moss-longform
if [[ ! -s /etc/moss-longform/api-token ]]; then
    (umask 077; openssl rand -hex 32 > /etc/moss-longform/api-token)
fi
chown root:moss /etc/moss-longform/api-token
chmod 0640 /etc/moss-longform/api-token
systemctl stop moss-worker.service 2>/dev/null || true
changed=true
# A cold snapshot includes SQLite, sidecars, audio and results. Never erase the
# live queue when rolling code back: the schema remains compatible.
backup=/var/backups/moss-longform/$(date -u +%Y%m%dT%H%M%S%N)
install -d -m 0700 "$backup"
cp -a --reflink=auto "$state" "$backup/state"
printf '%s\n' "$old" > "$backup/previous-release"
if [[ -n "$old" ]]; then ln -sfn "$old" "$root/previous"; fi
ln -sfn "$dest" "$root/.current-new"; mv -Tf "$root/.current-new" "$root/current"
for unit in moss-worker moss-api; do
    install -m 0644 "$dest/$unit.service" "/etc/systemd/system/$unit.service"
    install -d "/etc/systemd/system/$unit.service.d"
    install -m 0644 "$dest/zzzz-moss-hardening.conf" "/etc/systemd/system/$unit.service.d/zzzz-moss-hardening.conf"
done
install -m 0755 "$dest/mossctl" /usr/local/bin/mossctl
systemctl daemon-reload
systemctl enable moss-worker moss-api
systemctl restart moss-worker
systemctl restart moss-api
curl --fail --silent --show-error http://127.0.0.1:18090/healthz
# Record only successful activations.
touch "$dest/.activated"
systemctl --no-pager status moss-worker moss-api
printf '\nRelease: %s\nBackup: %s\n' "$dest" "$backup"
