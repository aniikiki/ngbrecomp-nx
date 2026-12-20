"""Optional GCC training for the private ARM64 replay.

Start with build.py guest and build.py host. Bind a new, empty scratch
directory over core-perf/native-xdk/guarded for both instrument (devkit)
and link (Linux). Keep that binding writable in the isolated host replay.
This keeps the compiler input path identical to the uninstrumented build
without replacing any player objects. Use the usual local replay inputs.

After a successful replay, unmount the scratch directory. Run collect in
the devkit container with the raw profile directory as its argument. Rebuild
guest, host and the player normally. Only the counts influence the build.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

from guarded_guest import PARTS, compile_guest

ROOT = Path('/work')
BASE = ROOT / 'build/switch-runtime'
OUT = BASE / 'core-perf/native-xdk'
GUEST = OUT / 'guarded'
CC = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc'


def instrument():
    if not GUEST.is_dir() or any(GUEST.iterdir()):
        raise ValueError('Bind an empty training directory over ' + str(GUEST))
    intercepted = json.loads((OUT / 'intercepted.json').read_text())
    compile_guest(ROOT, GUEST, ROOT / 'packaging/switch/runtime/direct', intercepted, instrument=True)
    archive = subprocess.check_output([CC, '-print-file-name=libgcov.a'], text=True).strip()
    shutil.copyfile(archive, GUEST / 'gcov.a')
    raw = GUEST / 'profiles' / GUEST.relative_to('/')
    raw.mkdir(exist_ok=True, parents=True)
    print('Raw count directory in the scratch mount:', raw.relative_to(GUEST))


def link():
    if (GUEST / 'guarded.json').exists() or not (GUEST / 'gcov.a').is_file():
        raise ValueError('Use the scratch directory from instrument')
    cmd = json.loads((OUT / 'link.json').read_text())
    for i in range(PARTS):
        if cmd.count(str(GUEST / f'recomp_{i:04}.c.o')) != 1:
            raise ValueError('Expected the normal native host link with all guest groups')
    emitter = GUEST / 'emit.o'
    subprocess.run(['cc', '-O2', '-c', ROOT / 'packaging/switch/perf/emit.c', '-o', emitter], check=True)
    cmd.insert(1, str(emitter))
    cmd.append(str(GUEST / 'gcov.a'))
    cmd[cmd.index('-o') + 1] = str(GUEST / 'train-replay')
    subprocess.run(cmd, cwd=BASE / 'host', check=True)


def collect(folder, dest):
    if dest.exists():
        raise FileExistsError(f'Refusing to overwrite existing counts in {dest}')
    summary = struct.pack('<I', 0xa1000000)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        for i in range(PARTS):
            name = f'recomp_{i:04}.c.native.gcda'
            data = (folder / name).read_bytes()
            if len(data) < 20 or data[:4] != b'adcg' or data[16:20] == summary:
                raise ValueError(f'Expected a raw GCC counter stream in {name}')
            path = Path(tmp) / name
            encoded = os.fsencode(path) + b'\0'
            stream = struct.pack('<I', 0x6763666e) + data[4:8] + struct.pack('<I', len(encoded)) + encoded + data
            subprocess.run([CC.replace('gcc', 'gcov-tool'), 'merge-stream'], input=stream, check=True)
            merged = path.read_bytes()
            if merged[:16] != data[:16] or merged[16:20] != summary or merged[32:] != data[16:]:
                raise ValueError(f'Unexpected merged profile in {name}')
        Path(tmp).rename(dest)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='mode', required=True)
    sub.add_parser('instrument')
    sub.add_parser('link')
    sub.add_parser('collect').add_argument('raw', type=Path)
    args = parser.parse_args()
    if args.mode == 'instrument':
        instrument()
    elif args.mode == 'link':
        link()
    else:
        collect(args.raw, OUT / 'guarded-samples')
