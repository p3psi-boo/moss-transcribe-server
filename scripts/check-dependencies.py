#!/usr/bin/env python3
"""Offline lock consistency checks; run uv lock --check and Nix eval separately."""
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import sys
import tomllib

ROOT = Path(__file__).resolve().parents[1]


def load(name): return json.loads((ROOT/name).read_text())


def main():
    flake, versions, models = map(load, ('flake.lock','build-dependencies.lock.json','models.lock.json'))
    nodes = flake['nodes']; inputs = nodes[flake['root']]['inputs']
    assert nodes[inputs['nixpkgs']]['locked']['rev'] == versions['nixpkgs'], 'nixpkgs version manifest drift'
    assert nodes[inputs['ggml-src']]['locked']['rev'] == models['ggml'], 'ggml lock drift'
    for name in ('nixpkgs','ggml-src'):
        locked = nodes[inputs[name]]['locked']
        assert re.fullmatch('[0-9a-f]{40}', locked['rev']) and locked['narHash'].startswith('sha256-')
    for spec in load('third_party/http/sources.json'):
        assert hashlib.sha256((ROOT/'third_party/http'/spec['file']).read_bytes()).hexdigest() == spec['sha256'], 'vendored header drift'
    uv = tomllib.loads((ROOT/'uv.lock').read_text())
    project = next(p for p in uv['package'] if p['name'] == 'moss-transcribe-server-tools')
    assert not project.get('dependencies'), 'Python must not become a serving runtime dependency'
    assert (ROOT/'.python-version').read_text().strip() == versions['python'], 'Python interpreter drift'
    for package in uv['package']:
        if 'registry' not in package['source']: continue
        assert package['source']['registry'] in ('https://pypi.org/simple','https://download.pytorch.org/whl/cpu'), 'unreviewed Python registry'
        assert package.get('version'), 'unversioned Python dependency'
        artifacts = package.get('wheels', []) + ([package['sdist']] if package.get('sdist') else [])
        assert artifacts and all(re.fullmatch('sha256:[0-9a-f]{64}', a['hash']) for a in artifacts), 'unhashed Python artifact'
        assert not package['name'].startswith('nvidia-'), 'tooling must not install a CUDA PyTorch stack'
    spec = importlib.util.spec_from_file_location('cuda_toolchain', ROOT/'scripts/cuda-toolchain.py')
    helper = importlib.util.module_from_spec(spec); spec.loader.exec_module(helper)
    cuda = helper.load_lock()
    packages = {p['name']:p for p in cuda['packages']}
    for name, expected in (
        ('cuda-nvcc-12-6',versions['cuda_nvcc']),
        ('cuda-cudart-12-6',versions['cuda_cudart']),
        ('cuda-cccl-12-6',versions['cuda_cccl']),
        ('libcublas-12-6',versions['libcublas']),
    ):
        assert packages[name]['version'].split('-')[0] == expected, 'Nix/Debian CUDA version drift'
    for package in packages.values():
        # Every NVIDIA dependency group must have at least one pinned alternative.
        for group in package['depends'].split(','):
            choices = [s.strip().split(' ',1)[0] for s in group.split('|')]
            if any(n.startswith(('cuda-', 'libcublas')) for n in choices):
                assert any(n in packages for n in choices), 'incomplete CUDA dependency closure'
    print(json.dumps({'ok':True,'python_packages':len(uv['package'])-1,'cuda_packages':len(packages),'nixpkgs':versions['nixpkgs']}))


if __name__ == '__main__':
    try: main()
    except (AssertionError, ValueError, KeyError) as e: sys.exit(str(e))
