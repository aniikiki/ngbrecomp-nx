"""Compare vector helpers with the exact ARM routines retained by the player."""
from pathlib import Path
import subprocess
import tempfile

from guest_cpu import link_vectors, MOTION_ENTRIES, VECTOR_UNITS

here = Path(__file__).resolve().parent
root = here.parents[3]
core = root / 'build/switch-runtime/core-perf/opening-full-page'
runtime = root / 'packaging/switch/runtime/direct'

with tempfile.TemporaryDirectory(prefix='ngb-vectors-') as tmp:
    out = Path(tmp)
    link = ['cc', *(str(core / f'recomp_{unit:04}.c.o') for unit, _, _ in VECTOR_UNITS)]
    link_vectors(root, out, link, 'cc')
    keep = ['-ungb_original_' + addr for _, _, addresses in VECTOR_UNITS for addr in addresses]
    keep.append('-ungb_reg_sub_001D9D20')
    keep.append('-ungb_reg_sub_00304820')
    keep.extend('-ungb_reg_sub_' + addr for addr in MOTION_ENTRIES)
    wrappers = [x for x in link if x.startswith('-Wl,')]
    link = [x for x in link if x not in wrappers]
    link.append(str(core / 'recomp_0005.c.o'))
    link.append(str(core.parent / 'opening-partition-pgo/recomp_0029.c.o'))
    link.append(str(core.parent / 'native-material-pgo/recomp_0028.c.o'))
    link.append(str(core.parent / 'native-material-pgo/recomp_0016.c.o'))
    reference = out / 'reference.o'
    subprocess.run(['ld', '-r', '--gc-sections', *keep, *link[2:], '-o', reference], check=True)
    subprocess.run(['objcopy', '--strip-unneeded', reference], check=True)
    gates = (here / 'test_bounds.S').read_text().replace('ngb_reg_checkpoint', 'unused_checkpoint')
    # Count only the candidate's fallbacks. Preserve its private register ABI.
    aliases = []
    for addr in ('001D9D20', '00304820', *MOTION_ENTRIES):
        symbol = '__wrap_ngb_reg_sub_' + addr if addr in ('001D9D20', '00304820') else 'fallback_' + addr
        if addr not in ('001D9D20', '00304820'):
            aliases.append('--redefine-sym=__real_ngb_reg_sub_' + addr + '=' + symbol)
        gates += f"""
.text
.global {symbol}
{symbol}:
    adrp x9, fallbacks
    ldr w10, [x9, :lo12:fallbacks]
    add w10, w10, 1
    str w10, [x9, :lo12:fallbacks]
    b __real_ngb_reg_sub_{addr}
"""
    subprocess.run(['objcopy', *aliases, link[1]], check=True)
    (out / 'gates.S').write_text(gates)
    binary = out / 'test'
    subprocess.run(['cc', '-no-pie', '-O2', reference, link[1], out / 'gates.S',
                    here / 'test_game_vectors.c', runtime / 'game_checkpoint.S',
                    '-Wl,--wrap=ngb_reg_sub_001D9D20', '-Wl,--wrap=ngb_reg_sub_00304820',
                    *wrappers, '-lm', '-o', binary], check=True)
    subprocess.run([binary], check=True)
