// Complete mesh submission's renderer boundary. Included after material:: and
// NativeMaterialEnabled. Unmodified game callbacks invalidate the owned state.
extern "C" { uint32_t ngb_native_mesh_enabled = 1; }

// Loading can encounter optional buffers which the game will never draw.
// Inspect only consecutive ordinary pages. This must not commit memory,
// touch an MMIO register, or invoke the guest's access-fault handler.
static const uint8_t* MeshLoadSpan(uint32_t address, unsigned bytes) {
    if (!address || !bytes || uint64_t(address) + bytes > (uint64_t(1) << 32)) return nullptr;
    unsigned covered = std::min(bytes, 4096u - (address & 4095));
    auto* first = static_cast<const uint8_t*>(kernel::ReadPage(address, covered));
    if (!first) return nullptr;
    while (covered < bytes) {
        unsigned n = std::min(bytes - covered, 4096u);
        auto* page = kernel::ReadPage(address + covered, n);
        if (reinterpret_cast<uintptr_t>(page) != reinterpret_cast<uintptr_t>(first) + covered) return nullptr;
        covered += n;
    }
    return first;
}

// Tiny strips already use the renderer's quad/strip batching. Keep the
// longer model indices resident, bounded to 8 MiB across all mesh slots.
static bool ResidentIndexCount(uint32_t count) { return count >= 64 && count <= 2048; }

#include "native_scene_assets.inc"

extern "C" void ngb_d3d_mesh_archive_released(uint32_t archive) {
    ngb_scene_flush_quads();
    mesh_assets::ReleaseArchive(archive);
    ReleaseSceneArchive(archive);
}

extern "C" void ngb_d3d_mesh_loaded(uint32_t address, uint32_t iterator) {
    if ((address & 3) || (address & 0x7fffffffu) < material::cache_base + 0x520 ||
        !iterator || iterator > UINT32_MAX - 4) return;
    const auto* m = reinterpret_cast<const uint32_t*>(MeshLoadSpan(address, 0x60));
    const auto* owner = MeshLoadSpan(iterator + 4, 4);
    if (!m || !owner || m[2] > 4) return;
    uint32_t archive;
    std::memcpy(&archive, owner, 4);
    if (!archive) return;
    auto& mesh = mesh_assets::Register(address, archive);
    const uint8_t* vertex = MeshLoadSpan(m[1], 28);
    if (!vertex) return;
    uint32_t shader;
    std::memcpy(&shader, vertex, 4);
    gpu::PrepareVertexFormat(shader);

    const uint32_t count = m[6] / 2;
    if (!ResidentIndexCount(count) || (m[4] != 1 && m[4] != 2)) return;
    uint32_t header = m[5], offset = 12;
    if (m[4] == 2) {
        std::memcpy(&header, vertex + 24, 4);
        offset = m[5];
    }
    if (!header || header > UINT32_MAX - 4) return;
    const uint8_t* resource = MeshLoadSpan(header + 4, 4);
    if (!resource) return;
    uint32_t base;
    std::memcpy(&base, resource, 4);
    if (base > UINT32_MAX - offset) return;
    if (const uint8_t* data = MeshLoadSpan(base + offset, count * 2)) mesh.ResolveIndices(data, count);
}

static bool NativeMeshEnabled() {
#ifdef NGB_FAULT_ONLY
    return NativeMaterialEnabled();
#else
    if (!NativeMaterialEnabled()) return false;
    static const unsigned mode = [] {
        const char* v = std::getenv("NGB_NATIVE_MESH");
        return v && !std::strcmp(v, "ab") ? 2u : v && !std::strcmp(v, "0") ? 0u : 1u;
    }();
    unsigned phase = (native_frames / 8) & 3;
    return mode == 2 ? phase == 1 || phase == 2 : mode;
#endif
}

// Owned by the current game thread until it reaches a callback, a scheduler
// hand-off, or another material. Each item owns its live indices and pose.
static std::array<gpu::OrderedParticleQuad, gpu::kBillboardsPerDraw> scene_quads;
static unsigned scene_quad_count;

extern "C" void ngb_scene_flush_quads(void) {
    if (!scene_quad_count) return;
    const auto quads = std::span(scene_quads).first(scene_quad_count);
    scene_quad_count = 0;
    if (quads.size() == 1) {
        Draw(6, 0, 4, reinterpret_cast<const uint8_t*>(quads[0].indices.data()), true);
    } else Draw(6, 0, 4, nullptr, true, gpu::CombatEffect::None, {}, quads);
}

// The token lives on the current host/fiber stack. A callback or another guest
// worker must not inherit ownership of its caller's model traversal.
extern "C" unsigned ngb_d3d_model_suspend(void) {
    ngb_scene_flush_quads();
    unsigned depth = native_model_depth;
    native_model_depth = 0; native_mesh_coherent = false;
    return depth;
}
extern "C" void ngb_d3d_model_resume(unsigned depth) {
    ngb_scene_flush_quads();
    native_model_depth = depth; native_mesh_coherent = false;
}
extern "C" void ngb_d3d_model_scope(int enter) {
    ngb_scene_flush_quads();
    native_mesh_coherent = false;
    if (enter) ++native_model_depth;
    else --native_model_depth;
}
extern "C" void ngb_d3d_model_world(uint32_t matrix) {
    W32(0x977bd4, matrix);
    const auto* p = static_cast<const uint32_t*>(ReadPtr(matrix, 64));
    auto* d = static_cast<uint32_t*>(HostPtr(R32(kDevicePtr) + 0xde0, 64));
    // The original rep movsd copies forwards even for overlapping inputs.
    for (unsigned i = 0; i < 16; ++i) d[i] = p[i];
    W32(0x3d83d0, R32(0x3d83d0) | 0x200);
    std::memcpy(g_state.transforms[256].data(), d, 64);
    native_mesh_changed |= gpu::PreparedState::InstanceValues;
}
extern "C" void ngb_d3d_mesh_scope(int enter) {
    if (!native_model_depth) native_mesh_coherent = false;
#ifndef NGB_FAULT_ONLY
    if (enter) ++native_mesh_batches;
#endif
}
extern "C" int ngb_d3d_mesh_allowed(uint32_t address) {
#ifndef NGB_FAULT_ONLY
    ++native_mesh_attempts;
#endif
    return ngb_native_mesh_enabled && NativeMeshEnabled() && R32(address + 8) <= 4;
}
extern "C" int ngb_direct_begin_texture_stage(uint32_t address, uint32_t return_slot, uint32_t texture);
extern "C" int ngb_d3d_mesh_fixed(uint32_t address, uint32_t return_slot) {
    NativeFlush(); NativeDiagScope diag(ND_STATE);
#ifndef NGB_FAULT_ONLY
    ++material_batches;
#endif
    return material::PrepareMesh(address, return_slot, [](uint32_t mesh, uint32_t slot, uint32_t texture) {
        return !native_flushing && (!native_push || R32(kNativeDevice) == native_read) &&
            ngb_direct_begin_texture_stage(mesh, slot, texture);
    });
}
extern "C" int ngb_d3d_mesh_texture(unsigned stage, uint32_t address) {
    if (stage >= 4) return 0;
    NativeFlush(); NativeDiagScope diag(ND_STATE);
    material::Texture<true>(stage, address);
    return 1;
}
extern "C" void ngb_d3d_mesh_simple(uint32_t cache, unsigned state, unsigned method, uint32_t value) {
    if (R32(cache) == value) return;
    NativeFlush();
    material::Tables<true> t;
    t.Simple(cache, state, method, value);
}
extern "C" void ngb_d3d_mesh_disable(unsigned stage) {
    const auto* ops = static_cast<const uint32_t*>(HostPtr(0x9779a8 + stage * 128, 5 * sizeof(uint32_t)));
    if (ops[0] == 1 && ops[4] == 1) return;
    material::Tables<true> t;
    t.Texture(stage, 0x9779a8, 12, 1, 0x800);
    t.Texture(stage, 0x9779b8, 16, 1, 0x800);
}
// A line consumes vertex colour and alpha. Update the same title registers
// and deferred device state as a material, including transitions from sprites.
extern "C" uint32_t ngb_d3d_line_diffuse(uint32_t previous_ecx) {
    const auto* ops = static_cast<const uint32_t*>(ReadPtr(0x9779a8, 8 * sizeof(uint32_t)));
    if (ops[0] == 2 && !ops[2] && ops[4] == 2 && !ops[6]) return previous_ecx;
    material::Tables<true> t;
    const uint32_t diffuse[] = {2, ops[1], 0, ops[3], 2, ops[5], 0, ops[7]};
    material::ApplyCombiner(t, 0, diffuse, true);
    return t.dirty;
}
extern "C" void ngb_d3d_line_unlit() {
    if (!R32(0x977868) && !R32(0x977840)) return;
    material::Tables<true> t;
    t.Deferred(0x977868, 102, 0, 0x1200);
    t.Deferred(0x977840, 92, 0, 0x2000);
}
extern "C" void ngb_d3d_mesh_unbind(unsigned stage) {
    uint32_t cache = 0x977968 + stage * 4;
    if (!R32(cache)) return;
    W32(cache, 0);
    NativeFlush();
    NativeBind(R32(kNativeDevice + 0xf88 + stage * 4), 0);
    W32(kNativeDevice + 0xf88 + stage * 4, 0);
    g_state.textures[stage] = 0;
    native_mesh_changed |= Groups::TextureBinding(stage) | Groups::BoundHeader(stage);
}
// The first unused stage usually stays disabled from the previous mesh.
// Its colour, alpha and resource registers share one guest page.
extern "C" void ngb_d3d_mesh_end_stage(unsigned stage) {
    constexpr uint32_t bindings = 0x977968, ops = 0x9779a8;
    const auto* active = static_cast<const uint32_t*>(ReadPtr(bindings, ops - bindings + 3 * 128 + 20));
    const auto* stage_ops = active + (ops - bindings) / 4 + stage * 32;
    if (stage_ops[0] != 1 || stage_ops[4] != 1) ngb_d3d_mesh_disable(stage);
    if (active[stage]) ngb_d3d_mesh_unbind(stage);
}
extern "C" void ngb_d3d_mesh_modulate(unsigned stage, uint32_t color) {
    // Fading particles reuse the same stage and change only its colour.
    constexpr uint32_t base = 0x9779a8;
    const auto* ops = static_cast<const uint32_t*>(HostPtr(base + stage * 128, 8 * sizeof(uint32_t)));
    if (ops[0] != 3 || ops[3] != 1 || ops[4] != 4 || ops[6] != 3 || ops[7] != 1) {
        material::Tables<true> t;
        t.Texture(stage, 0x9779b4, 15, 1, 0x800);
        t.Texture(stage, 0x9779a8, 12, 3, 0x800);
        t.Texture(stage, 0x9779c0, 18, 3, 0x800);
        t.Texture(stage, 0x9779c4, 19, 1, 0x800);
        t.Texture(stage, 0x9779b8, 16, 4, 0x800);
    }
    material::SetTextureFactor(color);
}
extern "C" void ngb_d3d_mesh_draw(uint32_t address) {
    if (!R32(address + 0x1c)) return;
    NativeFlush();
#ifndef NGB_FAULT_ONLY
    if (native_mesh_coherent) ++native_mesh_reused;
    else ++native_mesh_syncs;
#endif
    SyncOwnedState(address);
#ifndef NGB_FAULT_ONLY
    ++native_mesh_draws;
#endif
    // Pin no pointer across the flush or draw. If one ordinary page holds
    // both the vertex record and geometry, validate that page only once.
    const auto* page = static_cast<const uint8_t*>(kernel::ReadPage(address + 4, 24));
    uint32_t geometry[3];
    std::memcpy(geometry, page ? page + 12 : ReadPtr(address + 0x10, sizeof geometry), sizeof geometry);
    uint32_t kind = geometry[0], data = geometry[1];
    // The game's screen-history controller owns bit 2 while the trail is active.
    // Its additive mesh layers come through this material boundary before Vulkan.
    gpu::CombatEffect effect = gpu::CombatEffect::None;
    if (g_state.simple[gpu::kMBlendEnable / 4] && g_state.simple[gpu::kMSrcBlend / 4] == 0x302 &&
        g_state.simple[gpu::kMDestBlend / 4] == 1 && CombatEffectsEnabled() && (R32(0xc0611c) & 4))
        effect = gpu::CombatEffect::Transparent;
    if (!kind) RunPushBuffer(data, true, effect);
    else {
        uint32_t count = geometry[2] / 2;
        uint32_t indices;
        if (kind == 1) indices = R32(data + 4) + 12;
        else {
            uint32_t vertex;
            if (page) std::memcpy(&vertex, page, sizeof vertex);
            else vertex = R32(address + 4);
            indices = R32(R32(vertex + 0x18) + 4) + data;
        }
        if (!indices) return;
        const auto* live = static_cast<const uint8_t*>(ReadPtr(indices, size_t(count) * 2));
        if (ResidentIndexCount(count)) {
            if (auto* mesh = mesh_assets::Find(address)) {
                // A billboard may need its topology and bounds on this thread.
                // Only hand off strips that cannot satisfy CanInstanceBillboards.
                if (g_state.ps || g_state.rs[gpu::kRsVertexBlend] || !g_state.rs[gpu::kRsZEnable] ||
                    !g_state.simple[gpu::kMBlendEnable / 4] || g_state.simple[gpu::kMSrcBlend / 4] != 0x302 ||
                    (g_state.simple[gpu::kMDestBlend / 4] != 1 && g_state.simple[gpu::kMDestBlend / 4] != 0x303) ||
                    g_state.simple[gpu::kMBlendOp / 4] != 0x8006) {
                    const auto& bucket = mesh_assets::BucketFor(address);
                    const auto slot = 2 * (&bucket - mesh_assets::buckets) + (mesh - bucket.ways);
                    Draw(6, 0, count, live, true, effect, {}, {}, uint16_t(slot + 1));
                    return;
                }
                // Draw records the batch's owning copy synchronously. The
                // mesh belongs to this thread until the next guest call.
                const auto& snapshot = mesh->ResolveIndices(live, count);
                Draw(6, 0, count, snapshot->data(), true, effect, snapshot);
                return;
            }
        }
        Draw(6, 0, count, live, true, effect);
    }
}
#include "native_scene_draw.inc"

#ifndef NGB_FAULT_ONLY
extern "C" void ngb_d3d_mesh_stats(uint64_t out[8]) {
    out[0] = native_frames; out[1] = ngb_native_mesh_enabled;
    out[2] = native_mesh_attempts; out[3] = native_mesh_batches;
    out[4] = native_mesh_draws; out[5] = native_mesh_syncs; out[6] = native_mesh_reused;
    out[7] = native_completed_draws;
    native_mesh_attempts = native_mesh_batches = native_mesh_draws = native_mesh_syncs = native_mesh_reused = 0;
    ngb_native_mesh_enabled = NativeMeshEnabled();
}

#endif
#ifdef NGB_NATIVE_XDK
// An idle poll still observes the render thread's completion fence. Leave
// pending draws, visibility changes and callbacks to the usual service.
extern "C" int ngb_d3d_poll_quiet(uint64_t until) {
#ifdef NGB_NATIVE_DIAG
    if (ngb_native_diag_sample) return 0;
#endif
    if (!native_push || native_polling || scene_quad_count || native_mesh_coherent ||
        until >= native_vblank_due) return 0;
    return native_callbacks.empty() || (g_backend && g_backend->FencePending(native_callbacks.front().fence));
}

#ifdef NGB_NATIVE_DIAG
extern "C" void ngb_d3d_record_quiet_poll(void) {
    NativeDiagScope diag(ND_POLL);
}
#endif
#endif
