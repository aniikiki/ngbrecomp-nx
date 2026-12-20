"""Exercise the actual retained ARM entry and its fused contact path."""
from pathlib import Path
import subprocess
import tempfile

from guest_cpu import link_triangle

here = Path(__file__).resolve().parent
root = here.parents[3]
core = root / 'build/switch-runtime/core-perf'
runtime = root / 'packaging/switch/runtime/direct'

with tempfile.TemporaryDirectory(prefix='ngb-triangle-') as tmp:
    out = Path(tmp)
    unit = out / 'contact.o'
    link_triangle(root, out, core / 'opening-partition-pgo/recomp_0010.c.o', unit, 'gcc')
    part = out / 'calls.o'
    subprocess.run(['ld', '-r', '--gc-sections', '-ungb_reg_sub_00142910', unit,
                    core / 'opening-full-page/recomp_0027.c.o', '-o', part], check=True)
    subprocess.run(['objcopy', '--strip-unneeded', part], check=True)
    gates = out / 'gate.o'
    subprocess.run(['cc', '-c', '-Dngb_reg_checkpoint=unused_checkpoint',
                    here / 'test_bounds.S', '-o', gates], check=True)
    exe = out / 'test'
    subprocess.run(['cc', '-no-pie', '-O2', gates, part, runtime / 'game_checkpoint.S',
                    here / 'test_triangle.c', '-lm', '-o', exe], check=True)
    subprocess.run([exe], check=True)
