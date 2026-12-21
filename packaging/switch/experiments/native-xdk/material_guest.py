"""Retain shipped PGO bodies; bridge native material, mesh and model entries."""
from pathlib import Path
import hashlib
import json
import re
import subprocess
import sys
from profile_walks import remove_profile_counters


def mesh_asset_hooks(source):
    """Observe the XPR loader after relocation and its matching release."""
    def replace(text, function, anchor, code):
        start = text.index('ngb_reg_sub_' + function + ':\n')
        end = text.index('\t.size\tngb_reg_sub_' + function + ',', start)
        body = text[start:end]
        assert body.count(anchor) == 1, (function, anchor)
        return text[:start] + body.replace(anchor, code) + text[end:]

    # At 0030B68E ESI still holds the finished material and EDI the XPR
    # iterator. The following MOV advances ESI to the next material. The
    # retained integer-only loader uses x0..x4 and the indirect-call scratch
    # x16. Preserve all of them. Its following CMP sets fresh flags.
    loader = source.split('ngb_reg_sub_0030B2E0:\n', 1)[1].split('\t.size\tngb_reg_sub_0030B2E0,', 1)[0]
    assert not re.search(r'\b(?:[xw](?:[5-9]|1[0-57-8])|[bhsdqv]\d+)\b', loader), 'loader register allocation changed'
    advance = '\tmov\tw24, w0\n\tadd\tw0, w22, 32\n\tlsr\tw1, w0, 12\n'
    loaded = ('\tstp x0,x1,[sp,-48]!\n\tstp x2,x3,[sp,16]\n\tstp x4,x16,[sp,32]\n'
               '\tmov w0,w24\n\tmov w1,w25\n\tbl ngb_d3d_mesh_loaded\n'
               '\tldp x4,x16,[sp,32]\n\tldp x2,x3,[sp,16]\n\tldp x0,x1,[sp],48\n')
    source = replace(source, '0030B2E0', advance, loaded + advance)
    model_done = '.L17426:\n\tadd\tw0, w22, 20\n'
    model_loaded = loaded.replace('mov w0,w24', 'mov w0,w22').replace('ngb_d3d_mesh_loaded', 'ngb_d3d_model_loaded')
    source = replace(source, '0030B2E0', model_done, model_done.replace('\tadd', model_loaded + '\tadd'))
    # EDI is the archive base on entry to 0030B770. The checkpoint is an
    # ordinary call, and has already saved the guest function's return link.
    anchor = '\tbl ngb_reg_checkpoint\n\tadrp\tx1, ngb_guest_polls\n'
    return replace(source, '0030B770', anchor,
                   anchor.replace('\tadrp', '\tmov w0,w25\n\tbl ngb_d3d_mesh_archive_released\n\tadrp'))


def build(root, out, *, player=False):
    opening = root / 'packaging/switch/experiments/opening'
    path = opening / 'partition-pgo.py'
    source = path.read_text()
    start = source.index('out=trained.parent/')
    end = source.index(';out.mkdir', start)
    retained = out.parent / 'native-material-pgo'
    source = source[:start] + 'out=Path(' + repr(str(retained)) + ')' + source[end:]
    source = source.replace('for u in (2,10,16,28,29)', 'for u in (10,16,28)')
    # The pinned profile and native anchors need the original control flow.
    # Strip the traversal counters after the checks, before final assembly.
    source = source.replace('\n  sp.run(c,cwd=w,check=True)\n',
                            "\n  c.insert(1, '-DRECOMP_WALK=RECOMP_SPIN')\n  sp.run(c,cwd=w,check=True)\n")
    source = source.replace("for f in out.glob('recomp_*.s'):f.unlink()", '')
    saved = sys.argv
    try:
        sys.argv = [str(path)]
        exec(compile(source, str(path), 'exec'), {'__file__': str(path)})
    finally:
        sys.argv = saved
    from scene_guest import install
    install(root, out, retained)
    from guest_cpu import link_triangle, prepare_contacts, prepare_lights, prepare_matrices, prepare_model_pool
    digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    name = 'recomp_0010.c'
    reference = root / 'build/switch-runtime/core-perf/opening-partition-pgo' / (name + '.o')
    assert digest(retained / reference.name) == digest(reference), 'Contact PGO object differs'
    contacts = prepare_contacts((retained / (name + '.gated.s')).read_text(), root / 'packaging/switch/runtime/direct')
    assembly = out / (name + '.contact.s')
    assembly.write_text(remove_profile_counters((root / 'build/switch-runtime/gen' / name).read_text(), contacts))
    compiler = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc'
    submitted = out / (name + '.contact.o')
    subprocess.run([compiler, '-c', assembly, '-o', submitted], check=True)
    link_triangle(root, out, submitted, out / reference.name, compiler, ['-DNGB_FAULT_ONLY'] if player else [])
    (out / 'contact-guest.json').write_text(json.dumps({
        'baseline_sha256': digest(reference), 'candidate_sha256': digest(out / reference.name),
        'contact_entry': '00140AF0', 'triangle_entry': '00142910',
        'scan_entry': '00149CB0'}, indent=2) + '\n')
    reference = root / 'build/switch-runtime/core-perf/opening-partition-pgo/recomp_0029.c.o'
    prepare_lights(reference, out / reference.name, '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-ld')
    (out / 'light-guest.json').write_text(json.dumps({
        'baseline_sha256': digest(reference), 'candidate_sha256': digest(out / reference.name),
        'light_entry': '00317DC0'}, indent=2) + '\n')
    name = 'recomp_0028.c'
    reference = root / 'build/switch-runtime/core-perf/opening-partition-pgo' / (name + '.o')
    original = retained / (name + '.o')
    assert digest(original) == digest(reference), 'PGO reproduction differs from the shipped object'
    original_source = (retained / (name + '.gated.s')).read_text()
    source = original_source
    bridges = []
    store = '\tstp w19, w20, [x28]\n\tstp w21, w22, [x28, 8]\n\tstp w23, w24, [x28, 16]\n\tstr w25, [x28, 24]\n'
    load = store.replace('stp', 'ldp').replace('str', 'ldr')
    redirects = (
        ('0030B7E0', 'material_fixed', 'material', 2),
        ('0030BA30', 'material_texture', 'material', 4),
        ('00317D10', 'model_lights', 'mesh', 2),
    )
    def restore_calls(text):
        for address, label, _, _ in redirects:
            text = text.replace('ngb_' + label + '_bridge', 'ngb_reg_sub_' + address)
        return text

    for address, label, mode, sites in redirects:
        target = 'ngb_' + label + '_bridge'
        source, count = re.subn(r'(\bbl\s+)ngb_reg_sub_' + address + r'(?=\s*\n)', r'\g<1>' + target, source)
        # GCC duplicates the two call sites in hot/cold and unrolled paths.
        assert count == sites, (address, count)
        bridges.append(f'''
.section .text.{target},"ax",%progbits
.p2align 2
.type {target},%function
{target}:
 adrp x16,ngb_native_{mode}_enabled
 ldr w16,[x16,:lo12:ngb_native_{mode}_enabled]
 cbnz w16,2f
 b ngb_reg_sub_{address}
2:
 stp x29,x30,[sp,-16]!
 mov x29,sp
{store} bl ngb_direct_{label}
 mov w16,w0
{load} ldp x29,x30,[sp],16
 cbnz w16,1f
 b ngb_reg_sub_{address}
1:
 ret
.size {target},.-{target}
''')
    # The old helpers remain available for within-run comparison and DF=1.
    # No other code, cold partition, register allocation or exit gate changes.
    restored = restore_calls(source)
    assert restored == original_source
    # Keep every caller (including other guest units) on the same public/private
    # entry. Only the original function's label/size are renamed; its body and
    # cold partition stay byte-for-byte available to the ABBA control.
    entries = [('0030BCA0', 'mesh'), ('003078B0', 'model'), ('00307A10', 'model_filtered'),
               ('00308D50', 'render_list'), ('00308BF0', 'order_insert')]
    for address, label in entries:
        public = 'ngb_reg_sub_' + address
        reference_label = public + '_reference'
        assert source.count(public + ':\n') == 1
        source = source.replace(public + ':\n', reference_label + ':\n')
        kind = '\t.type\t' + public + ', %function'
        assert source.count(kind) == 1
        source = source.replace(kind, '\t.type\t' + reference_label + ', %function')
        size = '\t.size\t' + public + ', .-' + public
        assert source.count(size) == 1
        source = source.replace(size, '\t.size\t' + reference_label + ', .-' + reference_label)
        # Recursive control calls use GCC's local alias. Keep them on the
        # retained traversal when the public entry falls back.
        alias = f'.set\tsub_{address}.localalias,{public}\n'
        if label in ('render_list', 'order_insert'):
            assert source.count(alias) == 1
            source = source.replace(alias, alias.replace(public, reference_label))
        bridges.append(f'''
.section .text.ngb_native_{label},"ax",%progbits
.p2align 2
.global {public}
.type {public},%function
{public}:
 adrp x16,ngb_native_mesh_enabled
 ldr w16,[x16,:lo12:ngb_native_mesh_enabled]
 cbnz w16,2f
 b {reference_label}
2:
 stp x29,x30,[sp,-16]!
 mov x29,sp
{store} bl ngb_direct_{label}
 mov w16,w0
{load} ldp x29,x30,[sp],16
 cbnz w16,1f
 b {reference_label}
1:
 ret
.size {public},.-{public}
''')
    restored = restore_calls(source)
    for address, _ in entries:
        restored = restored.replace('ngb_reg_sub_' + address + '_reference', 'ngb_reg_sub_' + address)
    assert restored == original_source, 'native entries changed retained PGO bodies'
    assembly = out / (name + '.material.s')
    source = prepare_matrices(source, root / 'packaging/switch/runtime/direct')
    source = prepare_model_pool(source, root / 'packaging/switch/runtime/direct')
    source = mesh_asset_hooks(source) + ''.join(bridges)
    assembly.write_text(remove_profile_counters((root / 'build/switch-runtime/gen' / name).read_text(), source))
    subprocess.run(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc', '-c', assembly,
                    '-o', out / (name + '.o')], check=True)
    (out / 'material-guest.json').write_text(json.dumps({
        'baseline_sha256': digest(reference), 'reproduced_sha256': digest(original),
        'candidate_sha256': digest(out / (name + '.o')),
        'redirected_calls': [address for address, _, _, _ in redirects],
        'replaced_entries': [address for address, _ in entries],
        'matrix_entries': ['00305950', '003059A0', '003066B0'],
        'model_pool_entries': ['00307F40', '00307FD0'],
        'model_resource_hooks': ['0030B68E', '0030B6A9', '0030B770'],
        'all_other_assembly_unchanged': True}, indent=2) + '\n')
