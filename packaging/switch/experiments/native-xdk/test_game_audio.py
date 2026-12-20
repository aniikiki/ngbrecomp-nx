"""Compare output, history, register state and poll boundaries to the retained ARM code."""
from pathlib import Path
import subprocess
import tempfile

from guest_cpu import link_audio

here = Path(__file__).resolve().parent
root = here.parents[3]
core = root / 'build/switch-runtime/core-perf/opening-full-page'
runtime = root / 'packaging/switch/runtime/direct'

with tempfile.TemporaryDirectory(prefix='game-audio-') as path:
    out = Path(path)
    link = ['cc', str(core / 'recomp_0031.c.o'), str(core / 'recomp_0033.c.o')]
    link_audio(root, out, link, 'cc')
    gate = out / 'gate.o'
    subprocess.run(['cc', '-c', '-Dngb_reg_checkpoint=unused_checkpoint',
                    '-Dngb_gate_ngb_poll_due=unused_poll', here / 'test_bounds.S', '-o', gate], check=True)
    test = out / 'test'
    subprocess.run([*link, '-O2', '-no-pie', '-Wl,--gc-sections', gate, runtime / 'game_checkpoint.S',
                    here / 'test_game_audio.c', '-o', test], check=True)
    subprocess.run([test], check=True)
