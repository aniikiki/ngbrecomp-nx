"""Headless arcade regression, with the user's own unpacked disc. No save I/O."""
from pathlib import Path
import os
import subprocess as sp
import tempfile

from arcade import extract

here = Path(__file__).resolve().parent
root = here.parents[3]
src = root / 'packaging/switch/runtime/arcade'
with tempfile.TemporaryDirectory(prefix='ngb-arcade-') as tmp:
    out = Path(tmp)
    parts = extract(root, out)
    test = out / 'test'
    sp.run([os.getenv('CC', 'cc'), '-O2', '-std=gnu11', '-fno-strict-aliasing', '-fwrapv',
            '-I', src, '-I', src.parent, '-I', out, *parts, src / 'machine.c', src / 'player.c',
            here / 'test_arcade.c', '-lm', '-o', test], check=True)
    sp.run([test, root / 'game_files'], cwd=out, check=True, timeout=120)
