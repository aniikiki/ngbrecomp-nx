"""Lift both executables into a private build tree. Do not write to the disc or the checkout."""

import hashlib
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
BASE = ROOT / 'build/switch-runtime'
GAME = ROOT / 'game_files'


def run(module, *args):
    print(f'Generating with {module}', flush=True)
    subprocess.run(
        [sys.executable, '-m', 'tools.' + module, *args],
        cwd=ROOT / 'xboxrecomp',
        check=True,
        stdout=subprocess.DEVNULL if module == 'xbe_parser' else None,
    )


def generate(arcade):
    name = 'NinjaTrilogy.xbe' if arcade else 'default.xbe'
    xbe = GAME / name
    out = BASE / ('arcade-analysis' if arcade else 'analysis')
    gen = BASE / 'arcade' if arcade else BASE / 'gen-raw'
    for stage in ('disasm', 'func_id', 'abi', 'recomp'):
        (out / stage).mkdir(parents=True, exist_ok=True)
    gen.mkdir(parents=True, exist_ok=True)
    seeds = ROOT / 'src' / ('icall_targets_trilogy.json' if arcade else 'icall_targets.json')
    run('xbe_parser', xbe, '--json', out / 'image.json')
    run(
        'disasm',
        xbe,
        '--force',
        '-o',
        out / 'disasm',
        '--analysis-json',
        out / 'image.json',
        '--seed-functions',
        seeds,
    )
    run(
        'func_id',
        xbe,
        '--functions',
        out / 'disasm/functions.json',
        '--strings',
        out / 'disasm/strings.json',
        '--xrefs',
        out / 'disasm/xrefs.json',
        '-o',
        out / 'func_id',
    )
    run(
        'abi_analysis',
        xbe,
        '--disasm-dir',
        out / 'disasm',
        '--func-id-dir',
        out / 'func_id',
        '--output-dir',
        out / 'abi',
    )
    title = 'Ninja Gaiden (NES)' if arcade else 'Ninja Gaiden Black Switch bring-up'
    manual = ['--manual-functions', ROOT / 'src/manual_functions_arcade.json'] if arcade else []
    run(
        'recomp',
        xbe,
        '--all',
        '--split',
        '250',
        '--game-name',
        title,
        *manual,
        '--disasm-dir',
        out / 'disasm',
        '--func-id-dir',
        out / 'func_id',
        '--abi-dir',
        out / 'abi',
        '-o',
        out / 'recomp',
        '--gen-dir',
        gen,
    )
    (gen / 'input.sha256').write_text(hashlib.sha256(xbe.read_bytes()).hexdigest() + '\n')
    if not arcade:
        subprocess.run([sys.executable, ROOT / 'packaging/switch/runtime/prepare.py'], check=True)


def check_disc():
    # Native bridges and training profiles are tied to this pair of executables.
    for name, expected in (
        ('default.xbe', 'df1d2af0154d771f42b77ec4df03a862417ac457ff0d39fec846c40cb55ffbda'),
        ('NinjaTrilogy.xbe', '31f8efd073abba2ac339ee44f4b13011844afc470b166f826dc12f6b79ff5621'),
    ):
        if hashlib.sha256((GAME / name).read_bytes()).hexdigest() != expected:
            raise ValueError(f'{name} does not match the supported disc ({expected})')
    archives = ''.join(f'{p.name}:{p.stat().st_size}\n' for p in sorted(GAME.glob('*.afs')))
    if (
        hashlib.sha256(archives.encode()).hexdigest()
        != '5aba210129d259a4541bfcf3fab5e0d489408425f6306e1232012daff17b41ed'
    ):
        raise ValueError('Expected 206 original AFS archives. Check their names and sizes.')


if __name__ == '__main__':
    check_disc()
    if '--check' not in sys.argv:
        generate(False)
        generate(True)
