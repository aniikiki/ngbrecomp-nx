"""Differential test against the retained ARM guest. Run in the Linux replay image."""
from pathlib import Path
import re
import subprocess
import tempfile

from guest_cpu import compile_cpu, prepare_contacts, prepare_lights, prepare_matrices, prepare_model_pool

here = Path(__file__).resolve().parent
root = here.parents[3]
core = root / 'build/switch-runtime/core-perf'
runtime = root / 'packaging/switch/runtime/direct'
source = (core / 'native-material-pgo/recomp_0028.c.gated.s').read_text()
reference = ''
for address in ('00305950', '003059A0', '003066B0'):
    begin = source.index('\t.section\t.text.unlikely.sub_' + address + ',')
    end = source.index('\n', source.index('\t.size\tsub_' + address + '.cold,', begin))
    reference += source[begin:end] + '\n'
with tempfile.TemporaryDirectory(prefix='ngb-model-') as tmp:
    out = Path(tmp)
    contacts = (core / 'native-material-pgo/recomp_0010.c.gated.s').read_text()
    # Use the retained loop on both sides. Only the native entry can take
    # the fast path. Stop at the first exit and compare the machine state,
    # including the exact ticket which would reach the guest poll gate.
    updated = prepare_contacts(contacts, runtime)
    body = contacts.split('ngb_reg_sub_00140AF0:\n', 1)[1]
    head = body[body.index('.L10197:\n'):body.index('.L10029:\n')]
    tail = body.split('.L9996:\n', 1)[1].split('\tb\t.L10197\n', 1)[0]
    loop = head + '    b .L10029\n.L9996:\n' + tail + '\tb\t.L10197\n'
    loop = re.sub(r'((?:bcs|cbz\s+x26,)\s+)\.L(?:11\d+|9987|10012)\b', r'\1.Linvalid', loop)
    scan = updated.split('.L10197:\n', 1)[1].splitlines()[0]
    assert scan.strip().startswith('ngb_contact_scan ')
    wrapper = """
.text
.global native_contact, reference_contact
native_contact:
    adrp x4, g_regs
""" + scan + """
    b .L10197
reference_contact:
    adrp x4, g_regs
""" + loop + """
.L10029:
    mov w21, 1
    ret
.L10193:
    mov w21, 2
    ret
.L10194:
    adrp x1, ngb_guest_polls
    ldr x1, [x1, :lo12:ngb_guest_polls]
    cmp x0, x1
    b.ne .Lwrong_ticket
    mov w21, 3
    ret
.L9992:
    mov w21, 4
    ret
.Linvalid:
    mov w21, 5
    ret
.Lwrong_ticket:
    brk #0

.global __real_ngb_reg_sub_0037A5C5
__real_ngb_reg_sub_0037A5C5:
    adrp x9, product_fallback
    mov w10, 1
    str w10, [x9, :lo12:product_fallback]
    b ngb_reg_sub_0037A5C5

.global __real_ngb_reg_sub_00317DC0
__real_ngb_reg_sub_00317DC0:
    adrp x9, light_fallback
    mov w10, 1
    str w10, [x9, :lo12:light_fallback]
    b ngb_reg_sub_00317DC0

/* Only the four local light cases are valid in this test. */
.global ngb_gate_indirect, recomp_icall_fail_log, recomp_lookup
.global recomp_lookup_kernel, recomp_lookup_manual
ngb_gate_indirect:
recomp_icall_fail_log:
recomp_lookup:
recomp_lookup_kernel:
recomp_lookup_manual:
    brk #0
"""
    (out / 'contact.s').write_text((runtime / 'contact_bounds.S').read_text() + wrapper)
    for name, body in [('reference', reference), ('native', prepare_matrices(reference, runtime))]:
        assembly = out / (name + '.s')
        assembly.write_text(body.replace('ngb_reg_sub_', name + '_'))
        subprocess.run(['cc', '-c', assembly, '-o', out / (name + '.o')], check=True)
    binary = out / 'test-model'
    gate = out / 'gate.o'
    subprocess.run(['cc', '-c', '-Dngb_reg_checkpoint=test_unused_checkpoint',
                    here / 'test_bounds.S', '-o', gate], check=True)
    prepare_lights(core / 'opening-partition-pgo/recomp_0029.c.o', out / 'lights.o', 'ld')
    subprocess.run(['cc', '-O2', '-no-pie', '-Wl,--gc-sections', here / 'test_model_cpu.c', gate,
                    runtime / 'game_checkpoint.S', runtime / 'game_product.S', runtime / 'game_convert.S',
                    compile_cpu(root, out, 'cc', 'game_x87'),
                    compile_cpu(root, out, 'cc', 'game_lights'),
                    core / 'opening-compact-loops/recomp_0039.c.o',
                    '-Wl,--defsym=__real_ngb_reg_sub_0036FDB8=ngb_reg_sub_0036FDB8',
                    core / 'opening-full-page/recomp_0037.c.o',
                    '-Wl,--defsym=__real_ngb_reg_sub_00328232=ngb_reg_sub_00328232',
                    out / 'lights.o',
                    out / 'reference.o', out / 'native.o', out / 'contact.s', '-lm', '-o', binary], check=True)
    subprocess.run([binary], check=True)

    # Run the two retained loops up to the first free slot, end or due poll.
    # Compare the cursor, the whole guest flag register and the next ticket.
    pools = []
    for mode, code in [('original', source), ('native', prepare_model_pool(source, runtime))]:
        asm = out / (mode + '_pool.s')
        text = code[:code.index('.endm') + 5] if mode == 'native' else ''
        for suffix, cursor, flag, first, poll, due, found, end, slow in (
            ('a', 19, 21, 14615, 14533, 14534, 14537, 14614, 14613),
            ('b', 24, 20, 14510, 14409, 14410, 14413, 14441, 14509),
        ):
            loop = code[code.index(f'.L{first}:\n'):code.index(f'.L{due}:\n')]
            text += f"""
.text
.global {mode}_pool_{suffix}
{mode}_pool_{suffix}:
    stp x26, x27, [sp, #-16]!
    stp x{cursor}, x{flag}, [sp, #-16]!
    mov x26, x0
    mov x27, x1
    mov w{cursor}, w2
    mov w{flag}, w3
    adrp x2, ngb_guest_polls
    adrp x4, ngb_poll_mask
    ldr x0, [x2, :lo12:ngb_guest_polls]
    ldr w1, [x4, :lo12:ngb_poll_mask]
    b .L{poll}
{loop}
.L{due}:
.L{found}:
.L{end}:
    orr x0, x{cursor}, x{flag}, lsl #32
    ldp x{cursor}, x{flag}, [sp], #16
    ldp x26, x27, [sp], #16
    ret
.L{slow}:
    brk #0
"""
        asm.write_text(text)
        pools.append(asm)
    binary = out / 'test-guest-cpu'
    subprocess.run(['cc', '-O2', '-no-pie', '-I', runtime, here / 'test_guest_cpu.c',
                    here / 'test_guest_cpu.S', *pools, runtime / 'game_checkpoint.S', '-lm', '-o', binary], check=True)
    subprocess.run([binary], check=True)
