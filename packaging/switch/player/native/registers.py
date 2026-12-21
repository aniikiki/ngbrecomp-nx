"""Compile lifted units with the Switch register ABI and shared exit gates."""

from concurrent.futures import ThreadPoolExecutor
from functools import cache
from pathlib import Path
import hashlib
import os
import re
import shlex
import subprocess as sp

ROOT = Path(__file__).resolve().parents[4]
BASE = ROOT / 'build/switch-runtime'
WORK = BASE / 'switch'
RUNTIME = ROOT / 'packaging/switch/runtime'
CC = '/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc'
JOBS = int(os.getenv('NGB_BUILD_JOBS', '3'))
UNITS = [f'recomp_{n:04}.c' for n in range(47)]


@cache
def commands():
    lines = sp.check_output(['ninja', '-t', 'commands', 'ngb-startup'], cwd=WORK, text=True).splitlines()
    return {Path(c[-1]).name: c for line in lines if line.endswith('.c') and (c := shlex.split(line))}


@cache
def public_symbols():
    # Direct3D uses the d3d_orig_ definition in each conditional pair. The
    # other branch is supplied by the HLE. No boot-only .o files are needed.
    symbols = set()
    for name in UNITS:
        text = (BASE / 'gen' / name).read_text()
        names = set(re.findall(r'^void (\w+)\(void\)', text, re.M))
        if '-DNGB_DIRECT3D' in commands()[name]:
            names -= {'sub_' + s.removeprefix('d3d_orig_') for s in names if s.startswith('d3d_orig_')}
        symbols.update(names)
    declarations = ''.join('.global ' + n + '\n' for n in sorted(symbols))
    if (
        hashlib.sha256(declarations.encode()).hexdigest()
        != 'abc3ce1686c65145087cfd09cda3a9c29103b038eddbda5e1ced916b3616d998'
    ):
        raise ValueError('Unexpected guest entry table. Check the disc, generator and Direct3D configuration.')
    return symbols


def headers(o, mem):
    header = o / 'regs.h'
    header.write_text(
        '#include "switch_guest_regs.h"\n'
        + ''.join(
            f'#undef g_{a}\nregister unsigned gp_{a} asm("x{i}");\n#define g_{a} gp_{a}\n'
            for i, a in enumerate(['eax', 'ecx', 'edx', 'esp', 'ebx', 'esi', 'edi'], 19)
        )
    )
    # The assembly bridges address the first seven 32-bit fields directly.
    with header.open('a') as h:
        for i, name in enumerate(('eax', 'ecx', 'edx', 'esp', 'ebx', 'esi', 'edi')):
            h.write(
                f'_Static_assert(__builtin_offsetof(RecompRegs,r_{name})=={4 * i},"register file layout");\n'
            )
    needle = 'extern unsigned char *ngb_fast_ram;'
    assert mem.count(needle) == 1
    mem = mem.replace(
        needle,
        needle
        + '\nregister unsigned char *reg_ram asm("x26");\nregister uint32_t *reg_ends asm("x27");\n#define ngb_fast_ram reg_ram\n\n',
    )
    (o / 'guest_memory.h').write_text(mem)


store = '\tstp w19, w20, [x28]\n\tstp w21, w22, [x28, 8]\n\tstp w23, w24, [x28, 16]\n\tstr w25, [x28, 24]\n'
load = store.replace('stp', 'ldp').replace('str', 'ldr')
PRESERVED = set(
    'memcpy memmove memset memcmp sin cos tan sqrt sqrtf atan2 log fmod exp2 __aarch64_read_tp recomp_lookup recomp_lookup_manual recomp_lookup_kernel'.split()
)


def compile_unit(o, n, flags=(), *, local=False, profile=False, preserve=()):
    c = commands()[n].copy()
    c[c.index('-o') + 1] = str(o / (n + '.native.s'))
    c[c.index('-MF') + 1] = str(o / (n + '.d'))
    c[c.index('-c')] = '-S'
    c[1:1] = ['-I' + str(o), '-include', str(o / 'regs.h')]
    c[-1:-1] = ['-g0', '-ffixed-x28', '-fno-ipa-ra', '-fno-optimize-sibling-calls']
    if profile == 'train':
        c[-1:-1] = [
            '-fprofile-dir=' + str(o / 'profiles'),
            '-fprofile-arcs',
            '-fprofile-info-section=ngb_training',
            '-fprofile-update=single',
        ]
    elif profile:
        c[-1:-1] = [
            '-fprofile-dir=' + str(o / 'profiles'),
            '-fprofile-use',
            '-fno-profile-values',
            '-fprofile-partial-training',
            '-Werror=missing-profile',
            '-Werror=coverage-mismatch',
            '-freorder-blocks-and-partition',
            '-fno-ipa-cp-clone',
        ]
    if local:
        c[-1] = str(o / n)
    c[-1:-1] = flags
    sp.run(c, cwd=WORK, check=True)
    symbols = public_symbols()
    pure = PRESERVED.union(preserve)
    asm = (o / (n + '.native.s')).read_text()
    (o / (n + '.native.s')).unlink()
    defs = set(re.findall(r'^\s*\.global\s+(\w+)', asm, re.M)) & symbols
    # Only branch and label references, never addresses placed in tables, use the fast ABI.
    lines = []
    for ln in asm.splitlines(True):
        mt = re.match(r'^\s*(bl|blr)\s+([^\s]+)', ln)
        if mt:
            op, t = mt.groups()
            local = t.removesuffix('.localalias')
            if t in symbols:
                ln = ln.replace(t, 'ngb_reg_' + t, 1)
            elif local in defs or t.startswith('.L') or t in pure or t in ('XMM_MEM', 'XMM_STORE'):
                pass
            else:
                ln = store + ln + load
        elif any(token in ln for token in ('.global', '.type', '.size', '.set')) or ln.rstrip().endswith(':'):
            ln = re.sub(
                r'(?<![\w.])((?:(?:sub_|d3d_orig_)[0-9A-F]+|xbe_entry_point))\b(?!\.)',
                lambda m: 'ngb_reg_' + m[1] if m[1] in defs else m[1],
                ln,
            )
        lines.append(ln)
    out = ''.join(lines)
    raw = out.splitlines(True)
    where = {ln.strip()[:-1]: i for i, ln in enumerate(raw) if ln.startswith('.L') and ln.strip().endswith(':')}
    for i, ln in enumerate(raw):
        m = re.fullmatch(r'\s*(tbz|tbnz)\s+([^,]+),\s*([^,]+),\s*(\.L\w+)\s*', ln)
        if m and abs(where[m[4]] - i) > 5900:
            inv = 'tbz' if m[1] == 'tbnz' else 'tbnz'
            raw[i] = f'\t{inv} {m[2]}, {m[3]}, .+8\n\tb {m[4]}\n'
    out = ''.join(raw)
    # Internal helpers are compiled with register globals, including out-of-line
    # functions selected by GCC. Their external slow paths already synchronize.
    (o / (n + '.s')).write_text(out)


def entry(o):
    symbols = public_symbols()
    f = o / 'entry.S'
    f.write_text(
        '.text\n'
        + ''.join(
            f'.section .text.{n},"ax",%progbits\n.p2align 2\n.global {n}\n.type {n},%function\n{n}:\n'
            + ' stp x29,x30,[sp,-96]!\n mov x29,sp\n stp x19,x20,[sp,16]\n stp x21,x22,[sp,32]\n stp x23,x24,[sp,48]\n stp x25,x26,[sp,64]\n stp x27,x28,[sp,80]\n adrp x26,ngb_fast_ram\n ldr x26,[x26,:lo12:ngb_fast_ram]\n adrp x27,opening_end4\n add x27,x27,:lo12:opening_end4\n adrp x28,g_regs\n add x28,x28,:lo12:g_regs\n'
            + load
            + f' bl ngb_reg_{n}\n'
            + store
            + ' ldp x19,x20,[sp,16]\n ldp x21,x22,[sp,32]\n ldp x23,x24,[sp,48]\n ldp x25,x26,[sp,64]\n ldp x27,x28,[sp,80]\n ldp x29,x30,[sp],96\n ret\n'
            + f'.size {n},.-{n}\n'
            for n in sorted(symbols)
        )
        + '.section .note.GNU-stack,"",%progbits\n'
    )
    sp.run(['/opt/devkitpro/devkitA64/bin/aarch64-none-elf-gcc', '-c', f, '-o', o / 'entry.o'], check=True)
    print('entry wrappers', len(symbols))


def assemble(out, obj):
    targets = set()
    s = obj.read_text()
    local = set(re.findall(r'^\s*\.type\s+([\w.]+), %function', s, re.M))

    def sub(m):
        op, t = m.groups()
        if op == 'blr':
            # The indirect ABI calls in the generated header invoke void(void) only.
            return '\tmov x16,' + t + '\n\tbl ngb_gate_indirect\n'
        if t == 'ngb_checkpoint':
            return '\tbl ngb_reg_checkpoint\n'
        if t in local:
            return '\tbl ' + t + '\n'
        if re.fullmatch(r'(?:sub_|d3d_orig_)[0-9A-F]+', t) or t in {
            'ngb_guest_scalar_fallback',
            'ngb_guest_pointer',
            'ngb_poll_due',
            'ngb_guest_high_vector',
            'ngb_vector_read_slow',
            'ngb_vector_write_slow',
            'ngb_ram_span',
            'd3d_hook',
            'd3d_after',
            'ngb_direct_mesh_scope',
            'ngb_direct_try_indexed',
            'ngb_direct_index_reference_done',
        }:
            targets.add(t)
            return '\tbl ngb_gate_' + t + '\n'
        return m[0]

    s = re.sub(re.escape(store) + r'\s*(bl|blr)\s+([^\s]+)\n' + re.escape(load), sub, s)
    dst = out / (obj.stem + '.gated.s')
    dst.write_text(s)
    sp.run([CC, '-c', dst, '-o', out / (obj.stem + '.o')], check=True)
    return targets


def gates(out, targets):
    a = out / 'gates.s'
    a.write_text(
        '.text\n'
        + ''.join(
            f'.global ngb_gate_{name}\n.type ngb_gate_{name},%function\nngb_gate_{name}:\n'
            + ' stp x29,x30,[sp,-16]!\n mov x29,sp\n'
            + store
            + (' blr x16\n' if name == 'indirect' else f' bl {name}\n')
            + load
            + f' ldp x29,x30,[sp],16\n ret\n.size ngb_gate_{name},.-ngb_gate_{name}\n'
            for name in sorted(targets | {'indirect'})
        )
        + '.section .note.GNU-stack,"",%progbits\n'
    )
    sp.run([CC, '-c', a, '-o', out / 'gates.o'], check=True)
    print('shared exit gates', len(targets))


def compile_group(out, names, header, flags, *, profile=False, preserve=(), gate=True):
    headers(out, header)

    def build(name):
        compile_unit(out, name, flags, local=True, profile=profile, preserve=preserve)
        if gate:
            assemble(out, out / (name + '.s'))

    with ThreadPoolExecutor(JOBS) as pool:
        list(pool.map(build, names))
