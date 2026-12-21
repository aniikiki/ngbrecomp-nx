"""Build the player-only native bridges. No instrumentation or benchmark variants."""

import json
import re
import subprocess as sp

from base import NATIVE, PAGE, PGO, GUARDED
from registers import BASE, CC, ROOT, RUNTIME, assemble, compile_group
from bridges import install
from guarded_guest import compile_guest, samples
from particle_guest import audit
from player_dispatch import compile_dispatch


def build(out):
    if 'RECOMP_WALK(0x002FB953u)' not in (BASE / 'gen/recomp_0027.c').read_text():
        raise ValueError('Stale guest loop markers. Regenerate the main executable.')
    # Strict coverage includes unnamed library entries, not only the 94 API hooks.
    counts = {}
    for unit in (44, 45):
        name = f'recomp_{unit:04}.c'
        src = (BASE / 'gen' / name).read_text()

        def intercept(m):
            address = int(m[1], 16)
            if not 0x3C5260 <= address < 0x3D48A1:
                return m[0]
            counts[address] = counts.get(address, 0) + 1
            # Remove the whole XDK function body, including its FIFO and
            # resource-management implementation. There is no fallback body.
            return f'ngb_d3d_native_entry(0x{address:08x}u);\n}}'

        src = re.sub(r'RECOMP_ENTRY\(0x([0-9A-Fa-f]+)u\);.*?\n}', intercept, src, flags=re.S)
        (out / name).write_text('extern int ngb_d3d_native_entry(unsigned);\n' + src)
    assert len(counts) == 226 and all(n == 1 for n in counts.values()), counts
    (out / 'intercepted.json').write_text(json.dumps(sorted(counts), indent=2) + '\n')
    from particle_guest import transform as prepare_particles

    assert (
        'recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }'
        in (RUNTIME / 'runtime.c').read_text()
    )
    particle_unit = 'recomp_0009.c'
    particles = prepare_particles((BASE / 'gen' / particle_unit).read_text())
    particles = re.sub(r'    (?:g_icall_trace\[|\+\+g_icall_).*?\n', '', particles)
    (out / particle_unit).write_text(particles)

    names = [particle_unit, 'recomp_0044.c', 'recomp_0045.c']
    flags = ['-I' + str(BASE / 'gen'), '-DNGB_FAULT_ONLY', '-include', str(RUNTIME / 'direct/player_calls.h')]
    compile_group(out, names, (PAGE / 'template.h').read_text(), flags, gate=False)
    assemble(out, out / (particle_unit + '.s'))
    particle = particle_unit + '.o'
    audit(PAGE / particle, out / particle, CC.replace('gcc', 'objdump'), player=True)
    for name in names[1:]:
        sp.run([CC, '-c', out / (name + '.s'), '-o', out / (name + '.o')], check=True)
    install(ROOT, out, PGO, PGO, player=True)
    if not samples(GUARDED):
        raise ValueError('Guarded execution profiles are required')
    compile_guest(ROOT, GUARDED, RUNTIME / 'direct', counts, player=True)
    compile_dispatch(ROOT, out, player=True)
    print('Verified', len(counts), 'native D3D entries')


if __name__ == '__main__':
    build(NATIVE)
