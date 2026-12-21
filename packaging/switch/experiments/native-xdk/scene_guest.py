"""Install native instance collection and bounds transforms in the retained PGO code."""
from pathlib import Path
import hashlib
import json
import subprocess
from profile_walks import remove_profile_counters


def prepare_bounds(source, runtime):
    start = source.index('ngb_reg_sub_001CB730:\n')
    end = source.index('\t.size\tngb_reg_sub_001CB730,', start)
    body = source[start:end]
    # The fast path shares the live register allocation on both sides of its jump.
    assert hashlib.sha256(body.encode()).hexdigest() == '2dd362ea3785cb5a0713b2750c20003070e87d858196bdf323ff91eb217d175f'
    entry = '.L15468:\n\tand\tw0, w0, 2147483647\n'
    resume = '.L15508:\n\tand\tx0, x0, 2147483647\n'
    assert body.count(entry) == body.count(resume) == 1
    fast = (runtime / 'scene_bounds.S').read_text()
    body = body.replace(entry, '.L15468:\n' + fast + '\n\tand\tw0, w0, 2147483647\n')
    for name, calls in [('sin', 1), ('cos', 2)]:
        call = '\tbl\t' + name + '\n'
        assert body.count(call) == calls
        body = body.replace(call, '\tbl\tngb_scene_view_' + name + '\n')
    return source[:start] + body + source[end:]


def install(root, out, retained):
    name = 'recomp_0016.c'
    original = retained / (name + '.o')
    reference = out.parent / 'opening-partition-pgo' / original.name
    digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    assert digest(original) == digest(reference)
    source = (retained / (name + '.gated.s')).read_text()
    for lit, address, anchor, done in [
        (0, '001CA870', '.L17045:\n\tadd\tw3, w3, 1', '.L17037'),
        (1, '001CACA0', '\tcbz\tw19, .L16274\n\tstp\td14, d15, [sp, 16]', '.L16274'),
    ]:
        start = source.index('ngb_reg_sub_' + address + ':\n')
        end = source.index('\t.size\tngb_reg_sub_' + address + ',', start)
        body = source[start:end]
        assert body.count(anchor) == 1
        # Both boundaries immediately follow the call to the visibility test.
        # x2 is the lit guest frame pointer, x24 the instance and x25 the model.
        # All integer temporaries live after the shared call are restored.
        pos = body.index(anchor)
        assert 'bl\tngb_reg_sub_001CB730' in body[max(0, pos - 300):pos]
        first, rest = anchor.split('\n', 1)
        bridge = f"""
    sub sp,sp,96
    stp x0,x1,[sp,16]
    stp x2,x3,[sp,32]
    stp x4,x5,[sp,48]
    stp x6,x7,[sp,64]
    str x16,[sp,80]
    mov w4,w2
    mov w0,w22
    mov w1,w25
    mov w2,w24
    mov w3,w23
    mov w5,#{lit}
    mov x6,sp
    bl ngb_scene_instance
    mov w17,w0
    ldp x0,x1,[sp,16]
    ldp x2,x3,[sp,32]
    ldp x4,x5,[sp,48]
    ldp x6,x7,[sp,64]
    ldr x16,[sp,80]
    cbz w17,1f
    ldp w19,w20,[sp]
    ldr w21,[sp,8]
    add sp,sp,96
    b {done}
1:  add sp,sp,96
"""
        source = source[:start] + body.replace(anchor, first + '\n' + bridge + rest) + source[end:]
    from guest_cpu import prepare_lookups
    source = prepare_lookups(source, root / 'packaging/switch/runtime/direct')
    source = prepare_bounds(source, root / 'packaging/switch/runtime/direct')
    dest = out / (name + '.scene.s')
    dest.write_text(remove_profile_counters((root / 'build/switch-runtime/gen' / name).read_text(), source))
    obj = out / (name + '.o')
    subprocess.run(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc', '-c', dest, '-o', obj], check=True)
    (out / 'scene-guest.json').write_text(json.dumps({
        'baseline_sha256': digest(reference), 'candidate_sha256': digest(obj),
        'lookup_entries': ['001CC4D0', '001CBED0', '001CC7E0'],
        'midpoint_entry': '001D9D20',
        'producer_entries': ['001CA870', '001CACA0'], 'bounds_entry': '001CB730'}, indent=2) + '\n')
