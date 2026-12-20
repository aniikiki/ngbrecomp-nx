"""Differential test against the actual generated mesh submission and commands."""
from pathlib import Path
import re
import subprocess

root = Path(__file__).resolve().parents[4]
out = root / 'build/switch-runtime/core-perf/native-mesh-test'
out.mkdir(parents=True, exist_ok=True)
source = (root / 'build/switch-runtime/gen/recomp_0028.c').read_text()
def functions(addresses):
    return '\n'.join(re.search(r'void sub_' + a + r'\(void\)\n\{.*?\n}', source, re.S)[0] for a in addresses)
(out / 'reference.inc').write_text(functions(['0030B7E0','0030BA30','0030D630']))
callback = functions(['0030C2A0']).split('loc_0030C32E: ;\n', 1)[1]
(out / 'reference_callback.inc').write_text('static void reference_callback() {\n' + callback)
reference = functions(['0030BCA0','0030C240'])
# The control is the shipped 0.57.6 path, whose two material calls are native.
reference = reference.replace('RECOMP_ABI_CALL(0x0030B7E0u, sub_0030B7E0)', 'ngb_direct_material_fixed()')
reference = reference.replace('RECOMP_ABI_CALL(0x0030BA30u, sub_0030BA30)', 'ngb_direct_material_texture()')
(out / 'reference_mesh.inc').write_text(reference)
(out / 'reference_model.inc').write_text(functions(['003078B0','00307A10']))
# Compare each model body with the mesh bridge it calls in the package.
models = functions(['003078B0', '00307A10'])
for address in ['003078B0', '00307A10']:
    models = models.replace('void sub_' + address + '(void)', 'static void replay_' + address + '(void)')
mesh_call = 'RECOMP_ABI_CALL(0x0030BCA0u, sub_0030BCA0)'
assert models.count(mesh_call) == 2
(out / 'replay_models.inc').write_text(models.replace(mesh_call, 'sorted_mesh_call()'))
adapter = (root / 'src/d3d/native_mesh.inc').read_text()
scene = (root / 'src/d3d/native_scene_draw.inc').read_text()
(out / 'scene_surface.inc').write_text(scene[:scene.index('// The returned prefix')])
(out / 'scene_queue.inc').write_text(
    adapter[adapter.index('static const uint8_t* MeshLoadSpan'):adapter.index('// Tiny strips')] +
    adapter[adapter.index('static std::array<gpu::OrderedParticleQuad'):adapter.index('// The token lives')] +
    scene[scene.index('static bool SceneQueueQuad'):scene.index('// A rigid part')])
setters = ('simple', 'disable', 'unbind', 'end_stage', 'modulate')
line_setters = ('diffuse', 'unlit')
(out / 'line_setters.inc').write_text('\n'.join(
    re.search(r'extern "C" ((?:void|uint32_t) ngb_d3d_line_' + name + r'\([^)]*\) \{.*?\n})', adapter, re.S)[1]
    for name in line_setters))
(out / 'mesh_setters.inc').write_text('\n'.join(
    re.search(r'extern "C" (void ngb_d3d_mesh_' + name + r'\([^)]*\) \{.*?\n})', adapter, re.S)[1]
    for name in setters))
ordered = functions(['00308D50', '0030D6D0', '00307B80']).replace(
    'RECOMP_ABI_CALL(0x0030BCA0u, sub_0030BCA0)', 'sorted_mesh_call()')
source = (root / 'build/switch-runtime/gen/recomp_0016.c').read_text()
ordered += '\n' + functions(['001CB260', '001CB510', '001CB3B0'])
source = (root / 'build/switch-runtime/gen/recomp_0029.c').read_text()
(out / 'reference_render_list.inc').write_text(ordered + '\n' + functions(['00318410']))
(out / 'reference_lights.inc').write_text(functions(['00318000','00317D10']))
subprocess.run(['clang++','-std=c++20','-O2','-g','-fno-strict-aliasing','-ffp-contract=off',
    '-fsanitize=address,undefined','-Wno-parentheses-equality','-I'+str(out),'-I'+str(root/'src/d3d'),
    str(Path(__file__).with_suffix('.cpp')),'-o',str(out/'test')],check=True)
subprocess.run([out/'test'],check=True)
recorder = (root / 'src/d3d/gpu/threaded.cpp').read_text()
submission = (root / 'src/d3d/hle.cpp').read_text()
start = submission.index('extern "C" uint16_t ngb_fast_page_bytes[')
end = submission.index('using submission::R32;', start)
(out / 'submission_reads.inc').write_text(submission[start:end])
# Compile the actual producer without starting a renderer or a guest thread.
vertex = (root / 'src/d3d/gpu/vertex.cpp').read_text()
start = vertex.index('IndexBounds IndexRange(')
slot = recorder.index('struct IndexSlot {')
(out / 'record_indices.inc').write_text(vertex[start:vertex.index('\n}', start)+2] + '\n' +
    recorder[slot:recorder.index('\n};', slot)+3])
methods = recorder.index('    uint32_t RetainIndices(')
fields = recorder.index('    static constexpr size_t kIndexSets')
(out / 'capture_indices.inc').write_text(recorder[methods:recorder.index('    // A per-draw resolve', methods)] +
    recorder[fields:recorder.index('    bool recording_visibility_', fields)])

start = recorder.index('    void WriteDelta(')
end = recorder.index('    template<size_t I>\n    void SendFixedRange(', start)
(out / 'state_delta.inc').write_text(recorder[start:end] + '#endif\n')
subprocess.run(['clang++','-std=c++20','-O2','-DNGB_DIRECT3D','-fsanitize=address,undefined',
    '-I'+str(out),'-I'+str(root/'src/d3d/compat'),'-I'+str(root/'src/d3d'),str(Path(__file__).with_name('test_descriptor_pages.cpp')),
    '-o',str(out/'test-descriptor-pages')],check=True)
subprocess.run([out/'test-descriptor-pages'],check=True)
