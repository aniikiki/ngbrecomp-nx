"""Differential checks for early returns, using the retained AArch64 code."""
from pathlib import Path
import subprocess
import tempfile

from guest_cpu import link_checks, link_rule_loops

here = Path(__file__).resolve().parent
root = here.parents[3]
core = root / 'build/switch-runtime/core-perf'
runtime = root / 'packaging/switch/runtime/direct'


def callers(out, source, patched, actor):
    """Extract both versions of the actual loop, with one common test gate."""
    if actor:
        name, address = 'actor', 0x3a0
        code = '*(.text.hot.sub_0003B1E0) *(.text.unlikely.sub_0003B1E0)'
    else:
        name, address = 'ten', 0x894
        code = '*(.text.sub_00193240)'
    script = out / (name + '.ld')
    script.write_text('SECTIONS { .text : { ' + code + ' *(.text.hot.ngb_guest_block_poll '
                      '.text.ngb_guest_block_poll .text.traps) } /DISCARD/ : { *(*) } }')
    for mode, obj in [('base', source), ('fast', patched)]:
        tag = name + '_' + mode
        part = out / (tag + '.o')
        inputs = [obj]
        if actor:
            # Supply test stubs for the other definitions in this same unit.
            weak = out / 'weak.o'
            subprocess.run(['objcopy', '--weaken', '--strip-symbol=ngb_original_rule', obj, weak], check=True)
            inputs = [weak, out / 'traps.o']
        subprocess.run(['ld', '-r', '-T', script, *inputs, '-o', part], check=True)
        entry = f'start_{tag}=.text:{address},global,function'
        subprocess.run(['objcopy', '--strip-unneeded', '--localize-symbols=' + str(out / 'private'),
                        '--add-symbol', entry, part], check=True)
        yield part


with tempfile.TemporaryDirectory(prefix='ngb-checks-') as tmp:
    out = Path(tmp)
    link = ['cc', str(core / 'opening-partition-pgo/recomp_0002.c.o'),
            str(core / 'opening-compact-loops/recomp_0026.c.o')]
    actor = Path(link[1])
    group = core / 'opening-full-page/recomp_0013.c.o'
    replacements = link_checks(root, out, link, 'cc')
    # Keep the complete functions including the cold sections. Trap calls
    # to other guest routines outside this test's domain.
    sections = ['.text.hot.ngb_guest_block_poll', '.text.sub_002E4470']
    sections += [f'.text.{part}.sub_{addr}' for part in ('hot', 'unlikely')
                 for addr in ('0003AE90', '0003B420')]
    script = out / 'select.ld'
    script.write_text('SECTIONS { .text : { *(' + ' '.join(sections) + ') } /DISCARD/ : { *(*) } }')
    reference = out / 'reference.o'
    subprocess.run(['ld', '-r', '-T', script, *link[2:], '-o', reference], check=True)
    subprocess.run(['objcopy', '--strip-unneeded', reference], check=True)
    link.append(str(group))
    link_rule_loops(out, link, 'cc', replacements)
    loops = here / 'test_rule_loops.S'
    subprocess.run(['cc', '-DRULE_TRAPS', '-c', loops, '-o', out / 'traps.o'], check=True)
    (out / 'private').write_text(''.join('ngb_reg_sub_' + a + '\n' for a in
                                       ('0003B1E0', '0003B420', '0003B620', '0003C3D0', '00193240')))
    parts = [reference, *callers(out, actor, replacements[actor], True),
             *callers(out, group, replacements[group], False)]
    undef = subprocess.check_output(['nm', '-u', *parts], text=True)
    gates = (here / 'test_bounds.S').read_text().replace('ngb_reg_checkpoint', 'unused_checkpoint')
    gates = gates.replace('ngb_gate_ngb_poll_due:\n    ret', '''ngb_gate_ngb_poll_due:
    adrp x1, due
    ldr w2, [x1, :lo12:due]
    add w2, w0, w2, lsl 5
    str w2, [x1, :lo12:due]
    ret''')
    assert 'str w2, [x1, :lo12:due]' in gates
    gates += '\n.text\n'
    for name in sorted({row.split()[-1] for row in undef.splitlines() if row.strip()}):
        if name in ('ngb_reg_sub_0003B420', 'ngb_reg_sub_0003C3D0'):
            continue
        if name.startswith(('ngb_reg_sub_', 'recomp_', 'ngb_gate_indirect')):
            gates += f'.global {name}\n{name}:\n    brk #0\n'
    # The table helpers have a separate test with their retained originals.
    for entry in ('0003C3D0', '00015F10', '002E5820'):
        gates += f'.global ngb_original_{entry}\nngb_original_{entry}:\n    brk #0\n'
    (out / 'gates.S').write_text(gates)
    binary = out / 'test'
    subprocess.run(['cc', '-no-pie', '-O2', *parts, loops, link[1], out / 'gates.S',
                    here / 'test_game_checks.c', runtime / 'game_checkpoint.S', '-o', binary], check=True)
    subprocess.run([binary], check=True)
