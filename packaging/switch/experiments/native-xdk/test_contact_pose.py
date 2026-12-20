"""Compare the patched ARM contact loop with its retained implementation."""
from pathlib import Path
import subprocess
import tempfile

from guest_cpu import compile_cpu, prepare_pose

here = Path(__file__).resolve().parent
root = here.parents[3]
core = root / 'build/switch-runtime/core-perf/native-xdk'
runtime = root / 'packaging/switch/runtime/direct'
source = (core / 'recomp_0009.c.gated.s').read_text()
entry = 'ngb_reg_sub_0013D330'

with tempfile.TemporaryDirectory(prefix='ngb-pose-') as tmp:
    out = Path(tmp)
    objects = []
    for name, code in [('original', source), ('candidate', prepare_pose(source))]:
        begin = code.index(entry + ':\n')
        end = code.index('\n', code.index('\t.size\t' + entry + ',', begin))
        body = code[begin:end].replace(entry, name)
        path = out / (name + '.s')
        path.write_text('.text\n.global ' + name + '\n' + body + '\n')
        objects.append(path.with_suffix('.o'))
        subprocess.run(['cc', '-c', path, '-o', objects[-1]], check=True)
    objects.append(compile_cpu(root, out, 'cc', 'contact_pose'))
    calls = out / 'calls.o'
    subprocess.run(['ld', '-r', '--gc-sections', '-ungb_reg_sub_00140AF0', '-ungb_reg_sub_003059A0',
                    '-ungb_reg_sub_00328232', *(core / f'recomp_{n:04}.c.o' for n in (10, 28, 29)),
                    '-o', calls], check=True)
    subprocess.run(['objcopy', '--strip-unneeded', calls], check=True)
    stubs = (here / 'test_bounds.S').read_text().replace('ngb_reg_checkpoint', 'unused_checkpoint')
    # Save the scheduler argument, guest stack and current row without a C call.
    marker = 'ngb_gate_ngb_poll_due:\n    ret'
    assert stubs.count(marker) == 1
    stubs = stubs.replace(marker, """ngb_gate_ngb_poll_due:
    adrp x16, next_delivery
    ldr x17, [x16, :lo12:next_delivery]
    adrp x1, delivery_end
    ldr x1, [x1, :lo12:delivery_end]
    cmp x17, x1
    b.hs 1f
    str x0, [x17]
    stp w22, w23, [x17, 8]
    add x17, x17, #16
    str x17, [x16, :lo12:next_delivery]
    ret
1:  brk #0""")
    # Test inputs all miss the outer box. Trap if any of them enter the
    # inner contact tree, make an indirect call or reach a different helper.
    missing = subprocess.check_output(['nm', '-u', calls], text=True).splitlines()
    names = {line.split()[-1] for line in missing}
    for name in sorted(names | {'ngb_reg_sub_0013DC10', 'ngb_reg_sub_0013DE30'}):
        if name.startswith(('ngb_reg_sub_', 'recomp_', 'ngb_gate_indirect')):
            stubs += f'\n.text\n.global {name}\n{name}:\n    brk #0\n'
    (out / 'stubs.S').write_text(stubs)
    exe = out / 'test'
    subprocess.run(['cc', '-no-pie', '-O2', *objects, calls, out / 'stubs.S',
                    runtime / 'game_product.S', '-Wl,--wrap=ngb_reg_sub_00328232',
                    runtime / 'game_checkpoint.S', here / 'test_contact_pose.c',
                    '-lm', '-o', exe], check=True)
    subprocess.run([exe], check=True)
