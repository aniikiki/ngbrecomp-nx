"""Build an isolated native-XDK player NRO; never deploy or overwrite the stable package.

Run in ngb-switch-nxvk:dev after 'build.py guest --player'. The Switch
player links gameplay code directly, without the measurement experiments.
"""
from pathlib import Path
import hashlib
import json
import sys
from material_cache import compatibility

root = Path('/work')
version = '1.01'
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
from link_player import build
out = root / 'build/switch-runtime/history' / version
build(root, seed, out, version)

inputs = [root / 'src/d3d/native_device.inc', root / 'src/d3d/native_material.inc', root / 'src/d3d/hle.cpp',
          root / 'src/d3d/gpu/threaded.cpp', root / 'src/d3d/gpu/readback.h', root / 'src/d3d/vk/backend.cpp']
inputs += [root / 'src/d3d' / n for n in ('diagnostic_env.h','native_diag.h','native_pacing.h','native_cpu_phases.h')]
inputs += [root / 'src/d3d' / n for n in ('native_mesh.inc','native_simple.inc','compat/kernel/kernel.h','compat/core/log.h','gpu/prepared.h','gpu/equal_bytes.h','gpu/backend.h')]
inputs += [root / 'src/d3d' / n for n in ('native_mesh_assets.inc','gpu/vertex.h','gpu/vertex.cpp')]
inputs += [root / 'packaging/switch/runtime/direct' / n for n in ('native_mesh.inc','particle_defaults.inc','native_model.inc','native_render_list.inc','native_order_insert.inc','native_model_lights.inc','display.h','display_device.h','presenter.inc','platform.cpp')]
inputs += [root / 'packaging/switch/runtime' / n for n in ('runtime.c','runtime.h','nv2a_boot.c','identity.c','services.h','direct/hooks.c','direct/output.h','direct/material.h','scene/bridge.c','scene/context.c')]
inputs += [root / 'packaging/switch/runtime' / n for n in ('main.c','settings_panel.inc','settings_catalog.h','recomp_settings.h','scanout.c','scanout.h','workers.inc','timers.c','timers.h')]
inputs += [root / 'packaging/switch/runtime' / n for n in ('menu_gpu.c','pgraph_boot.c','inline_draw.inc','player_diagnostics.h','error_log.h','mission_perf.h')]
inputs += [experiment / n for n in ('build.py','package.py','material_cache.py','material_guest.py','link_player.py','check_player.py','player_dispatch.py','disc_archives.py')]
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
           root / 'packaging/switch/runtime/direct/particle_packets.S', root / 'packaging/switch/runtime/matrix.h']
inputs += [root / 'packaging/switch/runtime/button_prompts.c', root / 'packaging/switch/runtime/direct/button_prompts.S']
inputs += [root / 'src' / name for name in ('cheats.c', 'camera.c', 'quick_ui.c', 'quick_select.c')]
inputs += [root / 'src/costume_menu.c', root / 'packaging/switch/runtime/costume_pictures.h', root / 'packaging/switch/settings/link.py']
inputs += [experiment / 'arcade.py', root / 'tools/pipeline_trilogy.sh']
inputs += sorted((root / 'packaging/switch/runtime/arcade').glob('*.[chS]'))
inputs += sorted((root / 'src/recomp/gen_trilogy').glob('recomp_0*.c'))
inputs += sorted((root / 'src/recomp/gen_trilogy').glob('recomp_*.h'))
inputs += [experiment / 'menu_profile.py', root / 'packaging/switch/runtime/menu_profile.inc',
           root / 'packaging/switch/runtime/direct/menu_profile.S', root / 'packaging/switch/runtime/direct/disc_archives.S']
inputs += [root / 'packaging/switch/runtime' / n for n in ('files.c','files.h','files_bridge.c','files_bridge.h','disc_reads.inc','disc_names.inc','ohci_boot.c','ohci_boot.h','opening_movie.c','prologue_stream.inc')]
inputs += [root / 'packaging/switch/runtime' / n for n in ('movie_audio.inc','audio_boot.c','audio_boot.h','voice_pcm.inc','audio_output.h','audio_output.inc')]
inputs += [root / 'xboxrecomp/src/nv2a_vk/xemu/debug.h']
inputs += [root / 'xboxrecomp/src/nv2a_vk/xemu/pgraph' / name for name in
           ('pgraph.c', 'glsl/vsh.c', 'glsl/psh.c', 'gl/shaders.c', 'gl/draw.c', 'gl/surface.c',
            'gl/vertex.c', 'gl/texture.c', 'gl/gpuprops.c')]
inputs += [root / 'packaging/switch/nxvk-cache.patch', root / 'packaging/switch/runtime/direct/link-nvk.sh',
           root / 'build/switch-runtime/switch/direct/nvk.o']
inputs += [root / 'build/switch-runtime/core-perf/native-xdk/retained-inputs.txt']
inputs += [root / 'src/d3d/vk/cache_writer.h', root / 'src/d3d/vk/quick_menu.inc', opening / 'after-regs.py', opening / 'pixel-write-plan.py']
inputs += [root / 'packaging/switch/runtime' / n for n in ('loading.inc', 'loading_labels.h')]
inputs += [opening / n for n in ('command-record.py', 'batch-bytes.py')]
inputs += [seed / n for n in ('materials.recipes','materials.spirv','manifest.json')]
inputs += [root / 'packaging/switch/runtime/direct' / name for name in
           ('shared_side.S', 'model_walk.S', 'model_translation.S', 'model_transform.S', 'box_strip.c')]
inputs += [root / 'xboxrecomp/tools/recomp/lifter.py', root / 'xboxrecomp/templates/runtime/recomp_types.h']
inputs += [experiment / name for name in ('enrolled.py', 'guarded_guest.py', 'guarded_blocks.py', 'mark_pages.py', 'profile_walks.py')]
inputs += [root / 'packaging/switch/runtime/direct' / name for name in ('player_calls.h', 'game_spans.h', 'game_preserve.S', 'game_exits.h', 'mission_scan.h')]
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
manifest['player_dispatch'] = json.loads((material_guest.parent / 'dispatch/dispatch.json').read_text())['sha256']
assert manifest['native_material']['all_other_assembly_unchanged']
assert manifest['native_material']['matrix_entries'] == ['00305950', '003059A0', '003066B0']
assert manifest['native_material']['model_pool_entries'] == ['00307F40', '00307FD0']
manifest['guest_cpu'] = {
    'checkpoint': 'scheduler-only',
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
from check_player import check_player
check_player(binary, out / 'symbols.gz')
(out / 'native-build.json').write_text(json.dumps(manifest, indent=2) + '\n')
print('Native package verified:', out)
