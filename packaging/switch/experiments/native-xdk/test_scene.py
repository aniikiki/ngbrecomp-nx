"""Run the native model, pass ordering, emitter and archive-lifetime contracts."""
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix='ngb-scene-test-') as tmp:
    for compiler, std, name in [('clang', 'gnu11', 'test_scene.c'),
                                ('clang++', 'c++20', 'test_scene_assets.cpp')]:
        binary = Path(tmp) / Path(name).stem
        subprocess.run([compiler, '-std=' + std, '-O2', '-fno-strict-aliasing',
                        '-ffp-contract=off', '-fsanitize=address,undefined',
                        here / name, '-lm', '-o', binary], check=True)
        subprocess.run([binary], check=True)
