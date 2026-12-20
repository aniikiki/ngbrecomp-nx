"""Build an isolated native-XDK player NRO; never deploy or overwrite the stable package.

Run in ngb-switch-nxvk:dev after build.py guest. Reuse the retained player
packager for settings, movies and shader caches. The player reads its
diagnostic flags once at startup.
"""
from pathlib import Path
import hashlib
import json
import sys
from material_cache import compatibility

root = Path('/work')
version = '0.57.83'
(root / 'build/switch-runtime/history').mkdir(parents=True, exist_ok=True)
assert '--seed' in sys.argv, 'supply the validated portable material seed with --seed'
seed = Path(sys.argv[sys.argv.index('--seed') + 1]).resolve()
assert seed.is_relative_to(root / 'build')
seed_manifest = json.loads((seed / 'manifest.json').read_text())
assert seed_manifest['epoch'] == compatibility()['epoch'], 'rebuild the seed for this renderer'
assert hashlib.sha256((seed / 'materials.recipes').read_bytes()).hexdigest() == seed_manifest['recipe_sha256']
assert hashlib.sha256((seed / 'materials.spirv').read_bytes()).hexdigest() == seed_manifest['spirv_sha256']
epoch_header = root / 'build/switch-runtime/core-perf/native-xdk/material_epoch.h'
epoch_header.write_text('#define NGB_D3D_CACHE_EPOCH "' + seed_manifest['epoch'] + '"\n')
experiment = Path(__file__).resolve().parent
opening = experiment.parent / 'opening'
source = (opening / 'package-retained.py').read_text()
assert source.count("seeds=base/'core-perf/opening-present-combined'") == 1
source = source.replace("seeds=base/'core-perf/opening-present-combined'",
                        'seeds=base/' + repr(str(seed.relative_to(root / 'build/switch-runtime'))))
source = source.replace('opening-complete.spirv', 'materials.spirv').replace('opening-120.recipes', 'materials.recipes')
anchor = "sys.argv=['submit-bound-device.py'"
assert source.count(anchor) == 1
inject = '''
replace("version='0.56.25';out=", "version='@VERSION@';out=")
replace("link=shlex.split(commands[-1].split('&&')[1])", """link=shlex.split(commands[-1].split('&&')[1])
# The retained game archive also contains an older copy of the private driver.
link.insert(link.index('direct/libngb_direct.a'), str(b/'direct/nvk.o'))""")
draw_options = ['-O3', '-mtune=cortex-a57', '-fno-semantic-interposition', '-fno-ipa-cp-clone', '-falign-functions=32:16', '-falign-loops=16:8', '-falign-jumps=4', '-falign-labels=4', '-fno-strict-aliasing']
# GCC includes the generated source and dump directory in local function IDs.
# Keep both stable across temporary build directories. Only reuse counts for
# the exact source used during collection. The output object stays private.
replace("c[-1]=str(f);sp.run(c,cwd=b,check=True)", """c[-1]=str(f)
  if name in ('hle.cpp', 'threaded.cpp'):
   c[-1:-1]=%r
   samples=base/'core-perf/native-xdk/recorder-profile'
   captured=samples/name
   counts=samples/(name+'.gcda')
   applied=False
   if counts.is_file() and captured.is_file() and captured.read_bytes()==f.read_bytes():
    options=['-dumpdir',str(samples)+'/', '-fprofile-use','-fno-profile-values',
             '-fprofile-partial-training','-Werror=missing-profile','-Werror=coverage-mismatch']
    applied=sp.run(c[:-1]+options+[str(captured)],cwd=b).returncode==0
   if not applied:
    sp.run(c,cwd=b,check=True)
   stamp='recorder.sha256' if name=='threaded.cpp' else 'hle.sha256'
   (out/stamp).write_text(hashlib.sha256(counts.read_bytes()).hexdigest() if applied else '')
  else:
   sp.run(c,cwd=b,check=True)""" % draw_options)
replace(" def comp(name,s,flags=[]):", """ def comp(name,s,flags=[]):
  flags=[*flags,'-DNGB_NATIVE_XDK','-DNGB_NATIVE_DIAG']
  if name=='runtime.c': flags=[*flags,'-DNGB_COMPACT_CHECKPOINT']
  if name in ('vm.c','contiguous.c'):
   from mark_pages import prepare_mapping
   s=prepare_mapping(name,s)
  if name=='direct/platform.cpp':
   flags=[*flags,'-DNGB_WSI_WAIT_TRACE']
   link.insert(1,'-Wl,--wrap=bqDequeueBuffer,--wrap=eventWait,--wrap=nvMultiFenceWait')
  if name=='main.c':
   flags=[*flags,'-DNGB_VI_VSYNC_TRACE']
  if name in ('hle.cpp','threaded.cpp'):
   flags=[*flags,'-DNGB_COMBAT_PERF','-include',str(root/'combat_perf.h')]
  if name=='files_bridge.c':
   flags=[*flags,'-DNGB_COMBAT_PERF']
  if name=='vk/backend.cpp':
   from story_gpu import instrument
   s=instrument(s)
   flags=[*flags,'-include','/work/build/switch-runtime/core-perf/native-xdk/material_epoch.h']
  if name=='main.c':
   (d/'native_combat_perf.inc').write_text((root/'combat_perf.inc').read_text().replace('#SESSION,0.56.25,','#SESSION,@VERSION@,'))
   s=s.replace('#include \\"combat_perf.inc\\"','#include \\"native_combat_perf.inc\\"')""")
replace(" for name in ['runtime.c','main.c']:", " comp('nv2a_boot.c',(root/'nv2a_boot.c').read_text())\\n comp('timers.c',(root/'timers.c').read_text())\\n for name in ['runtime.c','main.c']:")
replace(" comp('vk/backend.cpp',Path(", " comp('gpu/vertex.cpp',Path('/work/src/d3d/gpu/vertex.cpp').read_text())\\n comp('vk/backend.cpp',Path(")
replace(" regs=[]", " from disc_archives import link_disc_archives\\n disc_hooks=link_disc_archives(Path('/work'),d,link)\\n regs=[]")
replace(" runpy.run_path('/work/packaging/switch/settings/link.py')['install'](commands,b,d,link,regs)", """ from guest_cpu import link_cpu
 checked=link_cpu(Path('/work'),d,link,sdk/'devkitA64/bin/aarch64-none-elf-gcc')
 runpy.run_path('/work/packaging/switch/settings/link.py')['install'](commands,b,d,link,[checked.get(o,o) for o in regs])""")
replace(" elf=d/'idx.elf';", """ from menu_profile import link_button_prompts, link_menu_profile
 link_menu_profile(Path('/work'),d,link,next(shlex.split(c) for c in commands if c.endswith('/runtime.c')),b,sdk/'devkitA64/bin/aarch64-none-elf-objcopy')
 link_button_prompts(Path('/work'),d,link,sdk/'devkitA64/bin/aarch64-none-elf-objcopy')
 from particle_guest import link_packets, link_profile
 link_packets(Path('/work'),d,link,sdk/'devkitA64/bin/aarch64-none-elf-gcc')
 link_profile(Path('/work'),d,link,sdk/'devkitA64/bin/aarch64-none-elf-gcc')
 from guarded_guest import link_guest
 link_guest(Path('/work'),base/'core-perf/native-xdk/guarded',d,link,sdk/'devkitA64/bin/aarch64-none-elf-gcc')
 from guest_cpu import link_checked_blocks
 link_checked_blocks(Path('/work'),base/'core-perf/native-xdk/guarded',d,link,sdk/'devkitA64/bin/aarch64-none-elf-gcc')
 elf=d/'idx.elf';""")
replace(" handlers=[n for n in table", " assert all(n in table for n in [*disc_hooks,'ngb_encode_menu_profile','ngb_queue_menu_profile','ngb_retail_profile_encoder','ngb_retail_register_sprites','ngb_switch_xy_prompts'])\\n handlers=[n for n in table")
replace("  regs.append(obj)", "  if u in (9,10,16,28,29,44,45): obj=base/'core-perf/native-xdk'/f'recomp_{u:04}.c.o'\\n  regs.append(obj)")
replace(" assert (out/'linked-inputs.txt').read_bytes()==(base/'core-perf/opening-pixel-link-audit/linked-inputs.txt').read_bytes()", """ reference={Path(line.split()[1]).name:line for line in (base/'core-perf/native-xdk/retained-inputs.txt').read_text().splitlines()}
 actual={Path(line.split()[1]).name:line for line in (out/'linked-inputs.txt').read_text().splitlines()}
 replacements = ('recomp_0009.c.o','recomp_0010.c.o','recomp_0016.c.o','recomp_0028.c.o','recomp_0029.c.o','recomp_0044.c.o','recomp_0045.c.o')
 assert len(actual)==47 and all(actual[n]==reference[n] for n in actual if n not in replacements)
 assert all('core-perf/native-xdk/' in actual[n] for n in replacements)""")
'''
inject = inject.replace('@VERSION@', version)
source = source.replace(anchor, inject + '\n' + anchor)
source = source.replace("exec(compile(s,'submit-bound-device.py'", "Path('/work/build/switch-runtime/core-perf/native-xdk/package-expanded.py').write_text(s)\nexec(compile(s,'submit-bound-device.py'")
sys.argv = [str(opening / 'package-retained.py'), '--hardware-test', '--pipe-attribution',
            '--opening-warm', '--texture-preload', '--player']
exec(compile(source, str(opening / 'package-retained.py'), 'exec'), {'__file__': str(opening / 'package-retained.py')})

out = root / 'build/switch-runtime/history' / version
inputs = [root / 'src/d3d/native_device.inc', root / 'src/d3d/native_material.inc', root / 'src/d3d/hle.cpp',
          root / 'src/d3d/gpu/threaded.cpp', root / 'src/d3d/gpu/readback.h', root / 'src/d3d/vk/backend.cpp']
inputs += [root / 'src/d3d' / n for n in ('native_diag.h','native_diag.inc','native_pacing.h','native_cpu_phases.h')]
inputs += [root / 'src/d3d' / n for n in ('native_mesh.inc','native_simple.inc','compat/kernel/kernel.h','gpu/prepared.h','gpu/equal_bytes.h','gpu/backend.h')]
inputs += [root / 'src/d3d' / n for n in ('native_mesh_assets.inc','gpu/vertex.h','gpu/vertex.cpp')]
inputs += [root / 'packaging/switch/runtime/direct' / n for n in ('native_mesh.inc','particle_defaults.inc','native_model.inc','native_render_list.inc','native_order_insert.inc','native_model_lights.inc','display.h','display_device.h','presenter.inc','platform.cpp')]
inputs += [root / 'packaging/switch/runtime' / n for n in ('runtime.c','runtime.h','nv2a_boot.c','identity.c','services.h','direct/hooks.c','direct/output.h','scene/bridge.c')]
inputs += [root / 'packaging/switch/runtime' / n for n in ('main.c','settings_panel.inc','settings_catalog.h','recomp_settings.h','scanout.c','scanout.h','combat_perf.h','combat_perf.inc','workers.inc','timers.c','timers.h')]
inputs += [root / 'packaging/switch/runtime' / n for n in ('menu_gpu.c','pgraph_boot.c','player_diagnostics.h','diagnostics_flag.h','mission_perf.h','mission_perf.inc')]
inputs += [experiment / n for n in ('build.py','package.py','material_cache.py','material_guest.py','story_gpu.py','disc_archives.py')]
inputs += [root / 'src/d3d' / n for n in ('scene_recipe.h', 'native_scene_assets.inc', 'native_scene_draw.inc')]
inputs += [root / 'packaging/switch/runtime/direct' / n for n in ('native_scene.inc', 'native_scene_lines.inc')]
inputs += [experiment / 'scene_guest.py', root / 'packaging/switch/runtime/direct/scene_bounds.S',
           root / 'packaging/switch/runtime/direct/model_matrix.S', root / 'packaging/switch/runtime/direct/model_pool.S',
           root / 'packaging/switch/runtime/direct/model_lookup.S',
           root / 'packaging/switch/runtime/direct/model_angle.h', root / 'packaging/switch/runtime/direct/contact_bounds.S',
           root / 'packaging/switch/runtime/direct/actor_scan.S', root / 'packaging/switch/runtime/direct/game_triangle.c',
           root / 'packaging/switch/runtime/direct/contact_pose.c',
           experiment / 'guest_cpu.py', root / 'packaging/switch/runtime/direct/game_checkpoint.S',
           root / 'packaging/switch/runtime/direct/game_product.S', root / 'packaging/switch/runtime/direct/game_convert.S',
           root / 'packaging/switch/runtime/direct/game_regs.h', root / 'packaging/switch/runtime/direct/game_checks.c',
           root / 'packaging/switch/runtime/direct/game_vectors.c', root / 'packaging/switch/runtime/direct/game_lights.c',
           root / 'packaging/switch/runtime/direct/game_x87.c', root / 'packaging/switch/runtime/arm_math.h',
           root / 'packaging/switch/runtime/switch_guest_regs.h',
           experiment / 'particle_guest.py', root / 'packaging/switch/runtime/particle_prepare.h',
           root / 'packaging/switch/runtime/direct/particle_profile.S', root / 'packaging/switch/runtime/direct/particle_packets.S', root / 'packaging/switch/runtime/matrix.h']
inputs += [root / 'packaging/switch/runtime/button_prompts.c', root / 'packaging/switch/runtime/direct/button_prompts.S']
inputs += [root / 'src/costume_menu.c', root / 'packaging/switch/runtime/costume_pictures.h', root / 'packaging/switch/settings/link.py']
inputs += [experiment / 'menu_profile.py', root / 'packaging/switch/runtime/menu_profile.inc',
           root / 'packaging/switch/runtime/direct/menu_profile.S', root / 'packaging/switch/runtime/direct/disc_archives.S']
inputs += [root / 'packaging/switch/runtime' / n for n in ('files.c','files.h','files_bridge.c','files_bridge.h','disc_reads.inc','disc_names.inc','ohci_boot.c','ohci_boot.h','opening_movie.c','prologue_stream.inc')]
inputs += [root / 'packaging/switch/runtime' / n for n in ('movie_audio.inc','audio_boot.c','audio_boot.h','voice_pcm.inc','audio_output.h','audio_output.inc')]
inputs += [experiment / 'story_gpu.inc']
inputs += [root / 'packaging/switch/runtime/direct/acquire_trace.inc']
inputs += [root / 'packaging/switch/nxvk-cache.patch', root / 'packaging/switch/runtime/direct/link-nvk.sh',
           root / 'build/switch-runtime/switch/direct/nvk.o']
inputs += [root / 'build/switch-runtime/core-perf/native-xdk/retained-inputs.txt']
inputs += [root / 'src/d3d/vk/cache_writer.h', root / 'src/d3d/vk/quick_menu.inc', opening / 'package-retained.py']
inputs += [root / 'packaging/switch/runtime' / n for n in ('loading.inc', 'loading_labels.h')]
inputs += [opening / n for n in ('command-record.py', 'batch-bytes.py')]
inputs += [seed / n for n in ('materials.recipes','materials.spirv','manifest.json')]
inputs += [root / 'packaging/switch/runtime/direct' / name for name in
           ('shared_side.S', 'model_walk.S', 'model_translation.S', 'model_transform.S', 'box_strip.c')]
inputs += [experiment / name for name in ('enrolled.py', 'guarded_guest.py', 'guarded_blocks.py', 'mark_pages.py')]
inputs += [root / 'packaging/switch/runtime/direct' / name for name in ('game_spans.h', 'game_preserve.S', 'game_exits.h')]
inputs += [root / 'packaging/switch/runtime/direct' / name for name in ('game_audio.h', 'game_channel.c')]
manifest = {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest() for p in inputs}
manifest['material_cache'] = compatibility()
recorder_hash = (out / 'recorder.sha256').read_text()
if recorder_hash:
    manifest['recorder_profile_sha256'] = recorder_hash
hle_hash = (out / 'hle.sha256').read_text()
if hle_hash:
    manifest['hle_profile_sha256'] = hle_hash
binary = (out / 'ngb-startup.nro').read_bytes()
manifest['nro_sha256'] = hashlib.sha256(binary).hexdigest()
from guest_cpu import MOTION_ENTRIES, VECTOR_UNITS, verify_player_calls
intercepted = json.loads((root / 'build/switch-runtime/core-perf/native-xdk/intercepted.json').read_text())
verify_player_calls(binary, out / 'symbols.gz', intercepted)
manifest['removed_xdk_bodies'] = len(intercepted)
material_guest = root / 'build/switch-runtime/core-perf/native-xdk/material-guest.json'
from guarded_guest import checked_metadata
manifest['guarded_guest'] = checked_metadata(root, material_guest.parent / 'guarded')
manifest['native_material'] = json.loads(material_guest.read_text())
assert manifest['native_material']['all_other_assembly_unchanged']
assert manifest['native_material']['matrix_entries'] == ['00305950', '003059A0', '003066B0']
assert manifest['native_material']['model_pool_entries'] == ['00307F40', '00307FD0']
manifest['guest_cpu'] = {
    'checkpoint': 'compact',
    'actor_scan': '00149CB0',
    'rule_loops': ['0003B1E0', '00193240'],
    'contact_pose': '0013D330',
    'actor_entries': ['0003C3D0', '00015F10', '002E5820'],
    'audio_entries': ['00336360', '003433F0'],
    'triangle': '00142910',
    'math_wrappers': ['00328232', '0036FDB8', '0037A5C5'],
    'checks': ['0003B420', '002E4470'],
    'vectors': [addr for _, _, addresses in VECTOR_UNITS for addr in addresses],
    'motion': list(MOTION_ENTRIES),
}
assert manifest['native_material']['candidate_sha256'] == hashlib.sha256(
    (material_guest.parent / 'recomp_0028.c.o').read_bytes()).hexdigest()
manifest['light_guest'] = json.loads((material_guest.parent / 'light-guest.json').read_text())
assert manifest['light_guest']['light_entry'] == '00317DC0'
assert manifest['light_guest']['candidate_sha256'] == hashlib.sha256((material_guest.parent / 'recomp_0029.c.o').read_bytes()).hexdigest()
manifest['scene_guest'] = json.loads((material_guest.parent / 'scene-guest.json').read_text())
assert manifest['scene_guest']['bounds_entry'] == '001CB730'
assert manifest['scene_guest']['lookup_entries'] == ['001CC4D0', '001CBED0', '001CC7E0']
assert manifest['scene_guest']['midpoint_entry'] == '001D9D20'
assert manifest['scene_guest']['candidate_sha256'] == hashlib.sha256((material_guest.parent / 'recomp_0016.c.o').read_bytes()).hexdigest()
manifest['contact_guest'] = json.loads((material_guest.parent / 'contact-guest.json').read_text())
assert manifest['contact_guest']['triangle_entry'] == '00142910'
assert manifest['contact_guest']['scan_entry'] == '00149CB0'
assert manifest['contact_guest']['candidate_sha256'] == hashlib.sha256(
    (material_guest.parent / 'recomp_0010.c.o').read_bytes()).hexdigest()
particle_object = material_guest.parent / 'recomp_0009.c.o'
manifest['particle_guest'] = json.loads((particle_object.parent / 'particle-guest.json').read_text())
assert manifest['particle_guest']['candidate_sha256'] == hashlib.sha256(particle_object.read_bytes()).hexdigest()
assert b'particle_update_cpu_us,particle_prepare_cpu_us' in binary
assert b'ordered_list_cpu_us,effect_model_prepare_cpu_us,draw_task_other_cpu_us' in binary
assert f'#SESSION,{version},'.encode() in binary
assert b'startup-home.log' not in binary
assert b'shader cache: could not commit buffered entries' in binary, 'rebuild direct/nvk.o with the updated nxvk'
assert b'MESA_SHADER_CACHE_DIR\0' in binary and b'sdmc:/switch/ngb-runtime/cache\0' in binary
assert b'.mesa_shader_cache\0' in binary
assert b'#V,native_frame,entry_us,' in binary
assert b'#M,guest_flip,time_us,event_1_mission_press_2_grid_ready' in binary
assert b'#E,submit_frame,menu_frame,' not in binary
assert b'#O,time_us,min_images,max_images,requested_images,actual_images,command_slots,present_mode,native_swap_interval\n' in binary
assert b'#I,issue_us,read_start_us,read_end_us,' in binary
assert b'#W,submit_frame,strip_draws,' in binary
assert b'#A,submit_frame,material_detail,' in binary
assert b'#E,submit_frame,material_detail,spans,omitted_calls,valid,unused_texture_bindings,alpha_cull_draws,' in binary
assert b'#L,submit_frame,phase,texture_sig,' in binary
assert b'#Y,begin_us,generation_after_acquire,' in binary
assert b'source_frame,image_index,scene_submit_us,window_submit_us,' in binary
for name in ('diagnostics.flag', 'boot.flag', 'menu-perf.flag'):
    assert f'sdmc:/switch/ngb-runtime/{name}\0'.encode() in binary
    (out / name).write_bytes(b'')
for name in ('game-perf.csv', 'menu-perf.csv', 'menu-pc.csv', 'boot.log', 'nxvk-display.log', 'error.log'):
    assert f'sdmc:/switch/ngb-runtime/logs/{name}\0'.encode() in binary
for old in ('alma-perf', 'mission-perf', 'mission-pc', 'mission-gl-sync', 'startup-home'):
    assert f'{old}.flag\0'.encode() not in binary
for old in ('alma-perf', 'mission-perf', 'mission-pc'):
    assert f'{old}.csv\0'.encode() not in binary
(out / 'native-build.json').write_text(json.dumps(manifest, indent=2) + '\n')
print('Native package verified:', out)
