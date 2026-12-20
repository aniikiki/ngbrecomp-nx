"""Compare actor and effect table operations against their retained ARM entry points."""
from pathlib import Path
import subprocess
import tempfile

here = Path(__file__).resolve().parent
root = here.parents[3]
core = root / 'build/switch-runtime/core-perf'
runtime = root / 'packaging/switch/runtime/direct'
entries = ('0003C3D0', '00015F10', '002E5820')
units = [core / folder / f'recomp_{unit:04}.c.o' for unit, folder in (
    (2, 'opening-partition-pgo'), (0, 'opening-full-page'), (26, 'opening-compact-loops'))]


with tempfile.TemporaryDirectory(prefix='table-') as path:
    out = Path(path)

    def run(*cmd):
        subprocess.run(cmd, cwd=out, check=True)

    sections = ['.text.trap', '.text.hot.ngb_guest_block_poll', '.text.ngb_guest_block_poll']
    for entry in entries:
        sections.extend('.text.' + middle + 'sub_' + entry for middle in ('', 'hot.', 'unlikely.'))
    (out / 'select.ld').write_text('SECTIONS { .text : { *(' + ' '.join(sections) + ') } /DISCARD/ : { *(*) } }')
    run('objcopy', '--weaken-symbol=ngb_reg_sub_0001BE80', units[1], 'orig.o')
    units[1] = 'orig.o'
    (out / 'missing.S').write_text('.section .text.trap,"ax"\n.global ngb_reg_sub_0001BE80\nngb_reg_sub_0001BE80:\n brk #0\n')
    run('cc', '-c', 'missing.S', '-o', 'missing.o')
    run('ld', '-r', '-T', 'select.ld', *units, 'missing.o', '-o', 'retained.o')
    run('objcopy', '--strip-unneeded', *['--redefine-sym=ngb_reg_sub_' + k + '=ngb_original_' + k
                                       for k in entries], 'retained.o', 'reference.o')
    gates = (here / 'test_bounds.S').read_text().replace('ngb_reg_checkpoint', 'unused_checkpoint')
    gates = gates.replace('ngb_gate_ngb_poll_due:\n    ret', '''ngb_gate_ngb_poll_due:
    adrp x1, due
    ldr w2, [x1, :lo12:due]
    add w2, w0, w2, lsl 5
    str w2, [x1, :lo12:due]
    ret''')
    assert 'str w2, [x1, :lo12:due]' in gates
    undef = subprocess.check_output(['nm', '-u', out / 'reference.o'], text=True)
    for name in sorted({row.split()[-1] for row in undef.splitlines() if row.strip()}):
        if name.startswith(('ngb_reg_sub_', 'recomp_', 'ngb_gate_indirect')):
            gates += f'\n.text\n.global {name}\n{name}:\n    brk #0\n'
    (out / 'gates.S').write_text(gates)
    run('cc', '-O3', '-ffp-contract=off', '-ffunction-sections', '-fno-strict-aliasing',
        '-I', runtime.parent, '-I', root / 'build/switch-runtime/gen',
        '-c', runtime / 'game_checks.c', '-o', 'checks.o')
    run('cc', '-O2', '-no-pie', '-Wl,--gc-sections', here / 'test_actor_table.c',
        'reference.o', 'checks.o', 'gates.S', runtime / 'game_checkpoint.S', '-lm', '-o', 'test')
    run('./test')
