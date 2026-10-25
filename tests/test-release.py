"""Offline checks for the assets uploaded by the release workflow."""
import hashlib
import importlib.util
import json
from pathlib import Path
import struct
import tempfile
import unittest
import zipfile

spec = importlib.util.spec_from_file_location('verify_release', Path(__file__).with_name('verify-release.py'))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class ReleaseTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root / 'build/release/v1.1.8').mkdir(parents=True)
        self.package = self.root / 'build/release/v1.1.8/YaoZhuGuide-v1.1.8.zip'
        self.manifest = self.root / 'build/release/v1.1.8/YaoZhuGuide-v1.1.8.json'
        dll = bytearray(128)
        dll[:2] = b'MZ'
        struct.pack_into('<I', dll, 0x3c, 64)
        dll[64:68] = b'PE\0\0'
        struct.pack_into('<H', dll, 68, 0x8664)
        struct.pack_into('<H', dll, 86, 0x2000)
        self.dll = bytes(dll)
        self.write_package()

    def write_package(self, name='YaoZhuGuide.dll', extra=False):
        with zipfile.ZipFile(self.package, 'w') as archive:
            archive.writestr(name, self.dll)
            if extra:
                archive.writestr('profile/Cookies', b'must never ship')
        self.metadata = dict(version='1.1.8', signature='EA4022D7', provider=2, updateLink=module.REPOSITORY,
                             dllSha256=hashlib.sha256(self.dll).hexdigest(), zipSha256=hashlib.sha256(self.package.read_bytes()).hexdigest())
        self.manifest.write_text(json.dumps(self.metadata))

    def validate(self):
        return module.validate_release(self.root, 'v1.1.8')

    def test_exact_dll_is_extracted(self):
        self.assertEqual(self.validate().read_bytes(), self.dll)

    def test_wrong_tag_or_provider_is_rejected(self):
        for key, value in [('version', '1.1.7'), ('provider', 0), ('updateLink', 'https://example.com/other')]:
            with self.subTest(key=key):
                self.write_package()
                self.metadata[key] = value
                self.manifest.write_text(json.dumps(self.metadata))
                with self.assertRaises(ValueError):
                    self.validate()

    def test_tampered_zip_or_dll_is_rejected(self):
        self.metadata['dllSha256'] = '0' * 64
        self.manifest.write_text(json.dumps(self.metadata))
        with self.assertRaisesRegex(ValueError, 'DLL checksum'):
            self.validate()
        self.write_package()
        self.package.write_bytes(self.package.read_bytes() + b'tampered')
        with self.assertRaisesRegex(ValueError, 'ZIP checksum'):
            self.validate()

    def test_extra_files_and_paths_are_rejected(self):
        for name, extra in [('YaoZhuGuide.dll', True), ('../YaoZhuGuide.dll', False)]:
            self.write_package(name, extra)
            with self.assertRaises(ValueError):
                self.validate()

    def test_wrong_binary_is_rejected(self):
        for machine in [b'not a dll', self.dll[:68] + b'\x4c\x01' + self.dll[70:]]:
            self.dll = machine
            self.write_package()
            with self.assertRaises(ValueError):
                self.validate()

    def test_prerelease_tag_is_rejected(self):
        with self.assertRaises(ValueError):
            module.validate_release(self.root, 'v1.1.8-beta')


if __name__ == '__main__':
    unittest.main()
