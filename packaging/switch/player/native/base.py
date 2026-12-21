"""Rebuild all register guests, including the five PGO units, from lifted C."""

from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import gzip
import hashlib
import json

import pages
from registers import BASE, RUNTIME, JOBS, UNITS, assemble, compile_unit, entry, gates, headers, public_symbols

PLAYER = BASE / 'player'
PAGE = PLAYER / 'base'
NATIVE = PLAYER / 'native'
# GCC 15 derives the local inline function IDs from the original compilation
# paths. Both directories are created in an empty per-build /work/build mount.
PGO = BASE / 'core-perf/opening-retained-pgo'
GUARDED = BASE / 'core-perf/native-xdk/guarded'
SEED = BASE / 'materials'
INPUTS = Path(__file__).resolve().parents[1] / 'inputs'
PROFILED = {2, 10, 16, 28, 29}
COMPACT = {2, 10, 16, 26, 39}
LOOPS = [
    '-O3',
    '-fno-peel-loops',
    '-fno-loop-unroll-and-jam',
    '--param=max-completely-peel-times=0',
    '-ffp-contract=off',
    '-fno-fast-math',
    '-fno-optimize-sibling-calls',
]


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def unpack():
    from material_cache import compatibility, records

    manifest = json.loads((INPUTS / 'manifest.json').read_text())
    if manifest['epoch'] != compatibility()['epoch']:
        raise ValueError('Material seed and renderer versions differ')

    def restore(group, name, directory):
        key = group + '/' + name
        data = gzip.decompress((INPUTS / (key + '.gz')).read_bytes())
        if hashlib.sha256(data).hexdigest() != manifest['sha256'][key]:
            raise ValueError(f'Unexpected input hash for {key}')
        directory.mkdir(parents=True, exist_ok=True)
        (directory / name).write_bytes(data)

    for n in PROFILED:
        restore('base', UNITS[n] + '.native.gcda', PGO / 'profiles' / PGO.relative_to('/'))
    for n in range(5):
        restore('guarded', UNITS[n] + '.native.gcda', GUARDED.parent / 'guarded-samples')
    for kind in ('recipes', 'spirv'):
        name = 'materials.' + kind
        restore('materials', name, SEED)
        count = sum(1 for _ in records(SEED / name, kind == 'spirv'))
        print(f'Validated {count} material {kind} records', flush=True)
    (SEED / 'manifest.json').write_text(
        json.dumps(
            dict(
                epoch=manifest['epoch'],
                recipe_sha256=digest(SEED / 'materials.recipes'),
                spirv_sha256=digest(SEED / 'materials.spirv'),
            )
        )
    )


def build_unit(n):
    name = UNITS[n]
    out = PGO if n in PROFILED else PAGE
    # Match the control flow used for training. Player dispatch replaces the
    # old walk bodies and the inline PGO hooks strip their counters before link.
    flags = ['-DRECOMP_WALK=RECOMP_SPIN']
    if n == 29:
        flags.append('-DNGB_TRAINED_MATRIX')
    if n == 39:
        # The 1.01 x87 fallback at 0037A5C5 used 2^30. Keep the 2^60 limit
        # in the native wrapper and all other units. Profiled units also need
        # the unmodified declaration locations in the shared header.
        fallback = out / 'x87'
        fallback.mkdir(exist_ok=True)
        math = (RUNTIME / 'arm_math.h').read_text()
        bound = 'vdupq_n_u32(187u << 23)'
        if math.count(bound) != 1:
            raise ValueError('Review the x87 fallback bound')
        (fallback / 'arm_math.h').write_text(math.replace(bound, 'vdupq_n_u32(157u << 23)'))
        flags.extend(['-iquote', str(fallback)])
    if n in COMPACT:
        flags.extend(LOOPS)
    compile_unit(out, name, flags, profile=n in PROFILED)
    targets = assemble(out, out / (name + '.s'))
    (out / (name + '.s')).unlink()
    if n not in (10, 16, 28):
        (out / (name + '.gated.s')).unlink()
    obj = out / (name + '.o')
    print(f'Built {name} {digest(obj)}', flush=True)
    return obj, targets


def build():
    unpack()
    PAGE.mkdir(parents=True, exist_ok=True)
    NATIVE.mkdir(exist_ok=True)
    pages.prepare(RUNTIME, PAGE)
    for directory in (PAGE, PGO):
        headers(directory, (PAGE / 'template.h').read_text())
    public_symbols()
    entry(PAGE)
    with ThreadPoolExecutor(JOBS) as pool:
        results = list(pool.map(build_unit, range(len(UNITS))))
    gates(PAGE, set().union(*(t for _, t in results)))
    (NATIVE / 'inputs.txt').write_text(
        ''.join(f'{digest(obj)} {obj.relative_to(BASE)}\n' for obj, _ in results)
    )


if __name__ == '__main__':
    build()
