"""Keep the trained branch graph only until GCC finishes applying the profile."""
from collections import Counter
import re


# The old profiles count a conditional branch every time the index advances.
# GCC must see that branch to use the profile and reproduce the native hook
# locations. Remove the complete TLS update before assembling the final code.
_COUNTER = re.compile(
    r'\tbl\t__aarch64_read_tp\t// aarch64_load_tp_soft\n'
    r'\tadd\t(x\d+), x0, #:tprel_hi12:(_spin\.\d+), lsl #12\n'
    r'\tadd\t(x\d+), \1, #:tprel_lo12_nc:\2\n'
    r'\tldr\t(w\d+), \[\3\]\n'
    r'\tadd\tw(\d+), \4, 1\n'
    r'\tstr\tw\5, \[\3\]\n'
    r'\ttst\tx\5, 1023\n'
    r'\tb(eq|ne)\t(\.L\d+)\n')
_PAUSE = re.compile(
    r'\tmov\tw0, (\d+)\n\tmovk\tw0, (0x[\da-f]+), lsl 16\n'
    r'(?:\t(?:str|stp)[^\n]*\n){4,8}\tbl\trecomp_spin_pause\n')


def remove_profile_counters(source, assembly):
    # These specific profile groups contain only walks. Refuse mixed input
    # or a changed code shape rather than risk skipping a real wait.
    walks = Counter(int(v, 16) for v in re.findall(r'RECOMP_WALK\(0x([0-9A-F]+)u\)', source))
    calls = Counter(int(lo) | int(hi, 16) << 16 for lo, hi in _PAUSE.findall(assembly))
    if 'RECOMP_SPIN(' in source or walks != calls or sum(walks.values()) != assembly.count('recomp_spin_pause'):
        raise ValueError('Unexpected wait or mismatched traversal sites in the trained guest')

    def proceed(m):
        # Nonzero means continue. An EQ branch targets the cold pause path.
        return '\tb\t' + m[7] + '\n' if m[6] == 'ne' else ''

    assembly, count = _COUNTER.subn(proceed, assembly)
    if count != sum(walks.values()) or ':_spin.' in assembly:
        raise ValueError('Unexpected traversal counter in the trained guest')
    return assembly.replace('\tbl\trecomp_spin_pause\n', '')
