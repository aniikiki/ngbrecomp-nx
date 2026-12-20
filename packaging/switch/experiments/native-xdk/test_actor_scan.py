"""Run the full three-pass actor search with and without the ARM scan macro."""
from pathlib import Path
import subprocess
import tempfile

from guest_cpu import prepare_contacts

here = Path(__file__).resolve().parent
root = here.parents[3]
runtime = root / 'packaging/switch/runtime/direct'
retained = root / 'build/switch-runtime/core-perf/native-material-pgo'
source = (retained / 'recomp_0010.c.gated.s').read_text()
updated = prepare_contacts(source, runtime)
entry = 'ngb_reg_sub_00149CB0'

with tempfile.TemporaryDirectory(prefix='ngb-actor-') as tmp:
    out = Path(tmp)
    objects = []
    for name, text in [('original', source), ('native', updated)]:
        start = text.index(entry + ':\n')
        end = text.index('\n', text.index('\t.size\t' + entry + ',', start))
        body = text[start:end].replace(entry, name)
        path = out / (name + '.s')
        macros = (runtime / 'actor_scan.S').read_text() if name == 'native' else ''
        path.write_text(macros + '\n.section .text.hot.sub_00149CB0,"ax",%progbits\n'
                        + '.global ' + name + '\n' + body + '\n')
        objects.append(path.with_suffix('.o'))
        subprocess.run(['cc', '-c', path, '-o', objects[-1]], check=True)
    gate = out / 'gate.o'
    subprocess.run(['cc', '-c', '-Dngb_gate_ngb_poll_due=unused_due',
                    here / 'test_bounds.S', '-o', gate], check=True)
    exe = out / 'test'
    subprocess.run(['cc', '-O2', '-no-pie', gate, *objects, here / 'test_actor_scan.c',
                    '-o', exe], check=True)
    subprocess.run([exe], check=True)
