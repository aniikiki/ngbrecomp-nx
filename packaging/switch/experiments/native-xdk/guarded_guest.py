"""Compile selected guest functions against the register ABI without replacing native entries."""
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess

from enrolled import SOURCE_DIGEST, UNITS
from guarded_blocks import transform
from profile_walks import remove_profile_counters

PARTS = 5
STACK = re.compile(r'\b(S?MEM(?:32|8|16|F))\((e[bs]p)(?: ([+-]) (0x[0-9A-Fa-f]+|\d+))?\)')


def once(s, old, new):
    if s.count(old) != 1:
        raise ValueError(f'Unexpected register ABI source: {old}')
    return s.replace(old, new)


def stack_access(match):
    disp = int(match[4], 0) * (-1 if match[3] == '-' else 1) if match[4] else 0
    return f'A_{match[1]}({match[2]},{disp})' if -4096 <= disp <= 4092 else match[0]


def optimize_loops(address, source):
    # Skip only complete, nonmatching nodes. The original block still
    # handles the last comparison, due poll, flags, and exit edges.
    sites = {'001BC8F0': ('001BC960', 'eax', 'edi'), '00308890': ('00308926', 'eax', 'ecx'),
             '00308110': ('00308117', 'eax', 'ecx'), '001CBED0': ('001CBF20', 'esi', 'ebx'),
             '001CC4D0': ('001CC510', 'edx', 'edi'), '001CC7E0': ('001CC7F8', 'ecx', 'ebp')}
    if address in sites:
        label, node, key = sites[address]
        anchor = f'loc_{label}: ; ngb_guest_block_poll();'
        source = once(source, anchor,
                      f'loc_{label}: ; {node} = skip_model_nodes({node}, {key}); ngb_guest_block_poll();')
    # The native pose calls are normally installed on unit 16 after
    # compilation. Preserve the same entries when this caller is lifted.
    if address == '001D9610':
        for callee, name in (('001D9D20', 'ngb_model_midpoint'), ('00304820', 'ngb_model_blend')):
            source = once(source, f'RECOMP_ABI_CALL(0x{callee}u, sub_{callee});',
                          f'RECOMP_ABI_CALL(0x{callee}u, {name});')
    # PF of a byte masked by 0x44 means bit two equals bit six.
    # Keep the comparison and AH write intact, including the unordered case.
    return re.sub(r'(_fb = \(uint32_t\)\(0x44\) & 0xFFu;\n'
                  r'    _fas = \(int32_t\)\(int8_t\)\(_fa\); _fbs = \(int32_t\)\(int8_t\)\(_fb\);[^\n]*\n'
                  r'    if \(!?)RECOMP_PARITY8\(\(_fa\) & \(_fb\)\)',
                  r'\1(((_fa ^ (_fa >> 4)) & 4u) == 0)', source)


def prepare(directory, generated, direct, intercepted):
    selected = {addr for values in UNITS.values() for addr in values.split()}
    if (len(selected) != 889 or sum(len(v.split()) for v in UNITS.values()) != len(selected) or
            selected.intersection(f'{va:08X}' for va in intercepted) or
            selected.intersection(('001FA210', '002E1BA0', '0030E060'))):
        raise ValueError('Invalid guest selection or conflict with the native XDK')
    digest = hashlib.sha256()
    groups = defaultdict(list)
    for unit, entries in UNITS.items():
        source = (generated / f'recomp_{unit:04}.c').read_text()
        for addr in entries.split():
            start = source.index('void sub_' + addr + '(void)\n{')
            raw = source[start:source.index('\n}', start) + 2]
            digest.update(raw.encode())
            result = STACK.sub(stack_access, transform(optimize_loops(addr, raw)))
            result = result.replace('PUSH32(esp,', 'A_PUSH32(esp,').replace('POP32(esp,', 'A_POP32(esp,')
            result = re.sub(r'\(first & 4095u\) \+ (12|16|20)u <= ngb_fast_page_bytes\[first >> 12\]',
                            r'ngb_reg_span(reg_ends, first, \1u)', result)
            groups[unit % PARTS].append(result)
    if digest.hexdigest() != SOURCE_DIGEST:
        raise ValueError('Guest source changed. Review entry selection before rebuilding.')
    prefix = ('#define RECOMP_GENERATED_CODE\n#include "recomp_funcs.h"\n'
              '#include "arm_math.h"\n#include <math.h>\n' + (direct / 'game_spans.h').read_text())
    prefix += '\nextern void ngb_model_midpoint(void);\nextern void ngb_model_blend(void);\n'
    for part in range(PARTS):
        (directory / f'recomp_{part:04}.c').write_text(prefix + '\n'.join(groups[part]) + '\n')


def compile_guest(root, directory, direct, intercepted, *, instrument=False, player=False):
    base = root / 'build/switch-runtime'
    abi = root / 'packaging/switch/arm-registers'
    directory.mkdir(exist_ok=True)
    prepare(directory, base / 'gen', direct, intercepted)
    header = (base / 'core-perf/opening-full-page/template.h').read_text()
    header = once(header, 'void ngb_poll_due(uint64_t ticket);', (direct / 'game_exits.h').read_text())
    header = once(header, 'static inline void ngb_guest_block_poll',
                  'static inline __attribute__((always_inline)) void ngb_guest_block_poll')
    header = once(header, 'if (!(ticket & ngb_poll_mask) || ngb_pending_dpcs)',
                  'if (__builtin_expect(!(ticket & ngb_poll_mask) || ngb_pending_dpcs, 0))')
    header = once(header, 'ngb_poll_due(ticket);', 'poll_exit(ticket);')
    header = header.replace('return ngb_guest_scalar_fallback(', 'return scalar_exit(')
    # The register table is declared with the fast RAM base during compilation.
    header = once(header, 'if (__builtin_expect((address & 4095u) + bytes <= ngb_fast_page_bytes[address >> 12], 1))',
                  'if (__builtin_expect(__builtin_constant_p(bytes) && bytes == 8 ? ngb_reg_span(reg_ends, address, 8) : '
                  '(address & 4095u) + bytes <= ngb_fast_page_bytes[address >> 12], 1))')
    # Keep the register layout, function table and call gates shared with build.py.
    script = (abi / 'compile.py').read_text().split("f=o/'entry.S'")[0]
    script = once(script, "(r/'guest_memory.h').read_text()", repr(header))
    script = once(script, 'register uint16_t *reg_pages asm("x27");', 'register uint32_t *reg_ends asm("x27");')
    script = once(script, '#define ngb_fast_page_bytes reg_pages', '')
    script, n = re.subn(r'^ns=\[[\d,]+\]$', 'ns=list(range(47))', script, flags=re.M)
    assert n == 1
    script = script.replace(r'(?:sub_|d3d_orig_)[0-9A-F]+', r'(?:(?:sub_|d3d_orig_)[0-9A-F]+|xbe_entry_point)')
    script = once(script, 'ex.map(build,units)', f'ex.map(build,units[:{PARTS}])')
    flags = ['-O3', '-fno-peel-loops', '-fno-loop-unroll-and-jam', '--param=max-completely-peel-times=0',
             '-fomit-frame-pointer', '-fno-semantic-interposition', '-fno-ipa-cp-clone', '-mtune=cortex-a57',
             '-falign-functions=32:16', '-falign-loops=16:8', '-falign-jumps=4', '-falign-labels=4',
             '-fno-schedule-insns', '-frename-registers', '-ffp-contract=off', '-fno-fast-math',
             '-fno-optimize-sibling-calls', '-I' + str(base / 'gen')]
    if player:
        flags += ['-DNGB_FAULT_ONLY', '-include', str(direct / 'player_calls.h')]
    training = [] if instrument else samples(directory)
    # Profile collection and use must expose the same control flow to GCC.
    # Only the offline collector executes the instrumented version.
    if instrument or training:
        flags.append('-DRECOMP_WALK=RECOMP_SPIN')
    script = once(script, ' sp.run(c,cwd=w,check=True)',
                  f' c[-1:-1]={flags!r}\n c[-1]=str(o/n)\n sp.run(c,cwd=w,check=True)')
    script = once(script, 't in pure', "t in ('ngb_preserve_scalar','ngb_preserve_poll','ngb_model_midpoint','ngb_model_blend') or t in pure")
    if training:
        # GCC mirrors the absolute output directory under -fprofile-dir.
        nested = directory / 'profiles' / directory.relative_to('/')
        nested.mkdir(parents=True, exist_ok=True)
        for path in training:
            (nested / path.name).write_bytes(path.read_bytes())
        script = once(script, '-fno-reorder-blocks-and-partition', '-freorder-blocks-and-partition')
    env = dict(os.environ, NGB_REG_OUT=str(directory), NGB_REG_PROFILE='train' if instrument else 'use' if training else '')
    subprocess.run(['python3', '-c', script], env=env, check=True)
    subprocess.run(['python3', str(abi / 'gates.py')], env=env, check=True)
    for part in range(PARTS):
        name = f'recomp_{part:04}.c'
        listing = directory / (name + '.gated.s')
        asm = listing.read_text()
        if training:
            cleaned = remove_profile_counters((directory / name).read_text(), asm)
            if cleaned != asm:
                listing.write_text(cleaned)
                subprocess.run(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc', '-c',
                                listing, '-o', directory / (name + '.o')], check=True)
        if re.search(r'\b(ngb_address_unproven|brk|udf)\b', asm):
            raise ValueError(f'Unverified access in register group {part}')

    if instrument:
        return
    (directory / 'guarded.json').write_text(json.dumps(guest_metadata(root, directory), indent=2) + '\n')


def samples(directory):
    source = directory.parent / 'guarded-samples'
    if not source.is_dir():
        return []
    files = [source / f'recomp_{i:04}.c.native.gcda' for i in range(PARTS)]
    if not all(f.is_file() and f.stat().st_size > 20 for f in files):
        raise ValueError('Incomplete guest execution profile')
    return files


def build_inputs(root):
    # Include the retained ABI and mapping sources used by this compilation.
    # The selected guest bodies are also pinned independently in prepare().
    direct = root / 'packaging/switch/runtime/direct'
    abi = root / 'packaging/switch/arm-registers'
    entry = Path(__file__).resolve().parent
    page = root / 'build/switch-runtime/core-perf/opening-full-page'
    generated = root / 'build/switch-runtime/gen'
    sources = ([direct / n for n in ('player_calls.h', 'game_spans.h', 'game_preserve.S', 'game_exits.h', 'model_lookup.S')] +
               [entry / n for n in ('enrolled.py', 'guarded_guest.py', 'guarded_blocks.py', 'mark_pages.py', 'profile_walks.py')] +
               [abi / 'compile.py', abi / 'gates.py'] +
               [direct.parent / n for n in ('switch_guest_regs.h', 'runtime.h', 'player_diagnostics.h',
                                            'vm.h', 'arm_math.h')] +
               [generated / n for n in ('recomp_regs.h', 'recomp_funcs.h', 'recomp_types.h')] +
               [generated / f'recomp_{unit:04}.c' for unit in UNITS] +
               [page / n for n in ('template.h', 'vm.c', 'contiguous.c')])
    return {str(f.relative_to(root)): hashlib.sha256(f.read_bytes()).hexdigest() for f in sources}


def guest_metadata(root, directory):
    data = {'functions': sum(len(v.split()) for v in UNITS.values()), 'guest_sha256': SOURCE_DIGEST,
            'inputs': build_inputs(root), 'objects': {}}
    data['profiles'] = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in samples(directory)}
    data['sources'] = {}
    for part in range(PARTS):
        name = f'recomp_{part:04}.c'
        data['sources'][name] = hashlib.sha256((directory / name).read_bytes()).hexdigest()
        obj = directory / (name + '.o')
        data['objects'][obj.name] = hashlib.sha256(obj.read_bytes()).hexdigest()
    return data


def checked_metadata(root, directory):
    data = json.loads((directory / 'guarded.json').read_text())
    if data != guest_metadata(root, directory):
        raise ValueError('Guest sources or guarded objects changed. Run build.py guest again.')
    return data


def link_guest(root, directory, output, link, cc):
    """Weaken just the selected bodies on copies after the native hooks are installed."""
    checked_metadata(root, directory)
    direct = root / 'packaging/switch/runtime/direct'

    def tool(name):
        compiler = Path(cc)
        if compiler.name.endswith('-gcc'):
            return compiler.with_name(compiler.name.removesuffix('gcc') + name)
        return name

    objects = [directory / f'recomp_{i:04}.c.o' for i in range(PARTS)]
    wanted = {'ngb_reg_sub_' + va for items in UNITS.values() for va in items.split()}

    def definitions(paths):
        text = subprocess.check_output([tool('nm'), '-A', '-g', '--defined-only', *paths], text=True)
        for line in text.splitlines():
            words = line.split()
            if len(words) == 3 and words[1] == 'T' and words[2].startswith('ngbs_sub_') and 'ngb_reg_' + words[2][5:] in wanted:
                raise ValueError(f'Conflict with a settings handler at {words[2]}')
            if len(words) == 3 and words[1] == 'T' and words[2].startswith('ngb_reg_sub_'):
                yield words[0].rsplit(':', 1)[0], words[2]

    entries = list(definitions(objects))
    actual = [name for _, name in entries]
    if set(actual) != wanted or len(actual) != len(wanted):
        raise ValueError('Unexpected compiled guest entry set')
    by_file = defaultdict(list)
    owners = set()
    for path, name in definitions([s for s in link if s.endswith('.o') and Path(s).is_absolute()]):
        if name in wanted:
            if name in owners:
                raise ValueError(f'Duplicate guest owner at {name}')
            by_file[path].append(name)
            owners.add(name)
    if owners != wanted:
        raise ValueError(f'Original guest entries missing: {sorted(wanted - owners)}')
    # Keep the two light submissions in the recompiled model pass on the
    # same guarded bridge as material_guest. Other callers (e.g. 001CBA70)
    # still use the regular guest entry. Only modify private link inputs.
    model = 'ngb_reg_sub_00308130'
    bridge = 'ngb_model_lights_bridge'
    original = 'ngb_reg_sub_00317D10'
    group, = [Path(p) for p, name in entries if name == model]
    source, = [p for p, names in by_file.items() if model in names]
    listing = subprocess.check_output([tool('nm'), '--defined-only', source], text=True)
    if len(re.findall(r'(?m)^\w+ t ' + bridge + '$', listing)) != 1:
        raise ValueError('Model light bridge missing or ambiguous')
    reloc = subprocess.check_output([tool('objdump'), '-r', group], text=True)
    section = ''
    sites = []
    for row in reloc.splitlines():
        if row.startswith('RELOCATION RECORDS FOR'):
            section = row
        if original in row:
            sites.append((section, row.split()[1:]))
    if (len(sites) != 2 or any(('00308130' not in section or args != ['R_AARCH64_CALL26', original])
                               for section, args in sites)):
        raise ValueError(f'Unexpected model light calls: {sites}')
    routed = output / 'guarded-model.o'
    subprocess.run([tool('objcopy'), '--redefine-sym=' + original + '=' + bridge,
                    group, routed], check=True)
    objects[objects.index(group)] = routed
    for i, (path, names) in enumerate(by_file.items()):
        dest = output / f'guarded-source-{i}.o'
        export = ['--globalize-symbol=' + bridge] if path == source else []
        subprocess.run([tool('objcopy'), *export, *['--weaken-symbol=' + s for s in names], path, dest], check=True)
        link[link.index(path)] = str(dest)
    gate = output / 'game_preserve.o'
    subprocess.run([cc, '-c', direct / 'game_preserve.S', '-o', gate], check=True)
    link[1:1] = [str(gate), *map(str, reversed(objects))]
