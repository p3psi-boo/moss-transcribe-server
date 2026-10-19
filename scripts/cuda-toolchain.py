#!/usr/bin/env python3
"""Fetch hash-locked CUDA Debian archives, or verify the reference toolkit versions."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import urllib.request

ROOT = Path(__file__).resolve().parents[1]


def load_lock():
    lock = json.loads((ROOT/'cuda.lock.json').read_text())
    names = set()
    for spec in lock['packages']:
        if not re.fullmatch(r'(cuda-[a-z0-9-]+|libcublas(?:-dev)?-12-6)', spec['name']):
            raise ValueError('unexpected CUDA package name')
        if spec['name'] in names: raise ValueError('duplicate CUDA package')
        names.add(spec['name'])
        if Path(spec['filename']).name != spec['filename']: raise ValueError('invalid archive filename')
        if not spec['url'].startswith('https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/'):
            raise ValueError('unexpected CUDA archive origin')
        if not re.fullmatch('[0-9a-f]{64}', spec['sha256']): raise ValueError('invalid CUDA archive hash')
        if spec['bytes'] <= 0: raise ValueError('invalid CUDA archive size')
    return lock


def valid(path, spec):
    if not path.is_file() or path.stat().st_size != spec['bytes']: return False
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest() == spec['sha256']


def fetch(output, selected):
    output.mkdir(parents=True, exist_ok=True)
    packages = load_lock()['packages']
    if selected:
        packages = [p for p in packages if p['name'] in selected]
        if {p['name'] for p in packages} != set(selected): raise ValueError('unknown package selection')
    for spec in packages:
        target = output/spec['filename']
        if not valid(target, spec):
            partial = target.with_suffix('.partial')
            try:
                request = urllib.request.Request(spec['url'], headers={'User-Agent':'moss-transcribe-server-lock-fetcher'})
                with urllib.request.urlopen(request, timeout=60) as response, partial.open('wb') as f:
                    count = 0
                    while chunk := response.read(1024*1024):
                        count += len(chunk)
                        if count > spec['bytes']: raise ValueError('CUDA archive exceeds locked size')
                        f.write(chunk)
                if not valid(partial, spec): raise ValueError('CUDA archive hash/size mismatch: '+spec['name'])
                partial.replace(target)
            finally:
                partial.unlink(missing_ok=True)
        print(target.resolve())


def verify_installed():
    failures = []
    for spec in load_lock()['packages']:
        p = subprocess.run(['dpkg-query','-W','-f=${Version}',spec['name']], capture_output=True, text=True)
        if p.returncode or p.stdout.strip() != spec['version']:
            failures.append(spec['name']+' expected '+spec['version']+' got '+(p.stdout.strip() or 'missing'))
    if failures: raise ValueError('\n'.join(failures))
    nvcc = subprocess.check_output(['/usr/local/cuda-12.6/bin/nvcc','--version'], text=True)
    version = json.loads((ROOT/'build-dependencies.lock.json').read_text())['cuda_nvcc']
    if 'V'+version not in nvcc: raise ValueError('nvcc executable version mismatch')
    print(json.dumps({'ok':True,'packages':len(load_lock()['packages']),'nvcc':version}))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    sub = p.add_subparsers(dest='command', required=True)
    f = sub.add_parser('fetch')
    f.add_argument('--output', type=Path, default=ROOT/'artifacts/cuda-debs')
    f.add_argument('--package', action='append', help='Fetch only named packages; omit for the full locked toolkit')
    sub.add_parser('verify-installed')
    args = p.parse_args()
    if args.command == 'fetch': fetch(args.output, args.package)
    else: verify_installed()


if __name__ == '__main__':
    try: main()
    except (ValueError, OSError, subprocess.CalledProcessError) as e: raise SystemExit(str(e))
