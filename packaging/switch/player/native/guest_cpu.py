"""Build the private register ABI helpers used by the player and host replay."""
import gzip
import hashlib
from pathlib import Path
import re
import struct
import subprocess


def verify_player_calls(binary, symbol_file, intercepted):
    """Check the linked player. A replacement body can hide a previously installed helper."""
    if binary[16:20] != b'NRO0' or len(set(intercepted)) != 226:
        raise ValueError('Expected a player NRO and the complete XDK entry list')
    functions = {}
    with gzip.open(symbol_file, 'rt') as stream:
        for line in stream:
            row = line.split()
            if len(row) == 4 and row[2] in ('t', 'T', 'W'):
                functions[row[3]] = int(row[0], 16), int(row[1], 16)
            elif len(row) == 3 and row[1] == 'T' and row[2].startswith(('ngb_original_', 'ngb_mission_')):
                # objcopy aliases name the retained entry without a size.
                # Use them only as branch destinations.
                functions[row[2]] = int(row[0], 16), 0

    def check(source, target, expected=1):
        if source not in functions or not functions[source][1] or target not in functions:
            raise ValueError(f'Missing player entry for {source} -> {target}')
        start, size = functions[source]
        dest = functions[target][0]
        count = 0
        # An AArch64 B/BL encodes a signed, word-scaled 26-bit displacement.
        for pc in range(start, start + size, 4):
            word, = struct.unpack_from('<I', binary, pc)
            if word >> 26 in (0x05, 0x25):
                delta = word & 0x3ffffff
                if delta & (1 << 25):
                    delta -= 1 << 26
                count += pc + 4 * delta == dest
        if count != expected:
            raise ValueError(f'{source} has {count} branches to {target}, expected {expected}')

    # A stale retained object can reintroduce a counter even after a new
    # lift. Check the mission scan, two hot searches and the render list.
    for address in ('002FB900', '00034A10', '00016270', '00307B80'):
        check('ngb_reg_sub_' + address, 'recomp_spin_pause', 0)
    check('ngb_reg_sub_0037DAAE', 'recomp_spin_pause')

    for address in intercepted:
        entry = f'sub_{address:08X}'
        # Named hooks first dispatch through the public D3D wrapper.
        if 'ngb_reg_' + entry not in functions:
            original = f'd3d_orig_{address:08X}'
            check(entry, original)
            entry = original
        check(entry, 'ngb_reg_' + entry)
        check('ngb_reg_' + entry, 'ngb_d3d_native_entry')

    # Both the options vtable and the cabinet's local call must reach the
    # new hand-off before either path tears down the running title.
    check('sub_00174B90', 'ngb_reg_sub_00174B90')
    check('ngb_reg_sub_00174B90', 'ngb_arcade_options')
    check('ngb_reg_sub_00174B90', 'ngb_original_00174B90')
    check('ngb_reg_sub_0017CAF0', 'ngb_reg_sub_0017CC80')
    check('ngb_reg_sub_0017CC80', 'ngb_arcade_cabinet')
    check('ngb_reg_sub_0017CC80', 'ngb_original_0017CC80', 2)

    # Settings handlers also wrap retail code. Retaining the wrapper's
    # symbol and size alone does not prove its branch still reaches the
    # hand-written implementation (e.g. the cutscene Start handler).
    handlers = {name for name in functions if name.startswith('ngbs_sub_')}
    if len(handlers) != 30 or 'ngbs_sub_001DBEE0' not in handlers:
        raise ValueError('Incomplete settings handler list')
    for name in sorted(handlers):
        check('ngb_reg_' + name.removeprefix('ngbs_'), name)
    if 'ngb_reg_sub_00175A00' not in functions or 'ngbs_sub_00175A00' in functions:
        raise ValueError('Expected the original mission loop without a sampling wrapper')
    for address in ('0003C3D0', '00015F10', '002E5820'):
        check('ngb_reg_sub_' + address, 'ngb_original_' + address)

    # A rejected fast path must still be able to reach its original body.
    check('ngb_reg_sub_0003B420', 'ngb_original_rule')
    check('ngb_reg_sub_002E4470', 'ngb_original_box', 2)
    for address, count in (('000110D0', 1), ('00011110', 2), ('001BB990', 1),
                           ('00303DA0', 1), ('00303F90', 3), ('00304FD0', 2)):
        check('ngb_reg_sub_' + address, 'ngb_original_' + address, count)

    # Validate the two pose operations in every linked body.
    check('ngb_reg_sub_001D9610', 'ngb_model_midpoint', 1)
    check('ngb_reg_sub_001D9610', 'ngb_model_blend', 2)
    check('sub_001D9610.cold', 'ngb_model_midpoint', 0)
    check('sub_001D9610.cold', 'ngb_model_blend', 0)

    for address, target, calls in (
        ('001CA870', 'ngb_scene_instance', 1), ('001CACA0', 'ngb_scene_instance', 1),
        ('001245E0', 'particle_move', 1), ('001245E0', 'particle_unlinked_owner', 1),
        ('001249B0', 'particle_model_matrix', 2), ('00125480', 'particle_line_packet', 1),
        ('00125480', 'particle_view_position', 1), ('00125480', 'ngb_scene_lines', 1),
        ('0013D330', 'ngb_contact_pose', 1), ('0003B1E0', 'ngb_actor_rules', 1),
        ('00193240', 'ngb_ten_rules', 1),
    ):
        check('ngb_reg_sub_' + address, target, calls)


def compile_cpu(root, output, cc, name, mode=()):
    runtime = root / 'packaging/switch/runtime'
    obj = output / (name + '.o')
    # The retained guest rounds each multiply before the pairwise adds.
    # These helpers are entered with the guest state address in x28.
    # The generated contact tree has its own register handling.
    fields = ['-DNGB_DIRECT_FIELDS'] if name in (
        'game_checks', 'game_vectors', 'game_lights', 'game_x87', 'contact_pose', 'game_channel',
    ) else []
    fields += mode
    subprocess.run([cc, *fields, '-O3', '-ffp-contract=off', '-fno-strict-aliasing',
                    '-I', root / 'build/switch-runtime/gen', '-I', runtime, '-I', output,
                    '-c', runtime / 'direct' / (name + '.c'), '-o', obj], check=True)
    return obj


def _alias_entries(output, link, cc, groups):
    # Calls from the same object do not pass through --wrap. Give the
    # retained entry a second name and let the strong definition take over
    # relocations from every caller, including the original compilation unit.
    compiler = Path(cc)
    objcopy = 'objcopy'
    if compiler.name.endswith('-gcc'):
        objcopy = compiler.with_name(compiler.name.removesuffix('gcc') + 'objcopy')
    replacements = {}
    for unit, sha, entries in groups:
        index, = [i for i, obj in enumerate(link) if Path(obj).name == f'recomp_{unit:04}.c.o']
        source = Path(link[index])
        if hashlib.sha256(source.read_bytes()).hexdigest() != sha:
            raise ValueError(f'Retained guest object changed: {source.name}')
        dest = output / f'original_{unit:04}.o'
        args = []
        for address, alias, prefix in entries:
            args += ['--weaken-symbol=ngb_reg_sub_' + address, '--add-symbol',
                     f'ngb_original_{alias}={prefix}sub_{address}:0,global,function']
        subprocess.run([objcopy, *args, source, dest], check=True)
        link[index] = str(dest)
        replacements[source] = dest
    return replacements


def link_checks(root, output, link, cc, mode=()):
    replacements = _alias_entries(output, link, cc, (
        (2, '5c0062b9c0ca515521e2ad5e6e533515bcdce507150975703fcd76cea067aeec',
         [('0003B420', 'rule', '.text.hot.'), ('0003C3D0', '0003C3D0', '.text.hot.')]),
        (26, '4fc04dbd2fa66ae00a838e315c850905f99d1f37e62ad73af4810cc027ba664f',
         [('002E4470', 'box', '.text.'), ('002E5820', '002E5820', '.text.')]),
    ))
    link.insert(1, str(compile_cpu(root, output, cc, 'game_checks', mode)))
    return replacements


VECTOR_UNITS = (
    (0, 'f91a1f3d959cd8c4645eb4ef2c5817b8057e29ef41a3e754a1e067afffb1fce1', ('000110D0', '00011110')),
    (15, 'd3a4530890625ffa22400ed48adc06b6078d5458db5ec52e2cda620e29653f20', ('001BB990',)),
    (27, '02f379d0b0ee9e4af1e39dabfa2482d97d336ccff4fee74a55c11840ebaf7f2d',
     ('00303DA0', '00303F90', '00304FD0')),
)


MOTION_ENTRIES = (
    '00077270', '00305870', '00305D60',
    '003068E0', '00306AE0', '00306CE0', '003067E0', '003069E0', '00306BE0',
)


def link_vectors(root, output, link, cc, mode=()):
    replacements = _alias_entries(output, link, cc, (
        (unit, sha, [(addr, addr, '.text.') for addr in addresses] +
         ([('00015F10', '00015F10', '.text.')] if unit == 0 else []))
        for unit, sha, addresses in VECTOR_UNITS
    ))
    link.insert(1, str(compile_cpu(root, output, cc, 'game_vectors', mode)))
    link.extend('-Wl,--wrap=ngb_reg_sub_' + addr for addr in MOTION_ENTRIES)
    return replacements


def audio_source(generated):
    # Leave the decoder and its outer loops in the generated guest. Only
    # enter the paired sample loop when both writes and the scheduling
    # budget have been checked. Resume at the original poll on a short run.
    text = (generated / 'recomp_0033.c').read_text()
    start = text.index('void sub_003433F0(void)\n{')
    body = text[start:text.index('\n}', start) + 2]
    if hashlib.sha256(body.encode()).hexdigest() != '9641ac1534a75ff05bfbc1ebfdcb8405a7dd7f14bb23ca94d3700cb41defd1ec':
        raise ValueError('Audio decoder changed')
    poll = 'loc_003434D0: ; ngb_guest_block_poll();'
    assert body.count(poll) == 1
    body = body.replace('void sub_003433F0', 'void ngb_reg_sub_003433F0')
    body = body.replace(poll, 'loc_003434D0: ; if (advance_audio(&ebp)) goto loc_0034368D; ngb_guest_block_poll();')
    return '#include "game_audio.h"\n' + body + '\n'


def link_audio(root, output, link, cc, mode=()):
    replacements = _alias_entries(output, link, cc, (
        (31, 'd1668b37994442046cb1a1d42e4f20310f8d05cb0ee728ed478f0f94d1376cc4',
         [('00336360', 'channel', '.text.')]),
        (33, 'be1f58340673d109508dc9290f01096bd7cf85e53976b779d816f828cf9434ec',
         [('003433F0', 'decoder', '.text.')]),
    ))
    runtime = root / 'packaging/switch/runtime'
    generated = root / 'build/switch-runtime/gen'
    decoder = output / 'audio_loop.c'
    decoder.write_text(audio_source(generated))
    obj = decoder.with_suffix('.o')
    subprocess.run([cc, *mode, '-O3', '-ffp-contract=off', '-fno-strict-aliasing', '-I', generated,
                    '-I', runtime, '-I', runtime / 'direct', '-c', decoder, '-o', obj], check=True)
    link[1:1] = [str(obj), str(compile_cpu(root, output, cc, 'game_channel', mode))]
    return replacements


def link_cpu(root, output, link, cc, mode=(), *, checkpoint_index=None):
    # The retained archive predates the current checkpoint. Always use the
    # same source for host validation and for the Switch player.
    source = root / 'packaging/switch/runtime/direct/game_checkpoint.S'
    checkpoint = output / 'checkpoint.o'
    subprocess.run([cc, *mode, '-c', source, '-o', checkpoint], check=True)
    if checkpoint_index is None:
        old, = [i for i, obj in enumerate(link) if obj.endswith('/native-regs/checkpoint.o')]
        link[old] = str(checkpoint)
    else:
        link.insert(checkpoint_index, str(checkpoint))
    replacements = link_checks(root, output, link, cc, mode)
    link_rule_loops(output, link, cc, replacements)
    replacements.update(link_vectors(root, output, link, cc, mode))
    replacements.update(link_pose(root, output, link, cc, mode))
    replacements.update(link_audio(root, output, link, cc, mode))
    link[1:1] = [str(compile_cpu(root, output, cc, 'game_lights', mode)), '-Wl,--wrap=ngb_reg_sub_00317DC0']
    link[1:1] = [str(compile_cpu(root, output, cc, 'game_x87', mode)), '-Wl,--wrap=ngb_reg_sub_0037A5C5']
    for name, address in [('game_product', '00328232'), ('game_convert', '0036FDB8')]:
        obj = output / (name + '.o')
        subprocess.run([cc, *mode, '-c', source.with_name(name + '.S'), '-o', obj], check=True)
        link[1:1] = [str(obj), '-Wl,--wrap=ngb_reg_sub_' + address]
    return replacements


def _retained_body(source, address):
    label = 'ngb_reg_sub_' + address
    start = source.index(label + ':\n')
    end = source.index('\t.size\t' + label + ',', start)
    return source[start:end]


def _body(source, address, digest):
    body = _retained_body(source, address)
    # Live registers and the epilogues must match the retained PGO allocation.
    if hashlib.sha256(body.encode()).hexdigest() != digest:
        raise ValueError(f'Retained guest body changed at {address}')
    return body


def prepare_pose(source):
    # Earlier indirect-call traces and two traversal counters change the
    # numbering of every local label. Verify the whole body for each layout.
    layouts = {
        'd104fe6ed1c5efd2b7d6363c6c872a97ef77454fa5284e90de69acaaef7c03ad': 0,
        'cf425d80a6e0661873b6c829418cd645bd763786fe01a82ba5f8e37711f40721': 2,
        '78868b57e740a6effab1d7a4291cbae296d8376a0ad5688b8dd8815aa83ebafc': -2,
    }
    body = _retained_body(source, '0013D330')
    delta = layouts.get(hashlib.sha256(body.encode()).hexdigest())
    if delta is None:
        raise ValueError('Retained guest body changed at 0013D330')
    # The loop poll immediately preceding this label spills x2 at sp+56.
    # Use its slot and keep the same live helper registers. A prepared call
    # rejoins the original return-address store with the host pointer in x0.
    start = f'.L{70581+delta}:\n'
    call = '\tbl\tngb_reg_sub_00140AF0\n'
    assert body.count(start) == 1 and body.count(call) == 2
    hook = f'''    str x2, [sp, 56]
    ldr w0, [sp, 36]
    bl ngb_contact_pose
    ldr x2, [sp, 56]
    cmp w0, 1
    b.eq .Lcontact_rejected
    b.lo .Lcontact_retained
    add x0, x26, w22, uxtw
    b .L{70692+delta}
.Lcontact_retained:
'''
    updated = body.replace(start, start + hook).replace(call, call + '.Lcontact_rejected:\n', 1)
    return source.replace(body, updated)


def link_pose(root, output, link, cc, mode=()):
    index, = [i for i, obj in enumerate(link) if Path(obj).name == 'recomp_0009.c.o']
    source = Path(link[index])
    assembly = output / 'pose_loop.s'
    assembly.write_text(prepare_pose(source.with_suffix('.gated.s').read_text()))
    obj = assembly.with_suffix('.o')
    subprocess.run([cc, '-c', assembly, '-o', obj], check=True)
    link[index] = str(obj)
    link.insert(1, str(compile_cpu(root, output, cc, 'contact_pose', mode)))
    return {source: obj}


def prepare_matrices(source, runtime):
    for address, digest, fast, frame in (
        ('00305950', '7331e7a1740bb29da0863a00d32375c414454dbb3770f1cbd5365671783fa028', 'ngb_load_matrix 1,', 64),
        ('003059A0', '80083151611d0a480ef8f5679484a7ae657f370cdb3df817064b14306e2212ae', 'ngb_load_matrix 0,', 64),
        ('003066B0', 'e87ed5eee99107127a861b958b34346b7a4fd71f107dcffa9b3fd02cde93512e', 'ngb_inverse_matrix', 176),
    ):
        body = _body(source, address, digest)
        entry = '\tbl ngb_reg_checkpoint\n'
        epilogue = f'\tldp\tx29, x30, [sp], {frame}\n'
        assert body.count(entry) == body.count(epilogue) == 1
        label = '.Lmatrix_done_' + address
        updated = body.replace(entry, entry + f'    {fast} {label}\n')
        # The inverse only uses caller-saved vectors. Its original frame saved
        # d14/d15 but the fast path leaves both untouched.
        source = source.replace(body, updated.replace(epilogue, label + ':\n' + epilogue))
    return (runtime / 'model_matrix.S').read_text() + '\n' + source


def prepare_model_pool(source, runtime):
    # On both back edges x5..x11 are dead. Keep the original loop for
    # pending interrupts, a partial group and the first unoccupied slot.
    for address, digest, label, registers in (
        ('00307F40', '31267bba1699c00987ec323887de1e5481d4ee107a5437917ca08099588e7f7f', '.L14533', 'w19, w21'),
        ('00307FD0', '427ffa914e89485a23d95d544fd1edbecea80fa3d2cbb6da0093b557c683396d', '.L14409', 'w24, w20'),
    ):
        body = _body(source, address, digest)
        pos = body.index('\tadd\tx0, x0, 1\n', body.index(label + ':\n'))
        source = source.replace(body, body[:pos] + f'    ngb_model_pool_prefix {registers}\n' + body[pos:])
    return (runtime / 'model_pool.S').read_text() + '\n' + source


def prepare_lookups(source, runtime):
    for address, digest, label, args in (
        ('001CC4D0', 'd200be792896d7c3605bc714fb95369030c5b6af0cb8a0b6df64bd248c495195', '.L17913', 'w21, w25, x3, .L17909, 1'),
        ('001CBED0', '259cec294fb0515b34e9c8990ef449f92cb79bd763cc1e3df1c24a962875ecc0', '.L52000', 'w24, w23, x3, .L51997, 1'),
        ('001CC7E0', '0003f5b008777f8e83ae5307147b83f280cf8099935a083a02ff2a61cc1c3009', '.L45275', 'w20, w3, x4, .L45271, 0'),
    ):
        body = _body(source, address, digest)
        anchor = label + ':\n'
        assert body.count(anchor) == 1
        source = source.replace(body, body.replace(anchor, anchor + f'    ngb_lookup_prefix {args}\n'))
    # The midpoint calls are in this unit. Keep the original entry for
    # the fallback and for callers outside the model preparation loop.
    _body(source, '001D9D20', '1b9be14838fd566bb1e4ffb078f25996c656b2e7bcb9cc4c455b9e5db90ea5d7')
    model = _body(source, '001D9610', '441f2718623525b14e264b37d3ad7d676bbbc55b0507f9255957875b343ddbf0')
    call = '\tbl\tngb_reg_sub_001D9D20\n'
    assert model.count(call) == 2
    blend = '\tbl\tngb_reg_sub_00304820\n'
    assert model.count(blend) == 2
    prepared = model.replace(call, '\tbl\tngb_model_midpoint\n')
    source = source.replace(model, prepared.replace(blend, '\tbl\tngb_model_blend\n'))
    return (runtime / 'model_lookup.S').read_text() + '\n' + source


def prepare_lights(reference, output, linker):
    """Keep the original PGO object. Redirect only the eight lighting calls."""
    if hashlib.sha256(reference.read_bytes()).hexdigest() != 'f622c55995eb4e9703d55164c19d347139f0945c7ba8e90b506bb1e5cb6bdf9d':
        raise ValueError('Retained light object changed')
    # Renaming sin and cos across the object would also change 0031C2A0
    # and 003223D0. Both the hot and cold sections contain two calls each.
    _redirect_calls(reference, output, linker, [
        ('.text.' + part + '.sub_00317DC0', name, 'ngb_light_' + name, None, 2)
        for part in ('hot', 'unlikely') for name in ('sin', 'cos')
    ])


def link_rule_loops(output, link, cc, replacements):
    # Only these two BL sites have the known register/stack layout and
    # repeat 03B420 on the next 32-byte record after a failed comparison.
    linker = str(cc).removesuffix('gcc') + 'ld' if str(cc).endswith('gcc') else 'ld'
    actors, = [path for path in replacements if path.name == 'recomp_0002.c.o']
    group, = [Path(obj) for obj in link if Path(obj).name == 'recomp_0013.c.o']
    # link_checks already verified the actor unit before adding its alias.
    if hashlib.sha256(group.read_bytes()).hexdigest() != '9300a7dfb52bfb5ffab116c4d33f82b9aad156d40040eb31d90337dd17a258e6':
        raise ValueError('Retained group rule object changed')
    for source, section, offset, target in (
        (actors, '.text.hot.sub_0003B1E0', 0x3a0, 'ngb_actor_rules'),
        (group, '.text.sub_00193240', 0x894, 'ngb_ten_rules'),
    ):
        original = replacements.get(source, source)
        dest = output / (target + '.o')
        _redirect_calls(original, dest, linker, [(section, 'ngb_reg_sub_0003B420', target, offset, 1)])
        link[link.index(str(original))] = str(dest)
        replacements[source] = dest


def _redirect_calls(reference, output, linker, changes):
    """Retarget selected AArch64 BL relocations in the retained PGO code."""
    undefined = sorted({new for _, _, new, _, _ in changes})
    flags = [arg for symbol in undefined for arg in ('-u', symbol)]
    subprocess.run([linker, '-r', *flags, reference, '-o', output], check=True)
    elf = bytearray(output.read_bytes())
    assert elf[:6] == b'\x7fELF\x02\x01' and struct.unpack_from('<H', elf, 18)[0] == 183
    table = struct.unpack_from('<Q', elf, 40)[0]
    stride, count, names = struct.unpack_from('<HHH', elf, 58)
    sections = [struct.unpack_from('<IIQQQQIIQQ', elf, table + i * stride) for i in range(count)]

    def string(section, offset):
        pos = sections[section][4] + offset
        return elf[pos:elf.index(0, pos)].decode()

    symbols, = [s for s in sections if s[1] == 2]  # SHT_SYMTAB
    start, size, strings = symbols[4:7]
    assert symbols[9] == 24
    indices = {string(strings, struct.unpack_from('<I', elf, start + 24*i)[0]): i
               for i in range(size // 24)}
    for part, old, new, offset, expected in changes:
        section, = [s for s in sections if string(names, s[0]) == '.rela' + part]
        assert section[1] == 4 and section[9] == 24 and sections[section[6]] == symbols
        sites = []
        for pos in range(section[4], section[4] + section[5], 24):
            site, kind, symbol, addend = struct.unpack_from('<QIIq', elf, pos)
            if (kind, symbol, addend) != (283, indices[old], 0):  # R_AARCH64_CALL26
                continue
            if offset is None or site == offset:
                sites.append(pos)
        if len(sites) != expected:
            raise ValueError(f'Unexpected {part} calls to {old}')
        for pos in sites:
            struct.pack_into('<I', elf, pos + 12, indices[new])
    output.write_bytes(elf)


def prepare_contacts(source, runtime):
    body = _body(source, '00140AF0', 'e0790ac7ce2e11f81522af5281b270b4997e9dfda59cf84e339f8fd153ad3e1c')
    entry = '.L10197:\n'
    targets = ('.L10029', '.L10193', '.L10194', '.L9992')
    assert body.count(entry) == 1 and all(body.count(label + ':\n') == 1 for label in targets)
    scan = '    ngb_contact_scan ' + ', '.join(targets) + '\n'
    source = source.replace(body, body.replace(entry, entry + scan))
    # All three back edges check the terminator, then poll and dispatch.
    # Leave the live jump tables and all command handlers in the retained code.
    body = _body(source, '00149CB0', 'a7d8bf4eb03a2a7431869b14417326ab6884c2a15757ece7f281a60d41362975')
    updated = body
    for label, first in (('.L22225', 1), ('.L22406', 5), ('.L22564', 9)):
        anchor = label + ':\n'
        assert body.count(anchor) == 1
        updated = updated.replace(anchor, anchor + f'    ngb_scan_words {first}\n')
    macros = (runtime / 'contact_bounds.S').read_text() + '\n' + (runtime / 'actor_scan.S').read_text()
    return macros + '\n' + source.replace(body, updated)


def triangle_steps(root, output):
    """Generate the checked contact call tree in the private build directory."""
    gen = root / 'build/switch-runtime/gen'
    units = {}
    functions = []
    for unit, address, digest in (
        (27, '00304F50', '700f64de744cc3c09fdd901b7ebf0dee2a6a78891fc782f11877dbbe6be80246'),
        (10, '00143FD0', '09634161dff31b261a40200347673343f0ee51ad15c39830d8b16b0b56d46a50'),
        (10, '00142910', '757f6cde8280ecd36ef22ddd12ae4407c0c4e791322ef10c71c958cad22b5350'),
    ):
        if unit not in units:
            units[unit] = (gen / f'recomp_{unit:04}.c').read_text()
        source = units[unit]
        signature = f'void sub_{address}(void)'
        begin = source.index(signature + '\n{')
        body = source[begin:source.index('\n}', begin) + 2]
        if hashlib.sha256(body.encode()).hexdigest() != digest:
            raise ValueError(f'Contact memory or polling contract changed at {address}')

        body = re.sub(r'/\*.*?\*/', '', body, flags=re.S)
        body = body.replace(signature, 'static inline __attribute__((always_inline)) '
                            f'void contact_{address}(ContactRegs *s)')
        body = re.sub(r'RECOMP_ABI_CALL\(0x(\w+)u, sub_\1\);', r'contact_\1(s);', body)
        body = re.sub(r'\b(e[abcd]x|e[ds]i|esp|xmm[0-7])\b', r's->v\1', body)
        if 'RECOMP_ABI_CALL' in body or 'sub_00' in body:
            raise ValueError(f'Unexpected nested contact call at {address}')
        body = body.replace('ngb_guest_block_poll();', '++ngb_guest_polls;')
        functions.append(body.replace('RECOMP_ENTRY(', 'contact_entry('))
    (output / 'triangle_steps.inc').write_text('\n'.join(functions) + '\n')


def link_triangle(root, output, retained, dest, cc, mode=()):
    """Keep same-unit calls and the original fallback in one relocatable object."""
    triangle_steps(root, output)
    fast = compile_cpu(root, output, cc, 'game_triangle', mode)
    original = output / 'contact_original.o'
    objcopy = str(cc).removesuffix('gcc') + 'objcopy'
    subprocess.run([objcopy, '--weaken-symbol=ngb_reg_sub_00142910', '--add-symbol',
                    'ngb_original_triangle=.text.hot.sub_00142910:0,global,function',
                    retained, original], check=True)
    subprocess.run([cc, '-nostdlib', '-r', original, fast, '-o', dest], check=True)

def link_checked_blocks(root, directory, output, link, cc, mode=()):
    """Use the three specialized paths only in the checked register allocation."""
    unit = directory / 'recomp_0001.c.o'
    listing = directory / 'recomp_0001.c.gated.s'
    if not listing.is_file() or hashlib.sha256(unit.read_bytes()).hexdigest() != (
            'fbb76af5e7610da60330e31c34784e1369b59ad855052066e14d920ae77df141'):
        # Other training profiles can change register assignment or labels.
        # Keep the ordinary object unchanged for those builds.
        return
    raw = listing.read_text()
    if hashlib.sha256(raw.encode()).hexdigest() != '2a1a1ee6619423a2c6525db65633971dca0236af513caa1a80e1dcae720f8c03':
        raise ValueError('Mismatched edge comparison listing')
    source = _body(raw, '00035C70', '49a8468807a62e548a6d82192c6ec0945588a6f4affe4d751539434a5f45fb28')
    anchor = '\tstr\tw21, [x4, 28]\n\t.p2align 2,,3\n.L170:\n'
    if source.count(anchor) != 1 or link.count(str(unit)) != 1:
        raise ValueError('Unexpected shared edge entry')
    block = (root / 'packaging/switch/runtime/direct/shared_side.S').read_text()
    asm = output / 'checked-blocks.s'
    obj = output / 'checked-blocks.o'
    merged = source.replace(anchor, anchor.replace('\t.p2align', block + '\t.p2align'))
    raw = raw.replace(source, merged)
    runtime = root / 'packaging/switch/runtime/direct'
    model = _body(raw, '001D9610', '21c320a0c6be960a8268424d1afc63cd53cdb949fbc047492673ad4be29f2cb3')
    # Guard the two straight-line ranges independently. A fallback always
    # resumes before the first instruction it would have executed.
    first = '\tbl\tngb_model_blend\n\tldr\tw2, [sp, 32]\n\tmov\tx12, x26\n\tcbz\tx26, .L46511\n'
    second = '\tbne\t.L46584\n\tand\tw4, w0, 2147483647\n'
    finish = '\tlsr\tw1, w22, 12\n\tlsr\tw7, w25, 12\n\tmov\tw12, w25\n'
    if any(model.count(k) != 1 for k in (first, second, finish)):
        raise ValueError('Unexpected model transform block')
    step = (runtime / 'model_translation.S').read_text()
    transform = (runtime / 'model_transform.S').read_text()
    updated = model.replace(first, first.replace('\tldr', step + '\tldr', 1))
    updated = updated.replace(second, second.replace('\tand', transform + '\tand', 1))
    updated = updated.replace(finish, '.Lpost_fields:\n' + finish)
    raw = raw.replace(model, updated)
    # All three lookups have already validated their poll budgets.
    # Register assignments and destinations belong to the checked listing.
    walk = (runtime / 'model_walk.S').read_text()
    sites = (
        ('.L47407', '.L47396, w10, w2, x11, 14, w15, w16'),
        ('.L36829', '.L36818, w10, w2, x11, 5, w14, w15'),
        ('.L53306', '.L53295, w4, w3, x10, 17, w18, w0'),
    )
    for page, registers in sites:
        entry = page + ':\n'
        if raw.count(entry) != 1:
            raise ValueError('Unexpected model lookup loop')
        call = f'    ngb_model_walk {page}, {registers}\n'
        raw = raw.replace(entry, walk + call + '    .purgem ngb_model_walk\n' + entry)
    # Only this loop uses the single point and three null output arguments.
    caller = _body(raw, '002E3B60', '19f4659fcf20fb1e85d0f73339af0d045ea59ecf9064361bb4b162be1c313357')
    single = '\tbl\tngb_reg_sub_002E4470\n'
    if caller.count(single) != 1:
        raise ValueError('Unexpected box check entry')
    asm.write_text(raw.replace(caller, caller.replace(single, '\tbl\tngb_box_strip\n')))
    subprocess.run([cc, '-c', asm, '-o', obj], check=True)
    idx = link.index(str(unit))
    link[idx:idx + 1] = [str(obj), str(compile_cpu(root, output, cc, 'box_strip', mode))]
