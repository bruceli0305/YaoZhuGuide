"""Validate a local release and extract the exact DLL Nexus will download. No network."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
import zipfile

REPOSITORY = 'https://github.com/bruceli0305/YaoZhuGuide'


def validate_release(root: Path, tag: str) -> Path:
    if not re.fullmatch(r'v\d+\.\d+\.\d+', tag):
        raise ValueError('Expected a stable vMAJOR.MINOR.PATCH tag')
    version = tag[1:]
    output = root / 'build' / 'release' / tag
    package = output / f'YaoZhuGuide-{tag}.zip'
    manifest = json.loads((output / f'YaoZhuGuide-{tag}.json').read_text(encoding='utf-8'))
    for key, expected in [('version', version), ('signature', 'EA4022D7'), ('provider', 2), ('updateLink', REPOSITORY)]:
        if manifest.get(key) != expected:
            raise ValueError(f'Release manifest mismatch: {key}')
    if hashlib.sha256(package.read_bytes()).hexdigest() != manifest.get('zipSha256'):
        raise ValueError('ZIP checksum mismatch')
    with zipfile.ZipFile(package) as archive:
        entries = archive.infolist()
        if len(entries) != 1 or entries[0].filename != 'YaoZhuGuide.dll':
            raise ValueError('Package must contain only the root YaoZhuGuide.dll')
        entry = entries[0]
        if entry.flag_bits & 1 or entry.file_size > 16 * 1024 * 1024 or (entry.external_attr >> 16) & 0o170000 == 0o120000:
            raise ValueError('Invalid DLL archive entry')
        dll = archive.read(entry)
    if hashlib.sha256(dll).hexdigest() != manifest.get('dllSha256'):
        raise ValueError('DLL checksum mismatch')
    if len(dll) < 64 or dll[:2] != b'MZ':
        raise ValueError('Expected a Windows DLL')
    pe = struct.unpack_from('<I', dll, 0x3c)[0]
    if pe + 24 > len(dll) or dll[pe:pe + 4] != b'PE\0\0':
        raise ValueError('Invalid PE header')
    if struct.unpack_from('<H', dll, pe + 4)[0] != 0x8664 or not struct.unpack_from('<H', dll, pe + 22)[0] & 0x2000:
        raise ValueError('Expected an x64 DLL')
    output.mkdir(parents=True, exist_ok=True)
    target = output / 'YaoZhuGuide.dll'
    target.write_bytes(dll)
    (output / 'SHA256SUMS.txt').write_text(f'{manifest["dllSha256"]}  YaoZhuGuide.dll\n', encoding='ascii')
    return target


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--tag', required=True)
    args = parser.parse_args()
    print(f'PASS: release package and Nexus DLL: {validate_release(Path(__file__).resolve().parents[1], args.tag)}')
