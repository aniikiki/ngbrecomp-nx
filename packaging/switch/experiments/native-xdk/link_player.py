"""Link the retail Switch player without the opening benchmark's probes."""
import gzip
import hashlib
from pathlib import Path
import runpy
import shlex
import shutil
import struct
import subprocess as sp
import tempfile

from disc_archives import link_disc_archives
from guarded_guest import link_guest
from guest_cpu import link_checked_blocks, link_cpu
from mark_pages import prepare_mapping
from menu_profile import link_button_prompts, link_menu_profile
from particle_guest import link_packets
from player_dispatch import link_dispatch

SDK = Path('/opt/devkitpro')
TOOLS = SDK / 'devkitA64/bin'
CC = TOOLS / 'aarch64-none-elf-gcc'
OBJCOPY = TOOLS / 'aarch64-none-elf-objcopy'
DRAW_FLAGS = ['-O3', '-mtune=cortex-a57', '-fno-semantic-interposition', '-fno-ipa-cp-clone',
              '-falign-functions=32:16', '-falign-loops=16:8', '-falign-jumps=4',
              '-falign-labels=4', '-fno-strict-aliasing']


def build(root, seed, out, version):
    runtime = root / 'packaging/switch/runtime'
    base = root / 'build/switch-runtime'
    work = base / 'switch'
    core = base / 'core-perf'
    native = core / 'native-xdk'
    page = core / 'opening-full-page'
    opening = runtime.parent / 'experiments/opening'
    commands = sp.check_output(['ninja', '-t', 'commands', 'ngb-startup'], cwd=work, text=True).splitlines()
    link = shlex.split(commands[-1].split('&&')[1])
    # Prefer the current private driver to the older copy in the retained archive.
    link.insert(link.index('direct/libngb_direct.a'), str(work / 'direct/nvk.o'))
    out.mkdir(exist_ok=True)
    if not (native / 'dispatch/dispatch.json').is_file():
        raise ValueError('Build the register guest with build.py guest --player before packaging')
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        d = Path(tmp)
        runpy.run_path(str(runtime.parent / 'texture-preload/index.py'))['emit'](
            root / 'game_files', d / 'texture_index.inc')

        def compile_unit(name, text=None, flags=()):
            c = next(shlex.split(line) for line in commands if line.endswith('/' + name))
            original = Path(c[-1])
            source = d / original.name
            source.write_text(original.read_text() if text is None else text)
            obj = str(source) + '.o'
            old = c[c.index('-o') + 1]
            c[c.index('-o') + 1] = obj
            c[c.index('-MF') + 1] = obj + '.d'
            c[1:1] = ['-I' + str(original.parent), '-DNGB_NATIVE_XDK', '-DNGB_PLAYER_BUILD',
                      '-DNGB_FAULT_ONLY', '-include', str(runtime / 'player_diagnostics.h'), *flags]
            if name in ('files.c', 'scanout.c', 'hle.cpp', 'vk/backend.cpp', 'threaded.cpp'):
                c[1:1] = ['-DNGB_TEXTURE_PRELOAD', '-I' + str(d)]
            c[-1] = str(source)
            if name in ('hle.cpp', 'threaded.cpp'):
                c[-1:-1] = DRAW_FLAGS
                # Branch counts from an instrumented renderer are not interchangeable.
                samples = native / 'recorder-profile'
                capture = samples / name
                counts = samples / (name + '.gcda')
                applied = False
                if counts.is_file() and capture.is_file() and capture.read_bytes() == source.read_bytes():
                    options = ['-dumpdir', str(samples) + '/', '-fprofile-use', '-fno-profile-values',
                               '-fprofile-partial-training', '-Werror=missing-profile', '-Werror=coverage-mismatch']
                    applied = sp.run(c[:-1] + options + [str(capture)], cwd=work).returncode == 0
                stamp = 'recorder.sha256' if name == 'threaded.cpp' else 'hle.sha256'
                (out / stamp).write_text(hashlib.sha256(counts.read_bytes()).hexdigest() if applied else '')
                if not applied:
                    sp.run(c, cwd=work, check=True)
            else:
                sp.run(c, cwd=work, check=True)
            if old in link:
                link[link.index(old)] = obj
            else:
                link.insert(1, obj)

        for name in ('runtime.c', 'main.c'):
            compile_unit(name, flags=['-DNGB_REGISTER_PACKAGE', '-DNGB_RIGID_CLIP', '-DNGB_COMPACT_CHECKPOINT'])
        # The retained GL archive also inlines NV2A profiling in the draw,
        # texture, vertex and surface paths. Rebuild each caller with the player guards.
        for name in ('scene/bridge.c', 'scene/context.c', 'pgraph/pgraph.c', 'glsl/vsh.c', 'glsl/psh.c',
                     'gl/shaders.c', 'gl/draw.c', 'gl/texture.c', 'gl/vertex.c', 'gl/surface.c', 'gl/gpuprops.c',
                     'ohci_boot.c', 'pgraph_boot.c', 'scanout.c', 'identity.c',
                     'files.c', 'nv2a_boot.c', 'timers.c', 'menu_gpu.c', 'audio_boot.c',
                     'files_bridge.c', 'direct/platform.cpp', 'shaders.cpp', 'gpu/vertex.cpp'):
            compile_unit(name)
        for name in ('vm.c', 'contiguous.c'):
            compile_unit(name, prepare_mapping(name, (page / name).read_text()))
        compile_unit('opening_movie.c', flags=['-DNGB_PROLOGUE_START=ngb_reg_sub_003443D0',
                     '-DNGB_PROLOGUE_CAPTION=ngb_reg_sub_00344AD0', '-DNGB_PROLOGUE_CLEAR=ngb_reg_sub_00231EB0'])
        link.insert(1, '-Wl,--wrap=ngb_reg_sub_003443D0,--wrap=ngb_reg_sub_00344AD0')

        # Keep the optimized register dispatch, pixel and batch transforms. Do not
        # run the benchmark packager (it instruments every draw and Vulkan wait).
        class Capture:
            core = d
            link = [str(d / 'exact-hooks.c.o')]
            patched = {}

            def add(self, name, text):
                self.patched[name] = text

            def compile(self, name, text, flags):
                self.add(name, text)
                return name

        capture = Capture()
        runpy.run_path(str(opening / 'after-regs.py'))['install'](capture, runtime)
        compile_unit('direct/hooks.c', capture.patched['direct/hooks.c'],
                     ['-include', str(runtime / 'switch_guest_regs.h'), '-include', str(runtime / 'direct/player_calls.h')])
        hle = runpy.run_path(str(opening / 'pixel-write-plan.py'))['transform'](capture.patched['hle.cpp'])
        compile_unit('hle.cpp', hle)
        renderer = (root / 'src/d3d/gpu/threaded.cpp').read_text()
        for name in ('batch-bytes', 'command-record'):
            renderer = runpy.run_path(str(opening / (name + '.py')))['transform'](renderer)
        compile_unit('threaded.cpp', renderer, ['-I/work/xboxrecomp/third_party/volk'])
        compile_unit('vk/backend.cpp', flags=['-DNGB_RIGID_CLIP', '-include', str(native / 'material_epoch.h')])

        disc_hooks = link_disc_archives(root, d, link)
        retained = {Path(path).name: (digest, base / path) for digest, path in
                    (line.split() for line in (native / 'retained-inputs.txt').read_text().splitlines())}
        regs = []
        for unit in range(47):
            name = f'recomp_{unit:04}.c.o'
            digest, obj = retained[name]
            if unit in (9, 10, 16, 28, 29, 44, 45):
                obj = native / name
            else:
                assert hashlib.sha256(obj.read_bytes()).hexdigest() == digest, name
            old, = [i for i, path in enumerate(link) if path.endswith('/' + name.replace('.c.o', '.o'))]
            link[old] = str(obj)
            regs.append(obj)
        (out / 'linked-inputs.txt').write_text(''.join(
            hashlib.sha256(obj.read_bytes()).hexdigest() + ' ' + str(obj.relative_to(base)) + '\n' for obj in regs))
        link[1:1] = [str(page / 'entry.o'), str(page / 'gates.o'), str(base / 'native-regs/checkpoint.o')]
        checked = link_cpu(root, d, link, CC, ['-DNGB_FAULT_ONLY'])
        regs = link_dispatch(native, d, link, CC, [checked.get(obj, obj) for obj in regs])
        runpy.run_path(str(runtime.parent / 'settings/link.py'))['install'](commands, work, d, link, regs)
        runtime_command = next(shlex.split(c) for c in commands if c.endswith('/runtime.c'))
        link_menu_profile(root, d, link, runtime_command, work, OBJCOPY)
        link_button_prompts(root, d, link, OBJCOPY)
        from arcade import link_arcade
        link_arcade(root, d, link, CC, OBJCOPY)
        link_packets(root, d, link, CC)
        link_guest(root, native / 'guarded', d, link, CC)
        link_checked_blocks(root, native / 'guarded', d, link, CC, ['-DNGB_FAULT_ONLY'])
        elf = d / 'player.elf'
        link[link.index('-o') + 1] = str(elf)
        sp.run(link, cwd=work, check=True)
        nm = sp.check_output([TOOLS / 'aarch64-none-elf-nm', '-n', '-S', elf])
        table = {line.split()[-1]: line.split() for line in nm.decode().splitlines() if line.split()}
        required = [*disc_hooks, 'opening_end4', 'ngb_reg_xbe_entry_point', 'ngb_after_empty',
                    'ngb_encode_menu_profile', 'ngb_queue_menu_profile', 'ngb_retail_profile_encoder',
                    'ngb_retail_register_sprites', 'ngb_switch_xy_prompts']
        assert all(name in table for name in required)
        assert all('ngbs_sub_' + a in table for a in ('001764F0','00176840','00176E30','00177330','001EAA10','002FD3E0'))
        assert all(table['ngb_reg_' + n[5:]][1:3] == ['0000000000000030', 'T']
                   for n in table if n.startswith('ngbs_sub_'))
        (out / 'symbols.gz').write_bytes(gzip.compress(nm, mtime=0))
        nacp = d / 'player.nacp'
        nro = out / 'ngb-startup.nro'
        sp.run([SDK / 'tools/bin/nacptool', '--create', 'Ninja Gaiden Black', 'NGB port development',
                version, nacp], check=True)
        romfs = d / 'romfs'
        romfs.mkdir()
        shutil.copyfile(base / 'branding/loading.rgba', romfs / 'loading.rgba')
        shutil.copyfile(seed / 'materials.spirv', romfs / '.ngb-spirv')
        shutil.copyfile(seed / 'materials.recipes', romfs / '.ngb-recipes')
        icon = base / 'branding/ngb-icon.jpg'
        sp.run([SDK / 'tools/bin/elf2nro', elf, nro, '--nacp=' + str(nacp), '--icon=' + str(icon),
                '--romfsdir=' + str(romfs)], check=True)
        with nro.open('rb') as stream:
            stream.seek(0x18)
            asset = int.from_bytes(stream.read(4), 'little')
            stream.seek(asset)
            assert stream.read(4) == b'ASET'
            for slot, item in enumerate((icon, nacp, None)):
                stream.seek(asset + 8 + 16 * slot)
                offset, length = struct.unpack('<QQ', stream.read(16))
                stream.seek(asset + offset)
                payload = stream.read(length)
                if item:
                    assert payload == item.read_bytes()
                else:
                    assert all(path.read_bytes() in payload for path in romfs.iterdir())
