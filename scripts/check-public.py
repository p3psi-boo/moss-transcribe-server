#!/usr/bin/env python3
"""Check the Git-visible source set before publication; never print matched secrets.

This is a targeted hygiene/provenance check, not a replacement for a secret scanner.
Ignored local files are outside the publishable set; tracked files are always checked.
"""
import argparse
import hashlib
import ipaddress
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
MAX_FILE_BYTES = 10 * 1024 * 1024
SECRETS = {
    'private-key': re.compile(rb'-----BEGIN (?:OPENSSH |RSA |EC |DSA |ENCRYPTED )?PRIVATE KEY-----'),
    'github-token': re.compile(rb'\b(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{40,})\b'),
    'huggingface-token': re.compile(rb'\bhf_[A-Za-z0-9]{30,}\b'),
    'credential-url': re.compile(rb'https?://[^/\s:@]+:[^/\s@]+@'),
    'aws-access-id': re.compile(rb'\b(?:AKIA|ASIA)[A-Z0-9]{16}\b'),
}
HOME = re.compile(r'/home/[A-Za-z0-9_.-]+/')
IPV4 = re.compile(r'(?<![\w.])(?:\d{1,3}\.){3}\d{1,3}(?![\w.])')
ALLOWED_NETWORKS = tuple(map(ipaddress.ip_network, ('127.0.0.0/8', '192.0.2.0/24', '198.51.100.0/24', '203.0.113.0/24')))
BINARY_PREFIXES = ('tests/fixtures/', 'benchmarks/media/', 'assets/')


def git(*args):
    return subprocess.check_output(['git', '-C', str(ROOT), *args])


def source_paths():
    names = set(git('ls-files', '--cached', '--others', '--exclude-standard', '-z').decode().split('\0'))
    return sorted(p for name in names if name and (p := ROOT/name).is_file())


def findings(data, name, infrastructure=True, private_markers=(), version_literals=()):
    result = [kind for kind, pattern in SECRETS.items() if pattern.search(data)]
    if b'\0' in data:
        return result
    text = data.decode('utf-8', errors='replace')
    if any(marker in text for marker in private_markers): result.append('private-deployment-marker')
    if infrastructure:
        if HOME.search(text): result.append('personal-home-path')
        for candidate in IPV4.findall(text):
            try: address = ipaddress.ip_address(candidate)
            except ValueError: continue
            if str(address) in version_literals: continue
            if str(address) != '0.0.0.0' and not any(address in net for net in ALLOWED_NETWORKS):
                result.append('non-example-ipv4'); break
    return [f'{name}: {kind}' for kind in result]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--private-markers', type=Path, help='Optional ignored local file: one private deployment marker per line')
    parser.add_argument('--history', action='store_true', help='Also inspect textual blobs reachable from all local Git refs')
    parser.add_argument('--manifest', type=Path, help='Write names/sizes/hashes, never file contents, for the publishable working tree')
    args = parser.parse_args()
    problems, manifest = [], []
    private_markers = tuple(line.strip() for line in args.private_markers.read_text().splitlines() if line.strip()) if args.private_markers else ()
    paths = source_paths()
    for p in paths:
        name = p.relative_to(ROOT).as_posix()
        if p.is_symlink():
            problems.append(f'{name}: unexpected-source-symlink'); continue
        data = p.read_bytes()
        manifest.append(dict(path=name, bytes=len(data), sha256=hashlib.sha256(data).hexdigest()))
        if len(data) > MAX_FILE_BYTES: problems.append(f'{name}: oversized-source-file')
        if p.suffix.lower() in {'.gguf', '.sqlite', '.db', '.pem', '.key', '.p12', '.pfx'} or p.name == 'api-token':
            problems.append(f'{name}: runtime-or-secret-file')
        if b'\0' in data and not name.startswith(BINARY_PREFIXES):
            problems.append(f'{name}: unexpected-binary')
        # cuBLAS uses a four-component version that resembles an IPv4 address.
        # Restrict this exception to the actual locked cuBLAS value and its two
        # manifests; deployment marker/credential checks still apply everywhere.
        versions = ()
        if name in ('build-dependencies.lock.json', 'cuda.lock.json'):
            versions = (json.loads((ROOT/'build-dependencies.lock.json').read_text())['libcublas'],)
        problems.extend(findings(data, name, infrastructure=not name.startswith('third_party/'), private_markers=private_markers, version_literals=versions))
        if p.suffix == '.md':
            text = re.sub(r'```.*?```', '', data.decode('utf-8'), flags=re.S)
            for target in re.findall(r'\]\(([^\s)]+)', text):
                if re.match(r'^[a-zA-Z][a-zA-Z0-9+.-]*:', target) or target.startswith('#'): continue
                target = target.split('#', 1)[0].split('?', 1)[0]
                if target and not (p.parent/target).exists(): problems.append(f'{name}: broken-local-link: {target}')
    for spec in json.loads((ROOT/'third_party/http/sources.json').read_text()):
        data = (ROOT/'third_party/http'/spec['file']).read_bytes()
        if hashlib.sha256(data).hexdigest() != spec['sha256']:
            problems.append(f"third_party/http/{spec['file']}: dependency-hash-mismatch")
    lock = json.loads((ROOT/'models.lock.json').read_text())
    actual = subprocess.check_output(['git', '-C', str(ROOT/'third_party/ggml'), 'rev-parse', 'HEAD'], text=True).strip()
    if actual != lock['ggml']: problems.append('third_party/ggml: pinned-revision-mismatch')
    if git('show', lock['upstream_code']+':LICENSE') != (ROOT/'LICENSE').read_bytes():
        problems.append('LICENSE: inherited-notice-changed')
    history_blobs = 0
    inherited_home_paths = []
    if args.history:
        upstream_blobs = {line.split()[2] for line in git('ls-tree', '-r', lock['upstream_code']).decode().splitlines() if line.split()[1] == 'blob'}
        seen = set()
        for line in git('rev-list', '--objects', '--all').decode().splitlines():
            oid, _, name = line.partition(' ')
            if oid in seen: continue
            seen.add(oid)
            if git('cat-file', '-t', oid).strip() != b'blob': continue
            data = git('cat-file', 'blob', oid)
            # Legacy upstream examples may contain generic private IPs. Audit history
            # for credential patterns and local identity separately from example IPs.
            problems.extend(findings(data, f'history:{oid[:12]}:{name}', infrastructure=False, private_markers=private_markers))
            if b'\0' not in data:
                if HOME.search(data.decode('utf-8', errors='replace')):
                    if oid in upstream_blobs:
                        inherited_home_paths.append(dict(blob=oid, path=name, origin=lock['upstream_code']))
                    else:
                        problems.append(f'history:{oid[:12]}:{name}: personal-home-path')
            history_blobs += 1
    if args.manifest:
        args.manifest.parent.mkdir(parents=True, exist_ok=True)
        args.manifest.write_text(json.dumps(dict(files=manifest, submodule=lock['ggml']), indent=2)+'\n')
    report = dict(ok=not problems, source_files=len(paths), history_blobs=history_blobs,
                  problems=sorted(set(problems)), inherited_public_history_home_paths=inherited_home_paths, note='Targeted hygiene scan; use an independent secret scanner before publication.')
    print(json.dumps(report, indent=2))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
