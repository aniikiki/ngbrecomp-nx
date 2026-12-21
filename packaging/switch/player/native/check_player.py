"""Reject diagnostic objects and paths accidentally reintroduced by a retained archive."""
import gzip


def check_player(binary, symbols):
    with gzip.open(symbols, 'rt') as stream:
        names = {line.split()[-1] for line in stream if line.strip()}
    forbidden = ('ngb_combat_', 'ngb_native_diag', 'ngb_native_cpu_', 'ngb_diagnostics_',
                 'ngb_mission_', 'ngb_profile_', 'combat_write_worker', 'ngb_direct_sample_scope',
                 'ngb_kernel_log', 'g_icall_', 'ngb_material_hits', 'ngb_d3d_native_report',
                 'ngb_scene_shader_time', 'ngb_scene_file_time', 'ngb_scene_count_readback',
                 'ngb_reg_recent', 'ngb_reg_entries', 'ngb_reg_current_va', 'bd_ticks',
                 'pt_flip', '__wrap_volkLoadDeviceTable', '__wrap_bqDequeueBuffer',
                 '__wrap_nvMultiFenceWait', '__wrap_eventWait', 'guest_profiles', 'render_profiles',
                 'g_nv2a_stats', 'nv2a_profile_', 'nv2a_pace_', 'pgraph_method_log',
                 'method_stats', 's_method_log', '_ZN3gpu10IdViewMode', '_ZN3gpu6IdView',
                 '_ZN3gpu12g_draw_stack', '_ZN3gpu14g_draw_stack_n', 'ngb_trace_request',
                 'frame_marks', 'mp_rows', 'cp_ring', 'boot_log', '__gcov_init')
    found = sorted(name for name in names if name.startswith(forbidden))
    assert not found, found
    required = {'av_log_set_level', '__libnx_exception_entry', '__nx_exceptiondump', 'ngb_stop', 'ngb_reg_checkpoint',
                'ngb_frontend_menu_controls', 'ngb_audio_device_open', 'ngb_display_present',
                'ngb_d3d_mesh_loaded', 'ngb_d3d_model_loaded', 'ngb_d3d_mesh_archive_released',
                'ngb_material_fixed_bridge', 'ngb_material_texture_bridge'}
    assert required <= names, sorted(required - names)
    for path in ('diagnostics.flag', 'boot.flag', 'menu-perf.flag', 'game-perf.csv', 'menu-perf.csv',
                 'menu-pc.csv', 'boot.log', 'nxvk-display.log', 'materials.csv', 'startup-home.log',
                 'NGB_ITEM_LOG', 'NGB_FLAG_LOG', 'NGB_CHEAT_LOG', 'NGB_CAMERA_LOG',
                 'NGB_NV2A_LIGHTLOG', 'NGB_NV2A_FOGLOG', 'NGB_NATIVE_MESH_VERIFY',
                 'NGB_QUICK_CAPTURE', 'NGB_QUICK_PROBE', 'NGB_D3D_LOGDRAWS',
                 'NGB_NATIVE_MATERIAL\0', 'NGB_NATIVE_MESH\0',
                 'NGB_D3D_IDVIEW', 'NGB_D3D_RTLOG', '[API-WAIT]', '/ids_', '/vertices_', 'NGB_D3D_VIEWLOG',
                 'NV2A_METHOD_STATS', 'NV2A_CLEAR_LOG', 'NV2A_NANWATCH', 'NV2A_WATCH',
                 'NV2A_PSC_LOG', 'NV2A_BUMP_LOG', 'NV2A_SPRITE_LOG', 'GL geometry shader winding:',
                 '[GLOW-CONTINUOUS]', '[GLOW-FOOTPRINT]', '[RT] Set', '[IDVIEW]', '[PSH]', '[BUMP]',
                 '[D3D] draw prim ', '[D3D] bump map ', '[D3D] vertex: converted',
                 'Movie content changes=', 'First decoded movie frame drawn', 'PGRAPH decoded movie frame',
                 'Warning fade steps=', 'scanout captured physical=', 'Main menu GPU draws=',
                 'DirectSound stop pending caller=', 'PFIFO bind sub='):
        assert path.encode() not in binary, path
    assert b'sdmc:/switch/ngb-runtime/logs/error.log\0' in binary
    assert b'[AUDIO] audout error %08x' in binary and b'[ERROR] %s (rc=%08x)' in binary
    assert b'romfs:/.ngb-spirv\0' in binary and b'romfs:/.ngb-recipes\0' in binary
    assert b'shader cache: could not commit buffered entries' in binary
    assert b'MESA_SHADER_CACHE_DIR\0' in binary and b'sdmc:/switch/ngb-runtime/cache\0' in binary
    assert b'.mesa_shader_cache\0' in binary
