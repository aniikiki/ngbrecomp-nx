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

static bool SceneSimpleSurface(uint32_t material, float alpha, unsigned stages, uint32_t tex) {
    const uint32_t geometry = R32(material + 16);
    if ((geometry != 1 && geometry != 2) || stages > 4 || kernel::R8(material + 0x50)) return false;
    unsigned used = stages;
    if (alpha < 1 && R32(material + 0x38) == 0x302 && !R32(material + 0x20)) ++used;
    if (used > 4) return false;
    const uint32_t vb = R32(R32(material + 4) + 8);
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

static void SceneDrawSurface(uint32_t m, float alpha, uint32_t weight, unsigned stages, uint32_t tex) {
#ifdef NGB_NATIVE_DIAG
    bool profile = ngb_native_diag_on;
    if (profile) ngb_direct_mesh_scope(1);
#endif
    ++native_mesh_attempts; ++native_mesh_batches; ++material_batches;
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
    {
        NativeDiagScope diag(ND_STATE);
        bool first_ready = material::PrepareMesh(m, 0, [](uint32_t, uint32_t, uint32_t) { return true; });
        for (unsigned i = first_ready ? 1 : 0; i < stages; ++i) material::Texture<true>(i, tex + 64*i);
    }
    if (fade == 1) {
        ngb_d3d_mesh_simple(0x9777fc, 75, 0x34c, 0xff000000u | (weight * 0x010101u));
        if (R32(m + 0x38) == 1) ngb_d3d_mesh_simple(0x9777c8, 62, 0x344, 0x8001);
    } else if (fade == 2) {
        W32(m + 0x6c, saved_alpha);
        ngb_d3d_mesh_simple(0x9777bc, 59, 0x304, 1);
    } else if (fade == 3) {
        ngb_d3d_mesh_modulate(stages++, (weight << 24) | 0xffffff);
        ngb_d3d_mesh_simple(0x9777bc, 59, 0x304, 1);
    }
    if (stages < 4) {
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
    unsigned i = first;
    for (; i < recipe->count && i - first < 16; ++i) {
        auto part = recipe->parts[i];
        uint32_t live = model + 0x90 + 32*i;
        if (part.pass != kernel::R8(live + 1) || part.material != R32(live + 4)) break;
        if (pass >= 0 && part.pass != unsigned(pass)) continue;
        uint32_t m = part.material;
        unsigned stages = R32(m + 8);
        uint32_t tex = m + 0x60 + (R32(m + 0x20) ? 0x50 : 0);
        if (!SceneSimpleSurface(m, alpha, stages, tex)) break;
        SceneDrawSurface(m, alpha, weight, stages, tex);
    }
    return i - first;
}

// A rigid part with one ordinary surface can be rendered straight from its
// instance. Callers may stream successive poses in transparency order. The
// first dynamic command, release or multi-part model resumes at its own item.
extern "C" int ngb_scene_draw_instance(uint32_t payload, unsigned weight, int enter_scope) {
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
    unsigned stages = R32(m + 8);
    uint32_t tex = m + 0x60 + (R32(m + 0x20) ? 0x50 : 0);
    if (!SceneSimpleSurface(m, alpha, stages, tex)) return 0;
    if (enter_scope) ngb_d3d_model_scope(1);
    if (R32(0x977bd4) != packet[0]) ngb_d3d_model_world(packet[0]);
    SceneDrawSurface(m, alpha, weight, stages, tex);
    return 1;
}
