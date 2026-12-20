"""Exercise the player's two page-map updates with allocation and alias changes."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

from mark_pages import prepare_mapping

here = Path(__file__).resolve().parent
root = here.parents[3]
sources = root / 'build/switch-runtime/core-perf/opening-full-page'
runtime = root / 'packaging/switch/runtime'
kernel = (root / 'xboxrecomp/src/kernel/kernel.h').read_text()

with tempfile.TemporaryDirectory(prefix='ngb-guarded-pages-') as temp:
    out = Path(temp)
    for name in ('vm.c', 'contiguous.c'):
        (out / name).write_text(prepare_mapping(name, (sources / name).read_text()))

    # Only the constants and function declarations used by the memory helpers
    # are needed here. An unexpected call into the display code must fail.
    constants = re.findall(r'^#define XBOX_(?:GPU_INSTANCE_DEFAULT|CONTIG_(?:BASE|SIZE|ALLOC_BASE)) .+$',
                           kernel, re.M)
    assert len(constants) == 4
    (out / 'kernel').mkdir()
    (out / 'kernel/kernel.h').write_text('\n'.join(constants) + '\n')
    (out / 'scene.h').write_text('static int ngb_scene_active;\n'
                               'static void ngb_scene_cpu_access(uint32_t v, size_t n) { abort(); }\n')
    (out / 'menu_gpu.h').write_text('static void ngb_menu_gpu_sync(void *p, size_t n) { abort(); }\n')
    header = (sources / 'template.h').read_text()
    memory = re.findall(r'^#define NGB_(?:RAM_BYTES|TICK_COUNT) .+$', header, re.M)
    assert len(memory) == 2
    (out / 'guest_memory.h').write_text('#include <stdbool.h>\n#include <stdlib.h>\n' +
                                        '\n'.join(memory) + '\n')
    # Use the compiled guest's actual page predicate without binding the
    # AArch64 register file in the host tests.
    exits = (runtime / 'direct/game_exits.h').read_text()
    gate = re.findall(r'^static inline [^\n]+ int ngb_reg_span\(.*?^\}', exits, re.M | re.S)
    assert len(gate) == 1
    (out / 'span_gate.h').write_text(gate[0] + '\n')
    exe = out / 'check'
    subprocess.run([os.environ.get('CC', 'cc'), '-O2', '-fsanitize=address,undefined',
                    '-fno-sanitize-recover=all', '-I', out, '-I', runtime,
                    here / 'test_guarded_pages.c', '-o', exe], check=True)
    subprocess.run([exe], check=True)

    nodes = out / 'nodes'
    subprocess.run([os.environ.get('CC', 'cc'), '-O2', '-Wall', '-Wextra', '-Werror',
                    '-I', out, '-I', runtime / 'direct', here / 'test_model_nodes.c', '-o', nodes], check=True)
    subprocess.run([nodes], check=True)

    # The scalar gate is assembly for the AArch64 host running the replays.
    import platform
    if platform.machine() in ('aarch64', 'arm64') and platform.system() == 'Linux':
        limit = out / 'limit'
        subprocess.run([os.environ.get('CC', 'cc'), '-O2', '-Wall', '-Wextra', '-Werror',
                        runtime / 'direct/game_preserve.S', here / 'test_scalar_limit.S',
                        here / 'test_scalar_limit.c', '-o', limit], check=True)
        subprocess.run([limit], check=True)

        walk = out / 'walk'
        subprocess.run([os.environ.get('CC', 'cc'), '-O2', '-Wall', '-Wextra', '-Werror',
                        '-I', runtime / 'direct', here / 'test_model_walk.c',
                        here / 'test_model_walk.S', '-o', walk], check=True)
        subprocess.run([walk], check=True)
