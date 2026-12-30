#!/usr/bin/env python3
"""Validate the separate, game-free Bionic APK rather than the glibc release layout."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tarfile
import zipfile


def validate_payload(payload, expected_hash):
    if hashlib.sha256(payload).hexdigest() != expected_hash.strip():
        raise ValueError('Runtime payload hash mismatch')
    with tarfile.open(fileobj=io.BytesIO(payload), mode='r:gz') as archive:
        members = {m.name: m for m in archive.getmembers()}
        for name, member in members.items():
            if name.startswith('/') or '..' in Path(name).parts or member.issym() or member.islnk():
                raise ValueError(f'Unsafe runtime member: {name}')
            if name.startswith('rootfs/') or Path(name).name.lower() in {
                    'eboot.bin','eboot.elf','boot-linked.bin','content.bin','patches.bin','lossless.dll'}:
                raise ValueError(f'Unexpected game/glibc content: {name}')
            if Path(name).name in {'game.so','libbbaot.so','libgow3aot.so','compiler-input.bin'}:
                raise ValueError(f'Translated game code must never be packaged: {name}')
            if any('lsfg' in part.lower() for part in Path(name).parts):
                raise ValueError(f'Removed frame-generation component in runtime: {name}')
            if name.endswith('.pkg'):
                raise ValueError('Player PKG must never be packaged')
        required = ['runtime-manifest.json','gow3port/run-bionic.sh',
                    'gow3port/arm64/bin/gow3-probe','gow3port/arm64/bin/gow3-prepare',
                    'gow3port/arm64/bin/orbis-pkg-util','gow3port/arm64/bin/kgsl-chip-id',
                    'gow3port/arm64/lib/libgow3cpu.so','gow3port/arm64/lib/libgow3gpu.so',
                    'gow3port/arm64/lib/libgow3present.so','gow3port/arm64/lib/libc++_shared.so',
                    'gow3port/arm64/aot/libbbrecomp.so','gow3port/arm64/aot/catalog.txt',
                    'gow3port/arm64/aot/lib/libgow3cpu.so','gow3port/arm64/aot/lib/libbbcpu.so',
                    'gow3port/arm64/python/bin/python3.13',
                    'gow3port/arm64/python/lib/libpython3.13.so',
                    'gow3port/scripts/patches.py','gow3port/scripts/game_update.py',
                    'gow3port/scripts/launch_env.py','gow3port/gow3.default.ini']
        for name in required:
            if name not in members or not members[name].isfile():
                raise ValueError(f'Missing Bionic runtime file: {name}')
        for name in required:
            if '/bin/' in name or name.endswith('/libbbrecomp.so') or name.endswith('/run-bionic.sh'):
                if not members[name].mode & 0o111:
                    raise ValueError(f'Runtime executable bit missing: {name}')
        identity = json.load(archive.extractfile('runtime-manifest.json'))
        if (identity.get('schema'),identity.get('runtime_backend'),identity.get('application_id')) != (
                1,'bionic','com.wwe2k23mali.volvisionmods'):
            raise ValueError('Wrong Bionic runtime identity')
        for key, directory in [('driver', 'gen8'), ('adreno7xx_driver', 'adreno7xx')]:
            spec = identity[key]
            driver = archive.extractfile('gow3port/arm64/drivers/'+directory+'/'+spec['library']).read()
            if hashlib.sha256(driver).hexdigest() != spec['library_sha256']:
                raise ValueError('Bundled driver differs from the exact pinned build: '+directory)


# Mali test build: both PanVK packages are inside, unchanged (tools/android/bionic/fetch_panvk.sh), with the license note.
PANVK = {'PanVK-android-v3.2-universal-2a9358a.zip': '68d4eccc1442cb0bef08228c90127388e68bf6087898abc492c717b9a06ca61f',
         'Mesa-PanVK-Android-v26.3.1-795ca7ff.adpkg.zip': '0c61ef0cdd5c9314715c4a0cc34a5929dbd727ce7a30545b947577e83600b900'}


def validate_panvk(apk):
    apk.getinfo('assets/drivers/PanVK-Mesa-LICENSE-MIT.txt')
    for name, sha in PANVK.items():
        data = apk.read('assets/drivers/'+name)
        if hashlib.sha256(data).hexdigest() != sha:
            raise ValueError('PanVK package differs from the pinned one: '+name)
        with zipfile.ZipFile(io.BytesIO(data)) as package:
            meta = json.loads(package.read('meta.json'))
            library = package.read(meta['libraryName'])
            if library[:4] != b'\x7fELF' or 'panfrost' not in meta['libraryName']:
                raise ValueError('PanVK package without its Vulkan library: '+name)
        print(f'PanVK in the APK: {name} ({meta["libraryName"]}, {len(library)>>20} MB)')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('apk',type=Path)
    p.add_argument('--aapt',required=True)
    a=p.parse_args()
    badging=subprocess.check_output([a.aapt,'dump','badging',str(a.apk)],text=True)
    for expected in ["name='com.wwe2k23mali.volvisionmods'","sdkVersion:'30'","targetSdkVersion:'28'",
                     "native-code: 'arm64-v8a'","versionName='0.1.0-wwe2k23mali'"]:
        if expected not in badging:raise ValueError('APK identity mismatch: '+expected)
    with zipfile.ZipFile(a.apk) as apk:
        apk.getinfo('lib/arm64-v8a/libgow3present.so')
        validate_payload(apk.read('assets/runtime.payload'),apk.read('assets/runtime.sha256').decode())
        validate_panvk(apk)
    print('Validated separate ARM64 Bionic APK: identity, payload hash, driver pins, PanVK and game-free contents')

if __name__=='__main__':main()
