"""Find short runs of ordinary-RAM accesses in the generated guest.

Each run has an unmodified fallback. Group only straight-line operations
whose address expressions can also be proved by the target compiler.
"""
from collections import Counter, defaultdict
import re

REG = r'e(?:[abcd]x|[sd]i|[bs]p)'
NUMBER = r'(?:0x[0-9a-fA-F]+|[0-9]+)'
OFFSET = rf'(?: ([-+]) ({NUMBER}))?'
ACCESS = re.compile(rf'\b(S?MEM(?:32|8|16|F)|XMM_MEM)\(({REG}|{NUMBER}){OFFSET}\)')
PUSH = re.compile(r'PUSH32\(esp, (.*)\);$')
POP = re.compile(rf'POP32\(esp, ({REG})\);$')
STORE = re.compile(rf'XMM_STORE\(({REG}(?: [+-] {NUMBER})?), (xmm[0-7])\);')
ASSIGN = re.compile(rf'({REG}) = ({REG}){OFFSET};$')
WRITE = re.compile(rf'\b({REG})\s*(?:[-+*/%|&^<>]*=(?!=)|[+-]{{2}})|(?:SET_(?:LO|HI)(?:8|16))\(\(?({REG})\b')
STOP = re.compile(
    r'^(?:loc_|#|\}|\{)|\b(?:RECOMP_(?!PARITY|FP_PC)|return|goto|if|else|switch|while|break|'
    r'continue|static|register|uint(?:32|64)_t\s+\w|int\s+\w|recomp_|ngb_|sub_|sqrt|arm_|'
    r'XMM_(?:STORE|LOAD))|[?{}\\]|\+\+|--|&&|\|\|')
PURE = re.compile(
    r'S?MEM(?:32|8|16|F)|XMM_MEM|PUSH32|POP32|'
    r'XMM_(?:ZERO|SCALAR|SHUFFLE|MOVE_HIGH_TO_LOW)|'
    r'(?:SET_)?(?:LO|HI)\d+|ZX\d+|SX\d+|u?int\d+_t|sizeof|BSWAP\d+|RECOMP_PARITY8')


def offset(match):
    return int(match[4], 0) * (-1 if match[3] == '-' else 1) if match[3] else 0


def width(kind):
    return 16 if kind == 'XMM_MEM' else 1 if kind.endswith('8') else 2 if kind.endswith('16') else 4


# Only these side exits can be evaluated entirely from the local flags.
# Labels always start a fresh run. Taken edges publish the current state.
SIDE_EXIT = re.compile(
    r'if \((?:CMP_(?:EQ|NE|B|AE|BE|A)\(_fa, _fb\)|CMP_(?:L|GE|LE|G)\(_fas, _fbs\)|'
    r'\(_fa (?:==|!=) 0\))\) goto loc_[0-9A-F]{8};')


def parse(line):
    text = line.strip()
    if not text:
        return ''
    # The compiler can reverse commutative operands or eliminate dead
    # arithmetic when registers live in locals. Retain the original order
    # for x87 and SSE math, including NaN payloads and exception flags.
    if re.search(r'\b(?:fp_|g_fp_|_fc[ab]|RECOMP_FP_PC|float|double|XMM_(?:ADD|SUB|MUL|DIV))', text):
        return None
    if '.f[' in text and not re.fullmatch(
            rf'(?:xmm[0-7]\.f\[[0-3]\]|MEMF\((?:{REG}|{NUMBER}){OFFSET}\)) = '
            rf'(?:xmm[0-7]\.f\[[0-3]\]|MEMF\((?:{REG}|{NUMBER}){OFFSET}\));', text):
        return None
    if text in ('g_ebp = ebp;', 'g_seh_ebp = ebp;', 'ebp = g_ebp;', 'ebp = g_seh_ebp;'):
        return text
    if SIDE_EXIT.fullmatch(text):
        return text
    store = STORE.fullmatch(text)
    if store:
        text = f'XMM_MEM({store[1]}) = {store[2]};'
    if STOP.search(text) or ';' in text[:-1] or not text.endswith(';'):
        return None
    if re.search(rf'\b(?:g_{REG}|g_xmm[0-9]|RECOMP_REGS)\b|&\s*{REG}\b', text):
        return None
    if any(not PURE.fullmatch(op) for op in re.findall(r'\b(\w+)\s*\(', text)):
        return None
    if len(ACCESS.findall(text)) != len(re.findall(r'\b(?:S?MEM\w*|XMM_MEM)\(', text)):
        return None
    if 'PUSH32' in text and not PUSH.fullmatch(text):
        return None
    if 'POP32' in text and (not POP.fullmatch(text) or POP.fullmatch(text)[1] == 'esp'):
        return None
    for item in ACCESS.finditer(text):
        if item[2][0] != 'e':
            # Only literals in the static image are safe without a runtime check.
            if item[1] == 'XMM_MEM' or item[3] or not 0x8000 <= int(item[2], 0) <= 0xfffffc:
                return None
    return text


class Block:
    def __init__(self):
        self.bases = {r: (r, 0) for r in 'eax ebx ecx edx esi edi esp ebp'.split()}
        self.refs = defaultdict(list)
        self.aligned = None
        self.raw = []
        self.fast = []

    def append(self, line, text):
        # Every reference uses an entry register plus a signed displacement.
        # Stop before an unknown base and start a fresh block at this line.
        values = defaultdict(list)
        push, pop = PUSH.fullmatch(text), POP.fullmatch(text)
        if (push or pop) and 'esp' not in self.bases:
            return False
        if any(m[2][0] == 'e' and m[2] not in self.bases for m in ACCESS.finditer(text)):
            return False

        def ref(reg, kind, displacement, expr):
            base, pos = self.bases[reg]
            index = len(self.refs.get(base, [])) + len(values[base])
            values[base].append((pos + displacement, kind, expr))
            return f'@@{base}_{index}@@'

        def convert(m):
            if m[2][0] != 'e':
                # A nonzero page marker implies valid RAM. parse() has
                # already rejected all literals outside the static image.
                return f'(((window_{m[1]}*)(ngb_fast_ram+{m[2]}))->value)'
            return ref(m[2], m[1], offset(m), m[0].split('(', 1)[1][:-1])

        if push:
            value = ACCESS.sub(convert, push[1])
            dst = ref('esp', 'MEM32', -4, 'esp')
            result = '{uint32_t pv_=(uint32_t)(' + value + ');esp-=4;' + dst + '=pv_;}'
        elif pop:
            result = pop[1] + '=' + ref('esp', 'MEM32', 0, 'esp') + ';esp+=4;'
        else:
            result = ACCESS.sub(convert, text)
        for base, refs in values.items():
            offsets = [v[0] for v in self.refs.get(base, []) + refs]
            if max(offsets) - min(offsets) > 8176 or min(offsets) < -65535 or max(offsets) > 65535:
                return False
        for base, refs in values.items():
            self.refs[base].extend(refs)
        move = ASSIGN.fullmatch(text)
        if (text == 'esp = esp & 0xFFFFFFF0u;' and self.aligned is None and
                self.bases.get('esp', (None,))[0] == 'esp'):
            # The prologue rounds its stack down by at most fifteen bytes.
            # Save the displacement before that instruction. Old aliases
            # (notably EBP) still name the incoming, unrounded stack.
            self.aligned = self.bases['esp'][1]
            self.bases['esp'] = 'frame', 0
        elif push or pop:
            base, pos = self.bases['esp']
            self.bases['esp'] = base, pos + (-4 if push else 4)
            if pop:
                self.bases.pop(pop[1], None)
        elif move and move[2] in self.bases:
            base, pos = self.bases[move[2]]
            self.bases[move[1]] = base, pos + offset(move)
        else:
            for changed in WRITE.finditer(text):
                self.bases.pop(changed[1] or changed[2], None)
        self.raw.append(line)
        self.fast.append(result)
        return True

    def emit(self, low_span=False):
        original = ''.join(self.raw)
        if sum(map(len, self.refs.values())) < len(self.refs) + 1 or len(self.raw) > 160:
            return original
        decl, marks, align = [], [], []
        code = '\n'.join(self.fast)
        for base, refs in self.refs.items():
            # Whichever byte of the middle page is selected, leave room
            # for a complete vector, including a displacement of +4080.
            first, last = min(r[0] for r in refs), max(r[0] for r in refs)
            origin = max(last - 4080, min(first + 4096, 0))
            assert -4096 <= first - origin and last - origin <= 4080
            if base == 'esp' and 'frame' in self.refs and origin != 0:
                return original
            name = 'run_' + base
            anchor = base
            if base == 'frame':
                assert self.aligned is not None
                anchor = f'((esp + ({self.aligned})) & 0xfffffff0u)'
                # A single low-page tag covers every signed displacement
                # in this range, including the extreme alignment case.
                if self.aligned + first - 15 < -4096 or self.aligned + last > 4080:
                    return original
                origin = 0
            decl.append(f'const uint32_t {name}={anchor}+({origin});')
            limit = f'reg_ends[{name}>>12]'
            size, delta = max((width(kind), pos - origin) for pos, kind, _ in refs)
            # Physical accesses must stay within individual pages. Alignment
            # of the widest access must prove alignment of every smaller one.
            aligned = all((pos - origin - delta) % width(kind) == 0 for pos, kind, _ in refs)
            if base == 'frame':
                if 'esp' not in self.refs:
                    marks.append('(reg_ends[esp>>12]<<1)')
                address = name
            elif low_span or base in ('esp', 'ebp') or not aligned:
                marks.append(f'({limit}<<1)')
                address = name
            else:
                marks.append(limit)
                address = f'({name}&0x7fffffffu)'
                if size > 1:
                    align.append(f'!(({name}+({delta}))&{size - 1})')
            for index, (pos, kind, expr) in enumerate(refs):
                expected = f'{name}+({pos - origin})'
                direct = f'(uintptr_t)(ngb_fast_ram+{address})+({pos - origin})'
                # If GCC cannot prove an address, fail the build. A fallback
                # call with guest registers still held in locals is unsafe.
                ptr = f'((uint32_t)({expr})=={expected} ? {direct} : (ngb_address_unproven(),(uintptr_t)0))'
                qualifier = ''
                value = f'((({qualifier}window_{kind}*){ptr})->value)'
                code = code.replace(f'@@{base}_{index}@@', value)
        assert '@@' not in code
        locals_, publish = [], []
        for reg in sorted(set(re.findall(rf'\b(?:{REG}|xmm[0-7])\b', code))):
            kind = 'RecompXmm' if reg.startswith('xmm') else 'uint32_t'
            local = 'local_' + reg
            locals_.append(f'{kind} {local}={reg};')
            publish.append(f'{reg}={local};')
            code = re.sub(r'\b' + reg + r'\b', local, code)
        if 'goto ' in code:
            code = re.sub(r'goto loc_[0-9A-F]{8};',
                          lambda m: '{' + ''.join(publish) + m[0] + '}', code)
        guard = ' && '.join(['(' + ' & '.join(marks) + ' & 2u)!=0'] + align)
        return ('{\n' + '\n'.join(decl) + '\nif(__builtin_expect(' + guard + ',1)) {\n' +
                '\n'.join(locals_) + '\n' + code + '\n' + '\n'.join(publish) +
                '\n} else {\n' + original + '}\n}\n')


# Prefer the ordinary-RAM test at frequent sites with no observed
# physical accesses. This is only a code generation choice. Bit 0 still
# has to prove the full low span on every visit. Other mappings, including
# all physical aliases, use the original per-operand checks.
_LOW_SPAN_ENTRIES = frozenset("""
    00011270 000150A0 00024160 00027480 00027650 00029140 000299D0 00029D30 0002A370
    0002A950 0002AB00 00031010 00032770 00033C00 00035210 00035A00 00035F60 00036530
    00036D80 00037260 000380E0 00039030 0003BFD0 0003C310 0003C7F0 0003C8B0 000772B0
    000C2FD0 000C30C0 000E0C20 000F0320 000F0D40 000F76C0 000F7A50 000F8F10 000FE2C0
    000FE360 000FEE10 000FF1A0 001041E0 00126FA0 00127290 00127370 00132250 0013CB30
    0013DC10 0013DD60 0013DE30 0013EA20 0013EAD0 00144210 00146550 00146E70 00146F90
    00147760 00147F10 00148120 001482B0 00149620 0014BEE0 0014E720 0014E790 0014E8E0
    001505D0 001511D0 00151280 00151340 00154E40 00165F00 0016A190 0016D370 0016EBE0
    0018A8F0 0018D290 0018EEE0 0018F9B0 00191030 00191210 00192DF0 001936C0 00193720
    001979C0 001BDA20 001CA700 001CBBF0 001CC300 001CC7E0 001CC9B0 001CCB20 001D4F20
    001D6180 001D6430 0029F890 002CD950 002E4630 002E7EE0 002EA260 00303E90 003041D0
    00304820 003058E0 00308D80 00308EB0 00309B40 0030C2A0 003172B0 00320D90 00335580
    00337BC0 0037A480
""".split())


# Apply the same three-page check as the stack operands to common
# register bases. This selection is a performance hint only. A changed
# mapping still uses the exact address and access width in the scalar gate.
_SCALAR_BASE = re.compile('\\b(S?MEM(?:32|8|16|F))\\((e(?:[abcd]x|[sd]i))(?: ([+-]) (0x[0-9A-Fa-f]+|\\d+))?\\)')
_ORDINARY_BASES = {
    '00011150': ('eax',),
    '000111A0': ('eax',),
    '00016300': ('ecx', 'edi'),
    '0001C220': ('eax',),
    '0001C260': ('eax',),
    '0001FB60': ('ecx',),
    '00020040': ('ebx',),
    '00028E10': ('ecx',),
    '00029D30': ('esi',),
    '0002A950': ('edi',),
    '0002BF70': ('eax',),
    '00032770': ('eax', 'ecx'),
    '00032C90': ('ecx',),
    '00034E70': ('eax',),
    '00035A00': ('esi',),
    '00035C70': ('eax', 'ecx'),
    '00035F60': ('eax',),
    '00036400': ('eax',),
    '00036530': ('ebx',),
    '00039030': ('eax', 'edx', 'esi'),
    '0003C310': ('esi',),
    '0003C7F0': ('eax',),
    '0003C8B0': ('eax', 'ecx', 'edi', 'edx', 'esi'),
    '00053770': ('esi',),
    '000A20F0': ('eax',),
    '000E3B40': ('esi',),
    '000F8F10': ('esi',),
    '000F9A00': ('eax',),
    '000FE360': ('edi',),
    '000FF1A0': ('edi',),
    '001041E0': ('eax', 'ebx'),
    '001072C0': ('esi',),
    '00126F70': ('eax',),
    '00127290': ('esi',),
    '00127370': ('edi',),
    '0013CB30': ('esi',),
    '0013DE30': ('esi',),
    '0013EAD0': ('edi',),
    '0013ED30': ('eax',),
    '0013F960': ('ecx', 'edx'),
    '0013FED0': ('edx',),
    '00140590': ('ecx', 'edi'),
    '00145EE0': ('esi',),
    '00147DF0': ('edx',),
    '00149620': ('esi',),
    '0014BEE0': ('eax',),
    '0014E790': ('edx',),
    '0014E8E0': ('ebx', 'edx', 'esi'),
    '00150310': ('edi',),
    '00151280': ('eax', 'edx'),
    '00151590': ('edi',),
    '00151700': ('eax',),
    '00155B90': ('eax',),
    '0016A190': ('esi',),
    '0016D370': ('ebx', 'edi'),
    '0018A4B0': ('eax',),
    '0018A8F0': ('esi',),
    '0018C9C0': ('ecx',),
    '0018EEE0': ('ebx',),
    '0018F9B0': ('eax', 'ecx'),
    '00190DE0': ('ecx',),
    '00191030': ('eax',),
    '001910D0': ('ebx', 'edi', 'esi'),
    '00191210': ('eax', 'ebx', 'edi', 'esi'),
    '001979C0': ('edi', 'esi'),
    '00197E00': ('eax',),
    '00198C80': ('ecx',),
    '001BB550': ('eax',),
    '001BC8F0': ('ebx',),
    '001C2FE0': ('ecx',),
    '001C94F0': ('edi', 'edx'),
    '001CA700': ('ecx', 'edi'),
    '001CA790': ('eax',),
    '001CB110': ('edx', 'esi'),
    '001CBD00': ('ecx',),
    '001CBED0': ('esi',),
    '001CC430': ('esi',),
    '001CC4D0': ('eax', 'esi'),
    '001CC7E0': ('eax', 'esi'),
    '001CCB20': ('ecx',),
    '001D4FF0': ('edx',),
    '001D5190': ('eax',),
    '001D6180': ('edx',),
    '001D6430': ('eax', 'edi'),
    '001D7810': ('eax',),
    '001D9610': ('edi',),
    '001DBE30': ('edx',),
    '00297F80': ('edx',),
    '002E2210': ('eax',),
    '002E3B60': ('esi',),
    '002E3BD0': ('ecx',),
    '002E40A0': ('esi',),
    '002E4230': ('eax', 'edx'),
    '002E4630': ('esi',),
    '00303E90': ('eax', 'esi'),
    '00304820': ('edi', 'esi'),
    '00304AA0': ('eax',),
    '00304ED0': ('eax', 'ecx'),
    '00305490': ('eax', 'ecx'),
    '00308130': ('edi',),
    '00308890': ('eax',),
    '00308D80': ('edx',),
    '00308EB0': ('ecx',),
    '00309A30': ('ecx',),
    '0030C1A0': ('esi',),
    '0030C2A0': ('eax',),
    '0030C9D0': ('esi',),
    '0030D380': ('eax', 'ecx'),
    '0030D630': ('ecx',),
    '0030DA60': ('eax',),
    '0030DF60': ('eax', 'ecx'),
    '0030DFD0': ('eax', 'ecx'),
    '00312AA0': ('esi',),
    '00317030': ('esi',),
    '003173B0': ('eax',),
    '0033EB50': ('esi',),
    '00370843': ('eax',),
    '0037A480': ('eax', 'ecx'),
}


def transform(raw):
    entry = re.match(r'void sub_([0-9A-F]{8})\(void\)', raw)
    low_span = bool(entry and entry[1] in _LOW_SPAN_ENTRIES)
    # Separate operations which the lifter prints on one line. Never cross
    # labels, unconditional branches, polls, calls or unsupported operations.
    body = re.sub(r'/\*.*?\*/', '', raw, flags=re.S)
    body = re.sub(r'(PUSH32\(esp, [^;]+;) (RECOMP_ABI_CALL\()', r'\1\n    \2', body)
    body = re.sub(r'(;)[ \t]+(_f(?:[abc]s?|cf)\s*=)', r'\1\n    \2', body)
    body = re.sub(r'^( +)(g_(?:seh_)?ebp = ebp;)[ \t]+(g_(?:seh_)?ebp = ebp;)',r'\1\2\n\1\3',body,flags=re.M)
    # Single-use labels mark the natural fallthrough after a condition.
    # Leave every jump target, indirect label, and polling boundary intact.
    labels = Counter(re.findall(r'\bloc_[0-9A-F]{8}\b', body))
    body = re.sub(r'^(loc_[0-9A-F]{8}): ;[ \t]*$',
                  lambda m: m[0] if labels[m[1]] != 1 else '', body, flags=re.M)
    output = []
    block = Block()
    for line in body.splitlines(True):
        text = parse(line)
        if text is not None and block.append(line, text):
            continue
        output.append(block.emit(low_span))
        block = Block()
        if text is None or not block.append(line, text):
            output.append(line)
    output.append(block.emit(low_span))
    regs = _ORDINARY_BASES.get(entry[1]) if entry else None
    if not regs:
        return ''.join(output)

    def convert(m):
        d = offset(m)
        if m[2] not in regs or not -4096 <= d <= 4092:
            return m[0]
        return f'A_{m[1]}({m[2]},{d})'

    # Keep grouped operations and their entire fallback unchanged.
    return ''.join(part if part.startswith('{\nconst uint32_t run_')
                   else _SCALAR_BASE.sub(convert, part) for part in output)
