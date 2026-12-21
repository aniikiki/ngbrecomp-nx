"""Rebuild functions with unconditional trace writes or obsolete wait counters.

The other functions retain their register ABI, verified PGO code and native
shortcuts. Original objects are never modified. Unreachable weak copies are
discarded by the normal section GC, and the player has no trace definitions
that could satisfy a reference from a live section.
"""
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess as sp

from enrolled import UNITS

FUNCTION = re.compile(r'^void (sub_[0-9A-F]+|xbe_entry_point)\(void\)\n\{.*?^\}', re.M | re.S)
PRIVATE = ('0030BCA0', '00308D50')


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError('Unexpected register guest source at ' + old[:60])
    return text.replace(old, new)


def dispatch_source(text, selected, *, rebuild_walks=True, player=True):
    def keep(match):
        body = match[0]
        walk = rebuild_walks and 'RECOMP_WALK(' in body
        trace = player and any(token in body for token in
                               ('RECOMP_ICALL_SAFE_AT(', 'ngb_kernel_log(', 'ngb_direct_mesh_scope('))
        if not (walk or trace) or match[1][4:] in selected:
            return ''
        return body

    text = text.replace('#ifdef NGB_DIRECT3D\nvoid d3d_orig_001A0BB0(void)\n#else\nvoid sub_001A0BB0(void)\n#endif',
                        'void sub_001A0BB0(void)')
    text = text.replace('void sub_0032A293(void) { extern void ngb_switch_fiber(void); ngb_switch_fiber(); }', '')
    text = FUNCTION.sub(keep, text)
    if not player:
        return text
    if 'ngb_kernel_log(' in text:
        # This diagnostic was inserted by the original generator in the
        # DirectSound teardown loop. Preserve its polls and status reads.
        text = once(text, '    unsigned status_polls;\n', '')
        text = once(text, '    status_polls = 0;\n', '')
        start = text.index('    if (++status_polls == 16384 && (MEM32(esi) & 1)) {')
        end = text.index('    }\n', start) + 6
        assert 'DirectSound stop pending caller=0032094c' in text[start:end]
        text = text[:start] + text[end:]
    if 'void sub_0030B2E0(void)' in text:
        # Match material_guest.mesh_asset_hooks at the same three Xbox PCs,
        # before the loader advances its iterator. The C compiler owns spills.
        text = ('extern void ngb_d3d_mesh_loaded(unsigned, unsigned);\n'
                'extern void ngb_d3d_model_loaded(unsigned, unsigned);\n'
                'extern void ngb_d3d_mesh_archive_released(unsigned);\n' + text)
        for marker, hook in [('loc_0030B68E: ;', 'ngb_d3d_mesh_loaded(esi, edi);'),
                             ('loc_0030B6A9: ;', 'ngb_d3d_model_loaded(esp, edi);'),
                             ('RECOMP_ENTRY(0x0030B770u);', 'ngb_d3d_mesh_archive_released(edi);')]:
            text = once(text, marker, marker + '\n    ' + hook)
    return text


def mission_scan(text, runtime):
    # During the scan only AL advances. The next scalar comparison sets
    # EBP and the flags before either can be observed. Keep short scans
    # scalar and only try grouping after the first four successful steps.
    start = text.index('void sub_002FB900(void)\n{')
    body = text[start:text.index('\n}', start) + 2]
    if hashlib.sha256(body.encode()).hexdigest() != '1f09be5ae3568bdaa50eb4278fd52eb21f890b11b2a0ca437e76de2ae90d1ef9':
        raise ValueError('Mission scan or polling contract changed')
    header = (runtime / 'direct/mission_scan.h').read_text()
    text = once(text, '#include <math.h>', '#include <math.h>\n' + header)
    loop = 'loc_002FB953: ; ngb_guest_block_poll();'
    return once(text, loop, loop + '\n    if (LO8(eax) == 4) SET_LO8(eax, ngb_mission_prefix(esi, 4));')


def compile_dispatch(root, native, *, player=True):
    directory = native / 'dispatch'
    directory.mkdir(exist_ok=True)
    runtime = root / 'packaging/switch/runtime'
    abi = runtime.parent / 'arm-registers'
    base = root / 'build/switch-runtime'
    selected = set(' '.join(UNITS.values()).split())
    names = []
    expected = set()
    for unit in range(47):
        if unit in (9, 44, 45):  # already rebuilt in full with player_calls.h
            continue
        name = f'recomp_{unit:04}.c'
        # The three trained units are rebuilt with native hooks. Their
        # counters are removed after GCC has applied the original profiles.
        text = dispatch_source((base / 'gen' / name).read_text(), selected,
                               rebuild_walks=unit not in (10, 16, 28), player=player)
        if unit == 27:
            text = mission_scan(text, runtime)
        funcs = set(FUNCTION.findall(text))
        if not funcs:
            continue
        names.append(name)
        expected.update('ngb_reg_' + n for n in funcs)
        (directory / name).write_text(text)

    script = (abi / 'compile.py').read_text().split("f=o/'entry.S'")[0]
    script = once(script, "(r/'guest_memory.h').read_text()", repr((native.parent / 'opening-full-page/template.h').read_text()))
    script = once(script, 'register uint16_t *reg_pages asm("x27");', 'register uint32_t *reg_ends asm("x27");')
    script = once(script, '#define ngb_fast_page_bytes reg_pages', '')
    script, count = re.subn(r'^ns=\[[\d,]+\]$', 'ns=list(range(47))', script, flags=re.M)
    assert count == 1
    script = script.replace(r'(?:sub_|d3d_orig_)[0-9A-F]+', r'(?:(?:sub_|d3d_orig_)[0-9A-F]+|xbe_entry_point)')
    script = once(script, 'ex.map(build,units)', f'ex.map(build,{names!r})')
    flags = ['-I' + str(base / 'gen'), '-O3', '-mtune=cortex-a57', '-ffp-contract=off',
             '-fno-fast-math', '-fno-ipa-cp-clone']
    if player:
        flags[:0] = ['-DNGB_FAULT_ONLY', '-include', str(runtime / 'direct/player_calls.h')]
    script = once(script, ' sp.run(c,cwd=w,check=True)',
                  f' c[-1:-1]={flags!r}\n c[-1]=str(o/n)\n sp.run(c,cwd=w,check=True)')
    env = dict(os.environ, NGB_REG_OUT=str(directory), NGB_REG_PROFILE='')
    sp.run(['python3', '-c', script], env=env, check=True)
    if player:
        # Keep the native mesh and render-list dispatchers as the public entries.
        # Their C fallbacks, including local recursion, now use the clean bodies.
        mesh = directory / 'recomp_0028.c.s'
        text = mesh.read_text()
        for address in PRIVATE:
            name = 'ngb_reg_sub_' + address
            text = re.sub(r'\b' + name + r'\b', name + '_player', text)
            expected.remove(name)
            expected.add(name + '_player')
        for address, kind in [('0030B7E0', 'fixed'), ('0030BA30', 'texture')]:
            target = 'ngb_reg_sub_' + address
            assert '\tbl\t' + target in text
            text = text.replace('\tbl\t' + target + '\n', '\tbl\tngb_material_' + kind + '_bridge\n')
        mesh.write_text(text)
    # Generate only gates for this build's fresh assembly.
    script = (abi / 'gates.py').read_text().split('with cf.ThreadPoolExecutor')[0]
    script += '\nfor name in ' + repr(names) + ': build(old / (name + ".s"))\n'
    sp.run(['python3', '-c', script], env=env, check=True)
    obj = directory / 'dispatch.o'
    cc = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-'
    sp.run([cc+'ld', '-r', '-o', obj, *(directory / (n + '.o') for n in names)], check=True)
    symbols = sp.check_output([cc+'nm', '-g', '--defined-only', obj], text=True)
    actual = {line.split()[-1] for line in symbols.splitlines()}
    if actual != expected:
        raise ValueError(f'Unexpected dispatch entries: {sorted(actual ^ expected)}')
    (directory / 'dispatch.json').write_text(json.dumps(dict(entries=sorted(expected),
        sha256=hashlib.sha256(obj.read_bytes()).hexdigest()), indent=2) + '\n')


def link_dispatch(native, output, link, cc, regs, *, player=True):
    compiler = Path(cc)
    prefix = str(compiler)[:-3] if compiler.name.endswith('-gcc') else ''
    directory = native / 'dispatch'
    obj = directory / 'dispatch.o'
    data = json.loads((directory / 'dispatch.json').read_text())
    assert hashlib.sha256(obj.read_bytes()).hexdigest() == data['sha256']
    entries = set(data['entries'])
    private = {'ngb_reg_sub_' + a + '_player' for a in PRIVATE}
    if 'ngb_reg_sub_002FB900' not in entries or (entries & private) != (private if player else set()):
        raise ValueError('Stale or incompatible guest dispatch. Rebuild the guest for this target.')
    wanted = entries - private
    listing = sp.check_output([prefix+'nm', '-A', '-g', '--defined-only', *regs], text=True)
    owners = defaultdict(list)
    for row in listing.splitlines():
        fields = row.split()
        if len(fields) == 3 and fields[1] == 'T' and fields[2] in wanted:
            owners[Path(fields[0].rsplit(':', 1)[0])].append(fields[2])
    assert sum(map(len, owners.values())) == len(wanted)
    assert set().union(*owners.values()) == wanted
    replaced = {}
    for path, names in owners.items():
        dest = output / ('clean-' + path.name)
        source = path
        if player and path.name == 'recomp_0028.c.o':
            # Export just the two native material bridges to the rebuilt
            # mesh fallback. Keep recursive render-list calls on its private ABI.
            mesh = (native / 'recomp_0028.c.material.s').read_text()
            for address in PRIVATE:
                branch = ' b ngb_reg_sub_' + address + '_reference\n'
                assert mesh.count(branch) == 2
                mesh = mesh.replace(branch, branch.replace('_reference', '_player'))
            for kind in ('fixed', 'texture'):
                symbol = 'ngb_material_' + kind + '_bridge'
                mesh = once(mesh, '.type ' + symbol + ',%function',
                            '.global ' + symbol + '\n.type ' + symbol + ',%function')
            assembly = output / 'player-material.s'
            assembly.write_text(mesh)
            source = assembly.with_suffix('.o')
            sp.run([cc, '-c', assembly, '-o', source], check=True)
        sp.run([prefix+'objcopy', *['--weaken-symbol=' + s for s in names], source, dest], check=True)
        link[link.index(str(path))] = str(dest)
        replaced[path] = dest

    if player:
        link_player_gates(native, output, link, cc)
    link.insert(1, str(obj))
    return [replaced.get(p, p) for p in regs] + [obj]


def link_player_gates(native, output, link, cc):
    # The original gates share one text section. Remove dead probe gates so
    # that their relocations cannot pull legacy instrumentation from archives.
    page = native.parent / 'opening-full-page'
    gates = (page / 'gates.s').read_text()
    for target in ('ngb_gate_ngb_direct_index_reference_done', 'ngb_gate_ngb_direct_mesh_scope'):
        start = gates.index('.global ' + target + '\n')
        end = gates.index('\n', gates.index('.size ' + target + ',', start))
        gates = gates[:start] + gates[end+1:]
    source = output / 'player-gates.s'
    source.write_text(gates)
    sp.run([cc, '-c', source, '-o', source.with_suffix('.o')], check=True)
    link[link.index(str(page / 'gates.o'))] = str(source.with_suffix('.o'))
