"""Link and audit the complete player. Never upload or touch an installed copy."""

import json
import hashlib
from pathlib import Path

from base import NATIVE, PAGE, GUARDED, SEED, digest
from registers import ROOT, BASE
from material_cache import compatibility
from link_player import build

root = ROOT
player = Path(__file__).resolve().parents[1]
version = (player / 'VERSION').read_text().strip()
seed = SEED
out = root / 'build/dist'
inputs = NATIVE / 'inputs.txt'
seed_manifest = json.loads((seed / 'manifest.json').read_text())
assert seed_manifest['epoch'] == compatibility()['epoch'], 'rebuild the seed for this renderer'
assert hashlib.sha256((seed / 'materials.recipes').read_bytes()).hexdigest() == seed_manifest['recipe_sha256']
assert hashlib.sha256((seed / 'materials.spirv').read_bytes()).hexdigest() == seed_manifest['spirv_sha256']
(NATIVE / 'material_epoch.h').write_text('#define NGB_D3D_CACHE_EPOCH "' + seed_manifest['epoch'] + '"\n')
build(
    root, seed, out, version, native=NATIVE, page=PAGE, guarded=GUARDED, arcade=BASE / 'arcade', inputs=inputs
)

# Only paths relative to the source tree and the private build mount are
# recorded. No absolute host paths, disc contents or generated code are exported.
sources = [
    player / 'VERSION',
    player.parent / 'build-player.sh',
    player.parent / 'build-nxvk.sh',
    player.parent / 'build-nxvk-in-container.sh',
    root / 'assets/fonts/LiberationSerif-Bold.ttf',
    player.parent / 'branding/loading-caption.gz',
    player / 'sources.lock',
    player / 'inputs/manifest.json',
    root / 'packaging/switch/nxvk-cache.patch',
    root / 'packaging/switch/Dockerfile.nxvk',
    BASE / 'switch/direct/nvk.o',
    BASE / 'branding/loading.rgba',
    BASE / 'branding/ngb-icon.jpg',
    inputs,
    seed / 'materials.spirv',
    seed / 'materials.recipes',
]
for directory in (
    player,
    player.parent / 'runtime',
    player.parent / 'settings',
    player.parent / 'branding',
    player.parent / 'texture-preload',
    root / 'src/d3d',
    root / 'xboxrecomp/tools',
    root / 'xboxrecomp/templates/runtime',
    BASE / 'gen',
    BASE / 'arcade',
):
    sources += sorted(
        f
        for f in directory.rglob('*')
        if f.is_file() and f.suffix in {'.c', '.h', '.cpp', '.inc', '.py', '.sh', '.S', '.cmake', '.txt'}
    )
sources += sorted((root / 'src').glob('*.c')) + sorted((root / 'src').glob('*.json'))
manifest = {
    'version': version,
    'material_cache': compatibility(),
    'inputs': {str(p.relative_to(root)): digest(p) for p in sources},
    'executables': {n: digest(root / 'game_files' / n) for n in ('default.xbe', 'NinjaTrilogy.xbe')},
}
binary = (out / 'ngb-startup.nro').read_bytes()
manifest['nro_sha256'] = hashlib.sha256(binary).hexdigest()
from guest_cpu import MOTION_ENTRIES, VECTOR_UNITS, verify_player_calls

intercepted = json.loads((NATIVE / 'intercepted.json').read_text())
verify_player_calls(binary, out / 'symbols.gz', intercepted)
manifest['removed_xdk_bodies'] = len(intercepted)
material_guest = NATIVE / 'material-guest.json'
from guarded_guest import checked_metadata

manifest['guarded_guest'] = checked_metadata(root, GUARDED)
manifest['native_material'] = json.loads(material_guest.read_text())
manifest['player_dispatch'] = json.loads((material_guest.parent / 'dispatch/dispatch.json').read_text())[
    'sha256'
]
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
assert (
    manifest['native_material']['candidate_sha256']
    == hashlib.sha256((material_guest.parent / 'recomp_0028.c.o').read_bytes()).hexdigest()
)
manifest['light_guest'] = json.loads((material_guest.parent / 'light-guest.json').read_text())
assert manifest['light_guest']['light_entry'] == '00317DC0'
assert (
    manifest['light_guest']['candidate_sha256']
    == hashlib.sha256((material_guest.parent / 'recomp_0029.c.o').read_bytes()).hexdigest()
)
manifest['scene_guest'] = json.loads((material_guest.parent / 'scene-guest.json').read_text())
assert manifest['scene_guest']['bounds_entry'] == '001CB730'
assert manifest['scene_guest']['lookup_entries'] == ['001CC4D0', '001CBED0', '001CC7E0']
assert manifest['scene_guest']['midpoint_entry'] == '001D9D20'
assert (
    manifest['scene_guest']['candidate_sha256']
    == hashlib.sha256((material_guest.parent / 'recomp_0016.c.o').read_bytes()).hexdigest()
)
manifest['contact_guest'] = json.loads((material_guest.parent / 'contact-guest.json').read_text())
assert manifest['contact_guest']['triangle_entry'] == '00142910'
assert manifest['contact_guest']['scan_entry'] == '00149CB0'
assert (
    manifest['contact_guest']['candidate_sha256']
    == hashlib.sha256((material_guest.parent / 'recomp_0010.c.o').read_bytes()).hexdigest()
)
particle_object = material_guest.parent / 'recomp_0009.c.o'
manifest['particle_guest'] = json.loads((particle_object.parent / 'particle-guest.json').read_text())
assert (
    manifest['particle_guest']['candidate_sha256'] == hashlib.sha256(particle_object.read_bytes()).hexdigest()
)
from check_player import check_player

check_player(binary, out / 'symbols.gz')
(out / 'native-build.json').write_text(json.dumps(manifest, indent=2) + '\n')
files = ('ngb-startup.nro', 'symbols.gz', 'linked-inputs.txt', 'native-build.json')
(out / 'SHA256SUMS').write_text(''.join(f'{digest(out / n)}  {n}\n' for n in files))
print('Native package verified', version, manifest['nro_sha256'])
