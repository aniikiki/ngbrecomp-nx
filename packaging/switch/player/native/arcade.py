"""Build the arcade's own CPU, video, sound and input cores from the second XBE.

The two XBE builds have identical instructions in these routines. Their three
different operands are in the XDK pause menu, outside the selected ranges.
Keep this guest's registers, RAM, calls and generated headers private.
"""
from pathlib import Path
import re
import shutil
import subprocess as sp


def extract(root, output, source=None):
    source = source or root / 'src/recomp/gen_trilogy'
    if not (source / 'recomp_funcs.h').is_file():
        raise FileNotFoundError('Run tools/pipeline_trilogy.sh before building the Switch player')
    output.mkdir(exist_ok=True)
    for name in ('recomp_types.h', 'recomp_regs.h', 'recomp_funcs.h'):
        shutil.copyfile(source / name, output / name)
    entries = {}
    for file in sorted(source.glob('recomp_0*.c')):
        for match in re.finditer(r'void sub_([0-9A-F]+)\(void\)\n\{.*?\n\}', file.read_text(), re.S):
            va = int(match[1], 16)
            # Exclude XDK presentation, DirectSound, controller enumeration and CRT.
            if (0x11000 <= va < 0x20fd0 or 0x23a20 <= va < 0x27330 or
                    0x27dd0 <= va < 0x4b800 or va == 0x67498):
                entries[va] = match[0]
    required = {0x26080, 0x23dd0, 0x24370, 0x24740, 0x25bf0, 0x67498}
    if not required.issubset(entries):
        raise ValueError('Missing arcade entry points. Regenerate with tools/pipeline_trilogy.sh')
    calls = {int(s, 16) for body in entries.values() for s in re.findall(r'\bsub_([0-9A-F]+)', body)}
    crt = {0x666d7, 0x666ee, 0x6662c, 0x666e9, 0x666fc, 0x67728}
    # Unreachable branches into unresolved guest code must fail locally.
    with (output / 'arcade_names.h').open('w') as names:
        for va in sorted(calls | entries.keys()):
            names.write(f'#define sub_{va:08X} arcade_sub_{va:08X}\n')
    with (output / 'arcade_table.inc').open('w') as table:
        table.write('static const struct { uint32_t address; void (*fn)(void); } entries[] = {\n')
        for va in entries:
            table.write(f'    {{0x{va:x}, sub_{va:08X}}},\n')
        table.write('};\n')
        for va in sorted(calls - entries.keys() - crt):
            table.write(f'void sub_{va:08X}(void) {{ arcade_fault(); }}\n')
    parts = []
    bodies = list(entries.values())
    for start in range(0, len(bodies), 300):
        path = output / f'part{start}.c'
        path.write_text('#include "guest.h"\n' + '\n'.join(bodies[start:start+300]))
        parts.append(path)
    return parts


def link_arcade(root, output, link, cc, objcopy, source=None):
    runtime = root / 'packaging/switch/runtime'
    src = runtime / 'arcade'
    folder = output / 'arcade'
    parts = extract(root, folder, source)
    flags = ['-std=gnu11', '-O2', '-fno-strict-aliasing', '-fwrapv', '-ffp-contract=off', '-fvisibility=hidden',
             '-I'+str(folder), '-I'+str(src), '-I'+str(runtime)]
    if str(cc).endswith('aarch64-none-elf-gcc'):
        flags += ['-D__SWITCH__', '-DNGB_PLAYER_BUILD', '-I/opt/devkitpro/libnx/include',
                  '-fPIC', '-mtp=soft', '-ffunction-sections', '-fdata-sections', '-mtune=cortex-a57']
    objects = []
    for source in [*parts, src/'machine.c', src/'player.c', src/'entry.S']:
        obj = folder / (source.name + '.o')
        options = [] if source.suffix == '.S' else flags
        sp.run([cc, *options, '-c', source, '-o', obj], check=True)
        objects.append(str(obj))
    # One vtable entry, one direct call within unit 13. --wrap alone cannot
    # interpose that local call. Preserve both original non-launch paths.
    inputs = [s for s in link if s.endswith('.o') and Path(s).is_absolute()]
    nm = str(objcopy).removesuffix('objcopy') + 'nm'
    listing = sp.check_output([nm, '-A', '-g', '--defined-only', *inputs], text=True)
    for unit, entry in ((12, '00174B90'), (13, '0017CC80')):
        owner, = [line.split()[0].rsplit(':', 1)[0] for line in listing.splitlines()
                  if line.endswith(' T ngb_reg_sub_' + entry)]
        index = link.index(owner)
        retained = folder / f'retained{unit}.o'
        sp.run([objcopy, '--weaken-symbol=ngb_reg_sub_' + entry, '--add-symbol',
                f'ngb_original_{entry}=.text.sub_{entry}:0,global,function', link[index], retained], check=True)
        link[index] = str(retained)
    link[1:1] = objects
