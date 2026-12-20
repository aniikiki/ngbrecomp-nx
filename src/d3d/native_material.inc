// Included by hle.cpp after native_device.inc. This is the title's material
// submission (0030B7E0 + 0030BA30), not another implementation of the XDK.
// Keep the title's cache coherent: effects also inspect and update it inline.
#include "native_mesh_assets.inc"
namespace material {
constexpr uint32_t cache_base = 0x9776c8;

template<bool Prepared = false> struct Tables {
    uint32_t* cache = static_cast<uint32_t*>(HostPtr(cache_base, 0x520));
    uint32_t* rs = static_cast<uint32_t*>(HostPtr(kRenderState, 166 * 4));
    uint32_t* ts = static_cast<uint32_t*>(HostPtr(kTextureState, 4 * 128));
    uint32_t& dirty = *static_cast<uint32_t*>(HostPtr(0x3d83d0, 4));
    uint32_t& Cached(uint32_t address) { return cache[(address - cache_base) / 4]; }
    void Deferred(uint32_t address, unsigned state, uint32_t value, uint32_t flags) {
        auto& old = Cached(address);
        if (old == value) return;
        old = value; rs[state] = value; dirty |= flags;
        if constexpr (Prepared) {
            native_mesh_changed |= gpu::PreparedState::RenderStates;
            if (native_mesh_coherent) g_state.rs[state] = value;
        }
    }
    void Simple(uint32_t address, unsigned state, unsigned method, uint32_t value) {
        auto& old = Cached(address);
        if (old == value) return;
        old = value; rs[state] = value;
        g_state.simple[method / 4] = value;
        native_mesh_changed |= gpu::PreparedState::SimpleMethod(method);
        RememberSimpleWrite(state, method, value);
    }
    void Complex(uint32_t address, unsigned state, uint32_t value) {
        auto& old = Cached(address);
        if (old == value) return;
        old = value; rs[state] = value; g_state.rs[state] = value;
        native_mesh_changed |= state == gpu::kRsTextureFactor ? gpu::PreparedState::InstanceValues
                                                              : gpu::PreparedState::RenderStates;
    }
    void Texture(unsigned stage, uint32_t address, unsigned state, uint32_t value, uint32_t flags) {
        auto& old = Cached(address + stage * 128);
        if (old == value) return;
        old = value; ts[stage * 32 + state] = value; dirty |= flags;
        if constexpr (Prepared) {
            native_mesh_changed |= gpu::PreparedState::TextureStage(stage);
            if (native_mesh_coherent && stage < 4) g_state.tss[stage][state] = value;
        }
    }
};

static void SetTextureFactor(uint32_t color) {
    if (R32(0x977920) == color) return;
    NativeFlush();
    Tables<true> tables;
    tables.Complex(0x977920, gpu::kRsTextureFactor, color);
}

static void BindStream(uint32_t buffer, uint32_t stride) {
    uint32_t previous = R32(0x3d93b0);
    if (previous != buffer) {
        NativeBind(previous, buffer);
        W32(0x3d93b0, buffer);
    }
    W32(0x3d93a8, stride);
    SetDrawStream(0, buffer, stride);
}

static void BindVertex(uint32_t address) {
    // Binding can release the previous resource and enter the guest allocator.
    // Acquire ordinary-RAM views only after that boundary, never across it.
    uint32_t vertex[5];
    std::memcpy(vertex, ReadPtr(R32(address + 4), sizeof vertex), sizeof vertex);
    uint32_t shader = vertex[0], buffer = vertex[2], stride = vertex[4];
    if (R32(0x9776c8) != shader) {
        W32(0x9776c8, shader); W32(kNativeDevice + 0x794, shader);
        g_state.vs_handle = shader; g_state.vs.reset();
        native_mesh_changed |= gpu::PreparedState::Vertex;
        if (shader & 1) {
            auto it = g_vs.find(shader);
            if (it != g_vs.end()) g_state.vs = it->second;
        }
    }
    BindStream(buffer, stride);
}

template<bool Prepared> void WriteFixed(Tables<Prepared>& t, const uint32_t* settings, uint32_t fog) {
    t.Deferred(0x977868, 102, settings[0], 0x1200);
    t.Deferred(0x977840, 92, fog, 0x2000);
    t.Simple(0x9777bc, 59, 0x304, settings[2]);
    t.Simple(0x9777c4, 61, 0x340, 0);
    t.Complex(0x97791c, 147, settings[4]);
    t.Complex(0x9778f4, 137, settings[5]);
    t.Simple(0x9777c8, 62, 0x344, settings[6]);
    t.Simple(0x9777cc, 63, 0x348, settings[7]);
    t.Complex(0x977910, 144, settings[8]);
    t.Simple(0x9777ec, 71, 0x368, settings[9]);
    t.Complex(0x97790c, 143, 1);
    t.Simple(0x9777d0, 64, 0x35c, settings[3]);
}

// Effects can edit either the descriptor or the title's active registers
// between two instances. Compare the contiguous groups in register order.
static bool FixedBound(const uint32_t* settings, const uint32_t* cache, uint32_t fog,
                       const uint32_t (&blend)[4], const uint32_t (&depth_stencil)[2]) {
    auto reg = [&](uint32_t address) -> const uint32_t& { return cache[(address - cache_base) / 4]; };
    return !std::memcmp(&reg(0x9777c4), blend, sizeof blend) &&
        !std::memcmp(&reg(0x97790c), depth_stencil, sizeof depth_stencil) &&
        reg(0x977868) == settings[0] && reg(0x977840) == fog && reg(0x9777bc) == settings[2] &&
        reg(0x97791c) == settings[4] && reg(0x9778f4) == settings[5] && reg(0x9777ec) == settings[9];
}

// The game compares floats numerically. Signed zero can reuse the current
// constants, while a NaN must still publish the lighting block to the device.
static bool LightingBound(const float* current, const float* wanted) {
#if defined(__aarch64__)
    auto same = vceqq_f32(vld1q_f32(current), vld1q_f32(wanted));
    for (unsigned i = 4; i < 16; i += 4)
        same = vandq_u32(same, vceqq_f32(vld1q_f32(current + i), vld1q_f32(wanted + i)));
    return vminvq_u32(same) && current[16] == wanted[16];
#else
    for (unsigned i = 0; i < 17; ++i)
        if (current[i] != wanted[i]) return false;
    return true;
#endif
}

template<bool Prepared> void FixedParameters(uint32_t address, const uint32_t* m, const uint32_t* cache) {
    __builtin_prefetch(&mesh_assets::BucketFor(address), 0, 3);
    const uint32_t* settings = m + 8;
    const uint32_t fog = settings[1] && R32(0x44b3c0);
    const uint32_t blend[] = {0, settings[6], settings[7], settings[3]}, stencil[] = {1, settings[8]};
    const bool fixed_bound = FixedBound(settings, cache, fog, blend, stencil);
    if (!fixed_bound) {
        Tables<Prepared> t;
        WriteFixed(t, settings, fog);
    }
    if (!m[8]) return;

    const auto* light = static_cast<const uint32_t*>(ReadPtr(address + 0x60, 0x50));
    const auto* current = cache + (0x977b78 - cache_base) / 4;
    const bool bound = LightingBound(reinterpret_cast<const float*>(current), reinterpret_cast<const float*>(light));
    if (bound && cache[(0x97786c - cache_base) / 4] == light[17] &&
        cache[(0x97788c - cache_base) / 4] == light[18] &&
        cache[(0x977890 - cache_base) / 4] == light[19]) return;

    Tables<Prepared> t;
    if (!bound) {
        std::memcpy(&t.Cached(0x977b78), light, 17 * 4);
        std::memcpy(HostPtr(R32(kDevicePtr) + 0xf00, 17 * 4), light, 17 * 4);
        if constexpr (Prepared) {
            if (native_mesh_coherent) std::memcpy(g_state.material.data(), light, 17 * 4);
            native_mesh_changed |= gpu::PreparedState::Material;
        }
        t.dirty |= 0x9000;
    }
    t.Deferred(0x97786c, 103, light[17], 0x3000);
    t.Deferred(0x97788c, 111, light[18], 0x1000);
    t.Deferred(0x977890, 112, light[19], 0x1000);
}

template<bool Prepared> void FixedParameters(uint32_t address) {
    const auto* m = static_cast<const uint32_t*>(ReadPtr(address, 0x60));
    const auto* cache = static_cast<const uint32_t*>(ReadPtr(cache_base, 0x520));
    FixedParameters<Prepared>(address, m, cache);
}

template<bool Prepared = false> void Fixed(uint32_t address) {
    BindVertex(address);
    FixedParameters<Prepared>(address);
}

// Colour and alpha are two groups of four consecutive registers. When the
// source is independent, update them with ARM vector selects. Every unchanged
// word keeps its own deferred/device value, even after an inline title write.
template<bool Prepared>
static void ApplyCombiner(Tables<Prepared>& t, unsigned stage, const uint32_t* wanted, [[maybe_unused]] bool independent) {
#if defined(__aarch64__)
    if (Prepared && independent) {
        auto* cache = &t.Cached(0x9779a8 + stage * 128);
        auto* deferred = t.ts + stage * 32 + 12;
        for (unsigned i = 0; i < 8; i += 4) {
            const auto target = vld1q_u32(wanted + i);
            const auto same = vceqq_u32(vld1q_u32(cache + i), target);
            vst1q_u32(cache + i, target);
            vst1q_u32(deferred + i, vbslq_u32(same, vld1q_u32(deferred + i), target));
            if (native_mesh_coherent) {
                auto* state = &g_state.tss[stage][12 + i];
                vst1q_u32(state, vbslq_u32(same, vld1q_u32(state), target));
            }
        }
        t.dirty |= 0x800;
        native_mesh_changed |= gpu::PreparedState::TextureStage(stage);
        return;
    }
#endif
    for (unsigned i = 0; i < 8; ++i)
        t.Texture(stage, 0x9779a8 + i * 4, 12 + i, wanted[i], 0x800);
}

static const uint32_t* BindTexture(unsigned stage, uint32_t address, const uint32_t* source) {
    uint32_t handle = source ? source[1] : R32(address + 4);
    uint32_t cache = 0x977968 + stage * 4;
    if (R32(cache) != handle) {
        W32(cache, handle);
        NativeBind(R32(kNativeDevice + 0xf88 + stage * 4), handle);
        W32(kNativeDevice + 0xf88 + stage * 4, handle);
        g_state.textures[stage] = handle;
        native_mesh_changed |= gpu::PreparedState::TextureBinding(stage) | gpu::PreparedState::BoundHeader(stage) | gpu::PreparedState::HeaderWrite(handle);
        source = nullptr; // A release can re-enter the title and replace or edit this page.
    }
    return source ? source : static_cast<const uint32_t*>(ReadPtr(address, 0x40));
}

template<bool Prepared> void TextureParameters(unsigned stage, uint32_t address, const uint32_t* m) {
    // Animated frames often change only the binding above. Compare the live
    // title registers before mapping the tables containing the write targets.
    constexpr uint32_t filter_base = 0x977984;
    const auto* cached = static_cast<const uint32_t*>(HostPtr(filter_base + stage * 128, 0x68));
    const uint32_t filters[] = {2, 2, 1, m[12]};
    const bool combiner_changed = !gpu::SameRecord<8 * sizeof(uint32_t)>(cached + (0x9779a8 - filter_base) / 4, m + 4);
    const bool filters_changed = !gpu::SameRecord<sizeof filters>(cached, filters);
    const bool load_matrix = m[15] && R32(0x977bc4 + stage * 4) != 0x44b3d0;
    if (!combiner_changed && !filters_changed && cached[(0x9779cc - filter_base) / 4] == m[14] &&
        cached[(0x9779e8 - filter_base) / 4] == m[15] && !load_matrix) return;
    Tables<Prepared> t;
    if (combiner_changed) {
        // A descriptor inside the title's register banks can alias an earlier
        // write. That case must read each source word in the original order.
        ApplyCombiner(t, stage, m + 4, (address & 0x7fffffffu) >= cache_base + 0x520);
    }
    if (filters_changed) {
        for (unsigned i = 0; i < 4; ++i) t.Texture(stage, 0x977984 + i * 4, 3 + i, filters[i], 1u << stage);
    }
    t.Texture(stage, 0x9779cc, 21, m[14], 0x400);
    auto& coords = t.Cached(0x9779e8 + stage * 128);
    if (coords != m[15]) {
        coords = m[15]; t.ts[stage * 32 + 28] = m[15];
        g_state.tss[stage][gpu::kTssTexCoordIndex] = m[15];
        native_mesh_changed |= gpu::PreparedState::TextureStage(stage);
    }
    unsigned transform = stage + 2;
    if (load_matrix) {
        t.Cached(0x977bbc + transform * 4) = 0x44b3d0;
        const void* value = HostPtr(0x44b3d0, 64);
        std::memcpy(HostPtr(kNativeDevice + 0xc60 + transform * 64, 64), value, 64);
        std::memcpy(g_state.transforms[transform + 14].data(), value, 64);
        native_mesh_changed |= gpu::PreparedState::TextureMatrices;
    }
}

template<bool Prepared = false> void Texture(unsigned stage, uint32_t address, const uint32_t* source = nullptr) {
    TextureParameters<Prepared>(stage, address, BindTexture(stage, address, source));
}

// Apply an ordinary one-stage surface in one renderer visit. The caller
// establishes the texture call's real guest frame before a bind can release
// its previous resource. Texture reads the live sampler after that release.
template<class BeginStage>
bool PrepareMesh(uint32_t address, uint32_t return_slot, BeginStage begin_stage) {
    BindVertex(address);
    const auto* m = static_cast<const uint32_t*>(ReadPtr(address, 0x60));
    const auto* cache = static_cast<const uint32_t*>(ReadPtr(cache_base, 0x520));
    FixedParameters<true>(address, m, cache);

    // Fixed and lighting writes are complete. Use the live layout, including
    // the extra lighting block on lit meshes, before entering the first stage.
    if (m[2] != 1 || (m[20] & 255)) return false;
    const uint32_t start = address & 0x7fffffffu;
    const uint32_t texture = address + 0x60 + (m[8] ? 0x50 : 0);
    const uint32_t bytes = texture - address + 0x40;
    const uint32_t slot = return_slot & 0x7fffffffu;
    if (((address | slot) & 3) || start < cache_base + 0x520 ||
        slot - start < bytes || slot - cache_base < 0x520) return false;
    const auto* surface = static_cast<const uint32_t*>(kernel::ReadPage(address, bytes));
    if (!surface) return false;
    const uint32_t* sampler = surface + (texture - address) / 4;
    if (sampler[15] || !begin_stage(address, return_slot, texture)) return false;
    Texture<true>(0, texture, sampler);
    return true;
}

bool Submit(uint32_t address) {
    // A material is bounded by four texture stages. Unsupported/corrupt layouts
    // stay on the existing path before any state or reference count is changed.
    unsigned stages = R32(address + 8);
    if (stages > 4) return false;
    NativeFlush();
    NativeDiagScope diag(ND_STATE);
    Fixed(address);
    uint32_t texture = address + 0x60 + (R32(address + 0x20) ? 0x50 : 0);
    for (unsigned stage = 0; stage < stages; ++stage, texture += 0x40)
        Texture(stage, texture);
    return true;
}
} // namespace material
