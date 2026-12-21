"""Apply the four transformations used by the Switch player."""

import re

import batch_bytes
import command_record
import pixel_write_plan


def prepare(runtime):
    r = runtime
    h = (runtime.parents[2] / 'src/d3d/hle.cpp').read_text()
    a = h.index('void After(int fn, Call c) {')
    b = h.index('default:', a)
    live = re.findall(r'^    case (D3DF_\w+):', h[a:b], re.M)
    assert len(live) == 4 and re.match(r'default:\s*return;\s*}', h[b:])
    k = 'extern "C" void d3d_hle_after(int fn, const uint32_t regs[8]) {'
    assert h.count(k) == 1 and h[h.index(k) :].startswith(
        k + '\n    if (!g_started) Start();\n    After(fn, Call{const_cast<uint32_t*>(regs)});\n}'
    )
    # Keep the init guard even on the no-register path.
    hle = h.replace(k, 'extern "C" void ngb_after_empty(void){ if (!g_started) Start(); }\n' + k)
    h = (r / 'direct/hooks.c').read_text()
    k = '    const uint32_t regs[] = {eax, ecx, edx, ebx, esp, g_ebp, esi, edi};\n    d3d_hle_after(fn, regs);'
    assert h.count(k) == 1
    h = h.replace(
        k,
        '    switch(fn){\n'
        + ''.join('    case ' + fn + ':\n' for fn in live)
        + '    {\n'
        + k
        + '\n    break;\n    }\n    default: {extern void ngb_after_empty(void); ngb_after_empty(); break;}\n    }',
    )
    recorder = (runtime.parents[2] / 'src/d3d/gpu/threaded.cpp').read_text()
    return h, pixel_write_plan.transform(hle), command_record.transform(batch_bytes.transform(recorder))
