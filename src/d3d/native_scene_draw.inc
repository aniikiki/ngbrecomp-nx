#include "scene_recipe.h"

// A final internal release can enter the title's allocator. Such a mesh needs
// the ordinary callback frame, even if the material has no explicit commands.
static bool SceneSafeBinding(uint32_t bound, uint32_t wanted) {
    if (!bound || bound == wanted) return true;
    uint32_t common = R32(bound);
    // Several stages can unbind the same header in this surface. Its current
    // internal count alone cannot guarantee it will survive the last unbind.
    if (!(common & 0xffff) || !(common & 0x780000)) return false;
    return (common & 0x70000) != 0x50000 || !R32(bound + 20);
}

static bool SceneSimpleSurface(uint32_t material, float alpha, unsigned& stages, uint32_t& tex) {
    // The preflight ends before BindVertex can call back into the allocator.
    // Only inspect a whole descriptor when it fits on one ordinary page.
    const auto* page = static_cast<const uint8_t*>(kernel::ReadPage(material, 0x51));
    auto word = [&](unsigned offset) {
        if (!page) return R32(material + offset);
        uint32_t value;
        std::memcpy(&value, page + offset, sizeof value);
        return value;
    };
    stages = word(8);
    const bool lit = word(0x20) != 0;
    tex = material + 0x60 + (lit ? 0x50 : 0);
    const uint32_t geometry = word(16);
    if ((geometry != 1 && geometry != 2) || stages > 4 ||
        (page ? page[0x50] : kernel::R8(material + 0x50))) return false;
    unsigned used = stages;
    if (alpha < 1 && word(0x38) == 0x302 && !word(0x20)) ++used;
    if (used > 4) return false;
    const uint32_t vb = R32(word(4) + 8);
    if (!SceneSafeBinding(R32(0x3d93b0), vb)) return false;
    for (unsigned i = 0; i < stages; ++i) {
        if (!SceneSafeBinding(R32(kNativeDevice + 0xf88 + 4*i), R32(tex + 64*i + 4))) return false;
    }
    if (used < 4) {
        unsigned old = R32(0xc0ebb0);
        if (old >= 4) return false;
        // The title unbinds the first unused stage even if it exceeds old.
        for (unsigned i = used; i <= std::max(used, old); ++i)
            if (R32(0x977968 + 4*i) && !SceneSafeBinding(R32(kNativeDevice + 0xf88 + 4*i), 0)) return false;
    }
    return true;
}

#ifdef NGB_NATIVE_DIAG
extern "C" void ngb_direct_mesh_scope(int enter);
#endif

// Consecutive unlit instances can share the same fixed and sampler state even
// across meshes, textures and vertex buffers. Bind resources in title order
// and read each descriptor after the bind, just as the ordinary path does.
static bool ScenePrepareUnlit(NgbSceneMaterial& active, uint32_t m, unsigned stages, uint32_t tex, unsigned fade) {
    material::BindVertex(m);
    const auto* surface = static_cast<const uint32_t*>(ReadPtr(m, 0x60));
    const uint32_t* settings = surface + 8;
    const uint32_t fog = settings[1] && R32(0x44b3c0);
    const bool reuse = active.stages <= 4 && native_mesh_coherent;
    // FixedParameters applies the base blend and fading overrides it before
    // the draw. An identical surface and fade already have the final blend.
    if (!reuse || active.fade != fade || active.fog != fog || !gpu::SameRecord<sizeof active.fixed>(active.fixed, settings)) {
        const auto* cache = static_cast<const uint32_t*>(ReadPtr(material::cache_base, 0x520));
        material::FixedParameters<true>(m, surface, cache);
        std::memcpy(active.fixed, settings, sizeof active.fixed);
        active.fog = fog;
    }
    for (unsigned i = 0; i < stages; ++i) {
        const uint32_t address = tex + 64 * i;
        const uint32_t* sampler = material::BindTexture(i, address, nullptr);
        if (reuse && i < active.stages &&
            gpu::SameRecord<sizeof active.sampler[i]>(active.sampler[i], sampler + 4)) continue;
        material::TextureParameters<true>(i, address, sampler);
        std::memcpy(active.sampler[i], sampler + 4, sizeof active.sampler[i]);
    }
    const bool same_tail = reuse && active.stages == stages && (active.fade == 3) == (fade == 3);
    active.stages = stages;
    active.fade = fade;
    return same_tail;
}

static void SceneDrawSurface(uint32_t m, float alpha, uint32_t weight, unsigned stages, uint32_t tex,
                             NgbSceneMaterial* active = nullptr) {
#ifdef NGB_NATIVE_DIAG
    bool profile = ngb_native_diag_on;
    if (profile) ngb_direct_mesh_scope(1);
#endif
#ifndef NGB_FAULT_ONLY
    ++native_mesh_attempts; ++native_mesh_batches; ++material_batches;
#endif
    NativeFlush();
    uint32_t fade = 0, saved_alpha = 0;
    W32(0x44b3c4, std::bit_cast<uint32_t>(alpha));
    if (alpha < 1.f) {
        if (R32(m + 0x38) != 0x302) fade = 1;
        else if (R32(m + 0x20)) {
            fade = 2;
            saved_alpha = R32(m + 0x6c);
            W32(m + 0x6c, std::bit_cast<uint32_t>(std::bit_cast<float>(saved_alpha) * alpha));
        } else fade = 3;
    }
    bool same_tail = false;
    {
        NativeDiagScope diag(ND_STATE);
        if (active && tex == m + 0x60 && (m & 0x7fffffffu) >= material::cache_base + 0x520) {
            same_tail = ScenePrepareUnlit(*active, m, stages, tex, fade);
        } else {
            if (active) active->stages = NGB_SCENE_NO_MATERIAL;
            bool first_ready = material::PrepareMesh(m, 0, [](uint32_t, uint32_t, uint32_t) { return true; });
            for (unsigned i = first_ready ? 1 : 0; i < stages; ++i) material::Texture<true>(i, tex + 64*i);
        }
    }
    if (fade == 1) {
        ngb_d3d_mesh_simple(0x9777fc, 75, 0x34c, 0xff000000u | (weight * 0x010101u));
        if (R32(m + 0x38) == 1) ngb_d3d_mesh_simple(0x9777c8, 62, 0x344, 0x8001);
    } else if (fade == 2) {
        W32(m + 0x6c, saved_alpha);
        ngb_d3d_mesh_simple(0x9777bc, 59, 0x304, 1);
    } else if (fade == 3) {
        const uint32_t color = (weight << 24) | 0xffffff;
        if (same_tail) material::SetTextureFactor(color);
        else ngb_d3d_mesh_modulate(stages, color);
        ++stages;
        ngb_d3d_mesh_simple(0x9777bc, 59, 0x304, 1);
    }
    if (stages < 4 && !same_tail) {
        unsigned old = R32(0xc0ebb0);
        ngb_d3d_mesh_end_stage(stages);
        W32(0xc0ebb0, stages);
        while (stages < old) ngb_d3d_mesh_unbind(++stages);
    }
    ngb_d3d_mesh_draw(m);
    W32(0x44b3c4, R32(0x41494c));
#ifdef NGB_NATIVE_DIAG
    if (profile) ngb_direct_mesh_scope(0);
#endif
}

// The returned prefix is committed. Re-enter the ordinary mesh at exactly
// the first command callback, edited descriptor or resource-lifetime boundary.
extern "C" unsigned ngb_scene_draw_parts(uint32_t model, unsigned first, int pass,
                                        uint32_t opacity, unsigned weight) {
    if (!ngb_scene_enabled || R32(0xc05fcc) || native_flushing ||
        (native_push && R32(kNativeDevice) != native_read)) return 0;
    float alpha = std::bit_cast<float>(opacity);
    if (!std::isfinite(alpha) || alpha <= 0.f || R32(0x4148c8) != 0x3f800000) return 0;
    const auto* recipe = ngb_scene_recipe(model);
    if (!recipe || recipe->count != R32(model + 8)) return 0;
    // A model prefix is synchronous. Neither a skipped pass nor a rejected
    // part can leave material state live across a callback or a guest poll.
    NgbSceneMaterial active;
    active.stages = NGB_SCENE_NO_MATERIAL;
    unsigned i = first;
    for (; i < recipe->count && i - first < 16; ++i) {
        auto part = recipe->parts[i];
        uint32_t live = model + 0x90 + 32*i;
        if (part.pass != kernel::R8(live + 1) || part.material != R32(live + 4)) break;
        if (pass >= 0 && part.pass != unsigned(pass)) continue;
        uint32_t m = part.material;
        unsigned stages;
        uint32_t tex;
        if (!SceneSimpleSurface(m, alpha, stages, tex)) break;
        SceneDrawSurface(m, alpha, weight, stages, tex, &active);
    }
    return i - first;
}

static bool SceneQueueQuad(uint32_t m, uint32_t world, float alpha, unsigned weight, const NgbSceneMaterial& active) {
    // The preceding ordinary draw established every shared register. Only its
    // stage-zero binding, vertex stream, colour and pose may change in this run.
    if (active.stages != 1 || active.fade != 3 || !native_mesh_coherent || alpha >= 1.f ||
        active.fixed[0] || active.fixed[3] || active.fixed[6] != 0x302 || active.fixed[7] != 1 ||
        g_state.vs_handle != 0x142 || R32(0x9776c8) != 0x142 || gpu::g_shader_hooks || !g_backend ||
        (m & 0x7fffffffu) < material::cache_base + 0x520 ||
        ((R32(0xc0611c) & 4) && CombatEffectsEnabled())) return false;
    const auto* surface = reinterpret_cast<const uint32_t*>(MeshLoadSpan(m, 0xa0));
    if (!surface || surface[2] != 1 || (surface[4] != 1 && surface[4] != 2) || surface[6] != 8 ||
        !surface[7] || (surface[20] & 255) || !gpu::SameRecord<sizeof active.fixed>(surface + 8, active.fixed) ||
        active.fog != unsigned(surface[9] && R32(0x44b3c0))) return false;
    const uint32_t* sampler = surface + 0x60 / 4;
    if (sampler[15] || !gpu::SameRecord<sizeof active.sampler[0]>(sampler + 4, active.sampler[0])) return false;
    const auto* vertex = reinterpret_cast<const uint32_t*>(MeshLoadSpan(surface[1], 28));
    if ((surface[1] & 3) || !vertex || vertex[0] != 0x142 || vertex[4] != 24) return false;
    const uint32_t vb = vertex[2], texture = sampler[1];
    if (!vb || !texture || (R32(vb) & 0x80000000) ||
        !SceneSafeBinding(R32(0x3d93b0), vb) || !SceneSafeBinding(R32(kNativeDevice + 0xf88), texture)) return false;
    const uint32_t header = surface[4] == 1 ? surface[5] : vertex[6];
    const uint32_t offset = surface[4] == 1 ? 12 : surface[5];
    if (!header || header > UINT32_MAX - 4 || (header & 3)) return false;
    const auto* base = reinterpret_cast<const uint32_t*>(MeshLoadSpan(header + 4, 4));
    if (!base || *base > UINT32_MAX - offset) return false;
    const void* indices = MeshLoadSpan(*base + offset, 8);
    if (!indices) return false;

#ifdef NGB_NATIVE_DIAG
    bool profile = ngb_native_diag_on;
    if (profile) ngb_direct_mesh_scope(1);
#endif
    if (R32(0x977bd4) != world) ngb_d3d_model_world(world);
    W32(0x44b3c4, std::bit_cast<uint32_t>(alpha));
    material::BindStream(vb, 24);
    material::BindTexture(0, m + 0x60, sampler);
    material::SetTextureFactor((weight << 24) | 0xffffff);
    SyncOwnedState(m);
    auto& q = scene_quads[scene_quad_count++];
    q.instance = {g_state.transforms[256], g_state.rs[gpu::kRsTextureFactor]};
    q.stream = g_state.streams[0];
    q.texture = g_state.textures[0];
    std::memcpy(q.indices.data(), indices, sizeof q.indices);
#ifndef NGB_FAULT_ONLY
    ++native_mesh_attempts; ++native_mesh_batches; ++material_batches; ++native_mesh_draws; ++native_mesh_reused;
#endif
    if (scene_quad_count == scene_quads.size()) ngb_scene_flush_quads();
    W32(0x44b3c4, R32(0x41494c));
#ifdef NGB_NATIVE_DIAG
    if (profile) ngb_direct_mesh_scope(0);
#endif
    return true;
}

// A rigid part with one ordinary surface can be rendered straight from its
// instance. The first dynamic command, release or multi-part model resumes
// at its own item in the live transparency order.
extern "C" int ngb_scene_draw_instance(uint32_t payload, unsigned weight, int enter_scope, NgbSceneMaterial* active) {
    if (!ngb_scene_enabled || native_flushing || R32(0xc05fcc) ||
        (native_push && R32(kNativeDevice) != native_read)) return 0;
    uint32_t packet[6];
    std::memcpy(packet, ReadPtr(payload, sizeof packet), sizeof packet);
    if (packet[5]) return 0;
    const auto* recipe = ngb_scene_recipe(packet[2]);
    if (!recipe || recipe->count != 1 || R32(packet[2] + 8) != 1) return 0;
    uint32_t m = recipe->parts[0].material;
    if (m != R32(packet[2] + 0x94) || R32(0x4148c8) != 0x3f800000) return 0;
    float alpha = std::bit_cast<float>(packet[4]);
    if (!(alpha > 0.f) || !std::isfinite(alpha)) return 0;
    if (recipe->particle_quad && !enter_scope && active && SceneQueueQuad(m, packet[0], alpha, weight, *active)) return 1;
    unsigned stages;
    uint32_t tex;
    if (!SceneSimpleSurface(m, alpha, stages, tex)) return 0;
    ngb_scene_flush_quads();
    if (enter_scope) ngb_d3d_model_scope(1);
    if (R32(0x977bd4) != packet[0]) ngb_d3d_model_world(packet[0]);
    SceneDrawSurface(m, alpha, weight, stages, tex, active);
    return 1;
}
