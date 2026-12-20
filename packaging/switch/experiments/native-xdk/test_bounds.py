"""Compare both AArch64 implementations of the model bounds call in the Linux replay build."""
from pathlib import Path
import shlex
import subprocess
import tempfile

from scene_guest import prepare_bounds

here = Path(__file__).resolve().parent
root = here.parents[3]
runtime = root / 'packaging/switch/runtime'
build = root / 'build/switch-runtime'
core = build / 'core-perf'
source = (core / 'native-material-pgo/recomp_0016.c.gated.s').read_text()
start = source.index('\t.section\t.text.unlikely.sub_001CB730,')
end = source.index('\n', source.index('\t.size\tsub_001CB730.cold,', start))
reference = source[start:end] + '\n'
commands = subprocess.check_output(['ninja', '-t', 'commands', 'ngb-runtime-test'], cwd=build / 'host', text=True)
hooks = next(shlex.split(cmd) for cmd in commands.splitlines() if cmd.endswith('/direct/hooks.c'))

with tempfile.TemporaryDirectory(prefix='ngb-bounds-') as tmp:
    out = Path(tmp)
    for label, code in [('reference', reference), ('native', prepare_bounds(reference, runtime / 'direct'))]:
        assembly = out / (label + '.s')
        assembly.write_text(code.replace('ngb_reg_sub_001CB730', label + '_bounds'))
        subprocess.run(['cc', '-c', assembly, '-o', out / (label + '.o')], check=True)
    hooks[1:1] = ['-DNGB_NATIVE_XDK', '-include', str(runtime / 'switch_guest_regs.h'),
                  '-ffunction-sections', '-fdata-sections']
    hooks[hooks.index('-MF') + 1] = str(out / 'hooks.d')
    hooks[hooks.index('-o') + 1] = str(out / 'hooks.o')
    subprocess.run(hooks, cwd=build / 'host', check=True)
    binary = out / 'test-bounds'
    subprocess.run(['cc', '-O2', '-no-pie', '-Wl,--gc-sections', here / 'test_bounds.c',
                    here / 'test_bounds.S', out / 'reference.o', out / 'native.o', out / 'hooks.o',
                    core / 'opening-full-page/recomp_0000.c.o', '-lm', '-o', binary], check=True)
    subprocess.run([binary], check=True)
