"""Compare the compiled fast and fallback bodies of every selected run.

Run in the ARM64 Linux replay container after build.py guest. All guest
fragments stay in a temporary directory. The test never starts the title.
"""
from pathlib import Path
import re
import subprocess
import tempfile

from guarded_guest import PARTS, checked_metadata

here = Path(__file__).resolve().parent
root = here.parents[3]
runtime = root / 'packaging/switch/runtime/direct'
base = root / 'build/switch-runtime'
guarded = base / 'core-perf/native-xdk/guarded'
types = (base / 'gen/recomp_types.h').read_text()


def snippet(start, end):
    a = types.index(start)
    return types[a:types.index(end, a) + len(end)] + '\n'


def header():
    src = '#include <stdint.h>\n'
    src += snippet('typedef union RecompXmm', '} RecompXmm;')
    src += types[types.index('#define CMP_EQ('):types.index('/* TEST-based conditions')]
    for op in ('ZERO', 'SCALAR', 'SHUFFLE', 'MOVE_HIGH_TO_LOW'):
        src += snippet('static inline RecompXmm XMM_' + op + '(', '\n}')
    src += '\n'.join(re.findall(r'^#define (?:[SZ]X|(?:SET_)?(?:LO|HI))(?:8|16)\(.+$', types, re.M)) + '\n'
    src += snippet('#define PUSH32(', '\n} while(0)')
    src += snippet('#define POP32(', '\n} while(0)')
    spans = (runtime / 'game_spans.h').read_text()
    src += spans[spans.index('#define ACCESS_TYPE'):spans.index('#define STACK_FIELD')]
    src += """
typedef struct {
    uint32_t regs[8];
    RecompXmm vec[8];
    uint32_t frame, seh, flags[5], target;
} Snapshot;
typedef void (*Run)(Snapshot *, unsigned char *);
#define g_ebp (ctx->frame)
#define g_seh_ebp (ctx->seh)
#define ngb_address_unproven() __builtin_trap()
#define A_PUSH32 PUSH32
#define A_POP32 POP32
#define XMM_STORE(a, v) (XMM_MEM(a) = (v))
"""
    for i, name in enumerate('eax ebx ecx edx esp ebp esi edi'.split()):
        src += f'#define {name} (ctx->regs[{i}])\n#define xmm{i} (ctx->vec[{i}])\n'
    for kind in ('MEM8', 'MEM16', 'MEM32', 'MEMF', 'SMEM8', 'SMEM16', 'SMEM32', 'XMM_MEM'):
        src += f'#define {kind}(a) (((volatile window_{kind}*)(ngb_fast_ram+(uint32_t)(a)))->value)\n'
        src += f'#define A_{kind}(a, d) {kind}((a)+(d))\n'
    return src


def pairs():
    pattern = re.compile(r'\{\n((?:const uint32_t run_[^\n]+\n)+)if\(__builtin_expect[^\n]+\n'
                         r'(.*?)\n\} else \{\n(.*?)^\}', re.M | re.S)
    for i in range(PARTS):
        path = guarded / f'recomp_{i:04}.c'
        src = path.read_text()
        found = list(pattern.finditer(src))
        assert len(found) == src.count('if(__builtin_expect(') and found
        for m in found:
            start = src.rfind('void sub_', 0, m.start())
            address = src[start + 9:start + 17]
            yield address, m[3], m[1] + m[2]


def build(folder):
    checked_metadata(root, guarded)
    runs = list(pairs())
    literals = [sorted(set(int(h, 0) for h in re.findall(r'\bS?MEM\w*\((0x[0-9a-fA-F]+|\d+)\)', slow)))
                for _, slow, _ in runs]
    tables = (f'#define BLOCKS {len(runs)}\nstatic const unsigned guest[BLOCKS] = {{' +
              ','.join('0x' + address for address, _, _ in runs) + '};\n' +
              f'static const unsigned image[BLOCKS][{max(map(len, literals)) + 1}] = {{\n' +
              ',\n'.join('{' + ','.join(map(str, row + [0])) + '}' for row in literals) + '};\n')
    (folder / 'cases.h').write_text(tables)
    (folder / 'fields.h').write_text(header())
    for side in range(2):
        text = ['#include "fields.h"']
        for i, pair in enumerate(runs):
            text.append(f'static void run{i}(Snapshot *ctx, unsigned char *ngb_fast_ram) {{')
            text.append('uint32_t _fa=ctx->flags[0], _fb=ctx->flags[1];\n'
                        'int32_t _fas=ctx->flags[2], _fbs=ctx->flags[3]; int _cf=ctx->flags[4];')
            body = re.sub(r'goto loc_([0-9A-F]{8});', r'{ ctx->target=0x\1; goto finish; }', pair[side + 1])
            text.append('ctx->target=0;')
            text.append(body)
            text.append('finish: ;')
            text.append('ctx->flags[0]=_fa; ctx->flags[1]=_fb; ctx->flags[2]=_fas; '
                        'ctx->flags[3]=_fbs; ctx->flags[4]=_cf;\n}')
        text.append(f'Run side{side}[] = {{' + ','.join(f'run{i}' for i in range(len(runs))) + '};')
        (folder / f'side{side}.c').write_text('\n'.join(text) + '\n')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='ngb-guarded-blocks-') as temp:
        build(Path(temp))
        subprocess.run(['cc', '-O2', '-ffp-contract=off', '-fno-fast-math', '-fno-strict-aliasing',
                        '-I', temp, 'side0.c', 'side1.c', here / 'test_guarded_blocks.c', '-o', 'check'],
                       cwd=temp, check=True)
        subprocess.run(['./check'], cwd=temp, check=True)
