"""Offline tests of the CUDA archive lock/fetcher; never install system packages."""
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('cuda_toolchain', ROOT/'scripts/cuda-toolchain.py')
cuda = importlib.util.module_from_spec(spec)
spec.loader.exec_module(cuda)


class CudaLockTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.data = b'locked archive fixture'
        self.package = dict(name='cuda-nvcc-12-6', version='12.6.85-1',
                            bytes=len(self.data), sha256=hashlib.sha256(self.data).hexdigest(),
                            filename='cuda-nvcc-12-6_12.6.85-1_amd64.deb',
                            url='https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/cuda-nvcc-12-6_12.6.85-1_amd64.deb')
        self.save()
        self.original_root = cuda.ROOT
        cuda.ROOT = self.root

    def tearDown(self):
        cuda.ROOT = self.original_root
        self.tmp.cleanup()

    def save(self):
        (self.root/'cuda.lock.json').write_text(json.dumps({'packages':[self.package]}))
        (self.root/'build-dependencies.lock.json').write_text(json.dumps({'cuda_nvcc':'12.6.85'}))

    def test_fetch_checks_hash_and_size(self):
        with patch.object(cuda.urllib.request, 'urlopen', return_value=io.BytesIO(self.data)):
            cuda.fetch(self.root/'cache', None)
        self.assertTrue(cuda.valid(self.root/'cache'/self.package['filename'], self.package))

    def test_valid_cache_avoids_network(self):
        out = self.root/'cache'; out.mkdir()
        (out/self.package['filename']).write_bytes(self.data)
        with patch.object(cuda.urllib.request, 'urlopen', side_effect=AssertionError('network')):
            cuda.fetch(out, None)

    def test_hash_mismatch_is_not_published(self):
        with patch.object(cuda.urllib.request, 'urlopen', return_value=io.BytesIO(b'x'*len(self.data))):
            with self.assertRaises(ValueError): cuda.fetch(self.root/'cache', None)
        self.assertEqual(list((self.root/'cache').iterdir()), [])

    def test_oversize_is_not_published(self):
        with patch.object(cuda.urllib.request, 'urlopen', return_value=io.BytesIO(self.data+b'x')):
            with self.assertRaises(ValueError): cuda.fetch(self.root/'cache', None)
        self.assertEqual(list((self.root/'cache').iterdir()), [])

    def test_origin_and_filename_validation(self):
        self.package['url'] = 'https://example.invalid/archive.deb'; self.save()
        with self.assertRaises(ValueError): cuda.load_lock()
        self.package['url'] = 'https://developer.download.nvidia.com/compute/cuda/repos/ubuntu2404/x86_64/archive.deb'
        self.package['filename'] = '../archive.deb'; self.save()
        with self.assertRaises(ValueError): cuda.load_lock()

    def test_installed_version_drift(self):
        class Result:
            returncode = 0
            stdout = '12.6.99-1'
        with patch.object(cuda.subprocess, 'run', return_value=Result()):
            with self.assertRaises(ValueError): cuda.verify_installed()


if __name__ == '__main__': unittest.main()
