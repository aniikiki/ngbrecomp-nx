// Real Vulkan feedback: four aliased headers must all read the picture before
// this draw, and the next draw must take a new picture after a clear.
static void NativeEffectContract() {
    auto require = [](bool okay, unsigned detail) {
        if (!okay) ngb_stop("native effect contract failed", detail);
    };
    uint32_t scratch = NativePool(4096);
    uint32_t surface = NativeCreateSurface(8, 4, 0x12);
    gpu::State s = g_state;
    s.rt = SurfaceOf(surface); s.zs = {};
    s.viewport = {0, 0, 8, 4, 0, 1}; s.scissor_count = 0;
    s.vs.reset(); s.ps.reset(); s.vs_handle = 0x144;
    s.rs[gpu::kRsLighting] = s.rs[gpu::kRsCullMode] = s.rs[gpu::kRsZEnable] = 0;
    s.rs[gpu::kRsStencilEnable] = s.rs[gpu::kRsFogEnable] = s.rs[gpu::kRsVertexBlend] = 0;
    s.simple[gpu::kMBlendEnable >> 2] = s.simple[gpu::kMAlphaTestEnable >> 2] = 0;
    s.simple[gpu::kMColorWriteEnable >> 2] = 0x01010101;
    s.palettes.fill(0);
    for (unsigned i = 0; i < 4; ++i) {
        uint32_t alias = scratch + i * 32;
        std::memcpy(HostPtr(alias, 20), HostPtr(surface, 20), 20);
        s.textures[i] = alias;
        auto& t = s.tss[i]; t.fill(0);
        t[gpu::kTssColorOp] = i ? 7 : 2; // add the same texture four times
        t[gpu::kTssColorArg1] = 2; t[gpu::kTssColorArg2] = 1;
        t[gpu::kTssAlphaOp] = 2; t[gpu::kTssAlphaArg1] = 2;
        t[gpu::kTssResultArg] = 1;
        t[gpu::kTssAddressU] = t[gpu::kTssAddressV] = t[gpu::kTssAddressW] = 3;
        t[gpu::kTssMinFilter] = t[gpu::kTssMagFilter] = 1;
    }
    struct Vertex { float x, y, z, w; uint32_t colour; float u, v; };
    Vertex quad[] = {{0,0,.5f,1,~0u,0,0}, {8,0,.5f,1,~0u,8,0},
                     {8,4,.5f,1,~0u,8,4}, {0,4,.5f,1,~0u,0,4}};
    std::memcpy(HostPtr(scratch + 256, sizeof quad), quad, sizeof quad);
    W32(scratch + 128, 0x80000001); W32(scratch + 132, scratch + 256);
    s.streams[0] = {scratch + 128, sizeof(Vertex)};
    gpu::TextureDesc d; require(gpu::Describe(surface, d), 1);
    for (auto colours : {std::pair{0xff404040u, 0xffffffffu}, std::pair{0xff004000u, 0xff00ff00u}}) {
        g_backend->Clear(s, 0, nullptr, gpu::kClearTarget, colours.first, 1, 0);
        g_backend->Draw(s, 8, 0, 4, nullptr); // QUADLIST
        g_backend->Copy(s.rt, s.rt, 0, nullptr, nullptr);
        g_backend->Sync(d.data, gpu::TotalSize(d));
        for (unsigned y = 0; y < 4; ++y) for (unsigned x = 0; x < 8; ++x)
            require(R32(d.data + y * d.pitch + x * 4) == colours.second, 0x100 + y * 8 + x);
    }

    // The same blended material alternates between the pass-through shader
    // and a real alpha compare. Its independent texture kill must still work.
    uint32_t output = NativeCreateSurface(8, 4, 0x12);
    constexpr uint32_t transparent = 0x00336699, background = 0xff123456;
    g_backend->Clear(s, 0, nullptr, gpu::kClearTarget, transparent, 1, 0);
    s.rt = SurfaceOf(output);
    s.textures.fill(0); s.textures[0] = surface;
    s.tss[1][gpu::kTssColorOp] = 1;
    s.simple[gpu::kMBlendEnable >> 2] = 1;
    s.simple[gpu::kMSrcBlend >> 2] = 1;
    s.simple[gpu::kMDestBlend >> 2] = 0;
    s.simple[gpu::kMBlendOp >> 2] = 0x8006;
    s.simple[gpu::kMAlphaRef >> 2] = 0;
    require(gpu::Describe(output, d), 3);
    struct AlphaCase { unsigned enabled, function, kill; uint32_t expected; };
    const AlphaCase cases[] = {{0, 0x204, 0, transparent}, {1, 0x204, 0, background},
                               {1, 0x207, 0, transparent}, {0, 0x207, 4, background},
                               {0, 0x204, 0, transparent}};
    for (const auto& test : cases) {
        s.simple[gpu::kMAlphaTestEnable >> 2] = test.enabled;
        s.simple[gpu::kMAlphaFunc >> 2] = test.function;
        s.tss[0][gpu::kTssAlphaKill] = test.kill;
        g_backend->Clear(s, 0, nullptr, gpu::kClearTarget, background, 1, 0);
        g_backend->Draw(s, 8, 0, 4, nullptr);
        g_backend->Sync(d.data, gpu::TotalSize(d));
        for (unsigned y = 0; y < 4; ++y) for (unsigned x = 0; x < 8; ++x)
            require(R32(d.data + y * d.pitch + x * 4) == test.expected, 0x300 + y * 8 + x);
    }
    std::fprintf(stderr, "[ALPHA-CONTRACT-PASS] blend alpha state switches and texture-stage kill\n");

    // Load the output again before every strip so a wrongly discarded
    // attachment is observable outside the scissor and on masked channels.
    Vertex strip[] = {{-.5f,-.5f,0,1,~0u,0,0}, {7.5f,-.5f,0,1,~0u,8,0},
                      {-.5f,3.5f,0,1,~0u,0,4}, {7.5f,3.5f,0,1,~0u,8,4}};
    std::memcpy(HostPtr(scratch + 512, sizeof strip), strip, sizeof strip);
    W32(scratch + 132, scratch + 512);
    s.tss[0][gpu::kTssAlphaKill] = 0;
    struct CopyCase { unsigned weight; bool reverse, scissor, red_only, alpha_test; };
    for (CopyCase test : {CopyCase{255,false,false,false,false}, {0,true,false,false,false},
                          {0,false,false,false,false}, {255,false,true,false,false},
                          {255,false,false,true,false}, {255,false,false,false,true}}) {
        s.simple[gpu::kMSrcBlend >> 2] = test.reverse ? 0x8004 : 0x8003;
        s.simple[gpu::kMDestBlend >> 2] = test.reverse ? 0x8003 : 0x8004;
        s.simple[gpu::kMBlendColor >> 2] = test.weight << 24;
        s.simple[gpu::kMColorWriteEnable >> 2] = test.red_only ? 0x00010000 : 0x01010101;
        s.simple[gpu::kMAlphaTestEnable >> 2] = test.alpha_test;
        s.simple[gpu::kMAlphaFunc >> 2] = 0x204;
        s.scissor_count = test.scissor; s.scissors = {0,0,4,4};
        g_backend->Clear(s,0,nullptr,gpu::kClearTarget,background,1,0);
        g_backend->Sync(d.data,gpu::TotalSize(d));
        g_backend->Draw(s,6,0,4,nullptr);
        g_backend->Sync(d.data,gpu::TotalSize(d));
        for (unsigned y = 0; y < 4; ++y) for (unsigned x = 0; x < 8; ++x) {
            bool copy = (test.reverse || test.weight == 255) && !test.alpha_test && (!test.scissor || x < 4);
            uint32_t mask = test.red_only ? 0xff0000 : ~0u;
            uint32_t want = copy ? (transparent & mask) | (background & ~mask) : background;
            require(R32(d.data + y*d.pitch + 4*x) == want, 0x400 + y*8 + x);
        }
    }
    s.scissor_count = 0;
    std::fprintf(stderr, "[CROSSFADE-CONTRACT-PASS] exact endpoints, partial coverage, write mask and alpha test\n");

    // Reuse one target address at different sizes while older frames still
    // own its images. The latest colour survives; validation checks retirement.
    uint32_t changing = NativeHeader(20), data = NativeData(4096);
    W32(changing, 0x01040001); W32(changing + 4, data);
    s.textures.fill(0);
    for (unsigned i = 0; i < 8; ++i) {
        unsigned w = (i & 1) ? 16 : 8, h = (i & 1) ? 8 : 4;
        NativeTextureHeader(w, h, 1, 1, 0x12, 0, false, false, changing + 12, changing + 16);
        s.rt = SurfaceOf(changing); s.viewport = {0, 0, w, h, 0, 1};
        g_backend->Clear(s, 0, nullptr, gpu::kClearTarget, 0xff123400u + i, 1, 0);
        g_backend->Present(s.rt); g_backend->FrameWait();
    }
    require(gpu::Describe(changing, d), 2);
    g_backend->Sync(d.data, gpu::TotalSize(d));
    for (unsigned y = 0; y < d.height; ++y) for (unsigned x = 0; x < d.width; ++x)
        require(R32(d.data + y * d.pitch + x * 4) == 0xff123407u, 0x200 + y * 16 + x);
    std::fprintf(stderr, "[EFFECT-CONTRACT-PASS] feedback aliases, fresh contents, in-flight resize\n");
}

// Compare interleaved scene, UP lines and particles with the ordinary draw
// path. A visibility query forces individual draws in the reference pass.
static void NativeMixedStateContract(const gpu::State& particle, const gpu::TextureDesc& target) {
    constexpr unsigned width = 16, height = 8;
    struct ScreenVertex { float x, y, z, w; uint32_t colour; };
    const uint32_t scratch = NativePool(256), vertices = scratch + 32, report = scratch + 160;
    W32(scratch, 0x80000001); W32(scratch + 4, vertices);
    gpu::State screen{};
    screen.rt = particle.rt; screen.zs = particle.zs; screen.viewport = particle.viewport;
    screen.vs_handle = 0x44; screen.streams[0] = {scratch, sizeof(ScreenVertex)};
    screen.simple[gpu::kMColorWriteEnable / 4] = 0x01010101;
    screen.tss[0][gpu::kTssColorOp] = screen.tss[0][gpu::kTssAlphaOp] = 2;
    const uint32_t texture = particle.textures[0], original = R32(texture + 4);
    const uint32_t black = NativeData(16);
    std::array<uint32_t, width * height> reference{};
    const uint16_t indices[] = {0, 1, 2, 3};
    for (bool individual : {true, false}) {
        gpu::State live = particle;
        g_backend->Clear(live, 0, nullptr, gpu::kClearTarget | gpu::kClearZ, 0xff102030, 1, 0);
        if (individual) g_backend->VisibilityBegin();
        uint64_t revision = 0;
        for (unsigned i = 0; i < 6; ++i) {
            // The screen draw changes the view; the next particle inherits it
            // without advertising a view change on its own revision.
            const float shift = i & 1 ? .5f : -.5f;
            const float x = 1.0f + i, y = 1.0f + (i % 4);
            const ScreenVertex triangle[] = {{x,y,.5f,1,0xffa05010}, {x+6,y,.5f,1,0xffa05010},
                                             {x,y+3,.5f,1,0xffa05010}};
            live = screen;
            live.transforms[2] = particle.transforms[2]; live.transforms[3] = particle.transforms[3];
            live.transforms[2][12] = shift;
            std::memcpy(HostPtr(vertices, sizeof triangle), triangle, sizeof triangle);
            g_backend->DrawPrepared(live, 5, 0, 3, nullptr, {++revision, ~0u});
            for (unsigned n = 0; n < 3; ++n) {
                // The same texture object changes backing between otherwise
                // batchable strips. Earlier draws must see the earlier header.
                W32(texture + 4, n == 1 ? black : original);
                live = particle;
                live.transforms[2][12] = shift;
                live.transforms[256][12] = .12f * n;
                live.rs[gpu::kRsTextureFactor] = 0x70583028 + n * 0x00021303;
                live.simple[gpu::kMColorWriteEnable / 4] = 0x01010101;
                const uint32_t changed = individual ? ~0u : n == 0 ? ~gpu::PreparedState::ViewMatrices :
                    gpu::PreparedState::InstanceValues | gpu::PreparedState::HeaderWrite(texture);
                g_backend->DrawPrepared(live, 6, 0, 4, reinterpret_cast<const uint8_t*>(indices),
                                        {++revision, changed});
            }
            live = screen;
            const ScreenVertex ends[] = {{1,y,.25f,1,0xff80f040}, {14,y+1,.25f,1,0xff80f040}};
            std::memcpy(HostPtr(vertices, sizeof ends), ends, sizeof ends);
            g_backend->DrawPrepared(live, 2, 0, 2, nullptr, {++revision, ~0u});
            if (i == 2) { g_backend->Fence(); ++revision; }
        }
        if (individual) g_backend->VisibilityEnd(report);
        g_backend->Sync(target.data, gpu::TotalSize(target));
        unsigned painted = 0;
        for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
            const uint32_t pixel = R32(target.data + y * target.pitch + x * 4);
            painted += pixel != 0xff102030;
            if (individual) reference[y*width+x] = pixel;
            else if (reference[y*width+x] != pixel) ngb_stop("interleaved recorder pixels", y*width+x);
        }
        if (!painted || painted == reference.size()) ngb_stop("interleaved recorder coverage", painted);
    }
    W32(texture + 4, original);
    if (!ngb_contiguous_free(black | 0x80000000u)) ngb_stop("interleaved texture cleanup", black);
    ngb_graphics_pool_free(scratch);
    std::fprintf(stderr, "[MIXED-STATE-PASS] interleaved scene, lines and translucent particles, mutable vertices, inherited view, fence\n");
}

// Compare the recorder and Vulkan instance path with individual draws. Sparse
// indices take the assembler's non-indexed path even for an Xbox indexed strip.
extern "C" uint64_t ngb_test_instanced_draws(bool indexed);
static void NativeBillboardContract() {
    constexpr unsigned width = 16, height = 8;
    struct Vertex { float x, y, z; uint32_t colour; float u, v; };
    constexpr uint16_t far_index = 1152;
    uint32_t memory = NativePool(64);
    const Vertex quad[] = {{-.3f,-.5f,.5f,~0u,0,0}, {-.3f,.5f,.5f,~0u,0,1},
                           {.3f,-.5f,.5f,~0u,1,0}, {.3f,.5f,.5f,~0u,1,1}};
    uint32_t vb_data = NativeData((far_index + 1) * sizeof(Vertex)), vb = vb_data | 0x80000000u;
    uint32_t texture = memory + 32;
    std::memcpy(HostPtr(vb, sizeof quad), quad, sizeof quad);
    std::memcpy(HostPtr(vb + far_index * sizeof(Vertex), sizeof(Vertex)), quad + 3, sizeof(Vertex));
    W32(memory, 0x01000001); W32(memory + 4, vb_data);
    uint32_t bytes = NativeTextureHeader(4, 4, 1, 1, 0x0f, 0, false, false, texture + 12, texture + 16);
    W32(texture, 0x01040001); W32(texture + 4, NativeData(bytes));
    // A BC3 block with opaque white and black columns makes its coordinates observable.
    uint32_t block = R32(texture + 4) | 0x80000000u;
    W32(block, 0xff); W32(block + 4, 0);
    W32(block + 8, 0xffff); W32(block + 12, 0x50505050);

    gpu::State s{};
    uint32_t surface = NativeCreateSurface(width, height, 0x12);
    s.rt = SurfaceOf(surface); s.zs = SurfaceOf(NativeCreateSurface(width, height, 0x2e));
    s.viewport = {0, 0, width, height, 0, 1}; s.vs_handle = 0x142;
    s.streams[0] = {memory, sizeof(Vertex)}; s.textures[0] = texture;
    s.rs[gpu::kRsZEnable] = 1; s.simple[gpu::kMZFunc / 4] = 0x207;
    s.simple[gpu::kMBlendEnable / 4] = 1; s.simple[gpu::kMBlendOp / 4] = 0x8006;
    s.simple[gpu::kMSrcBlend / 4] = 0x302; s.simple[gpu::kMDestBlend / 4] = 1;
    for (unsigned m : {2u, 3u, 16u, 17u, 256u})
        for (unsigned axis = 0; axis < 4; ++axis) s.transforms[m][axis * 5] = 1;
    auto& tex = s.tss[0];
    tex[gpu::kTssColorOp] = tex[gpu::kTssAlphaOp] = 2; // SELECTARG1(TEXTURE)
    tex[gpu::kTssColorArg1] = tex[gpu::kTssAlphaArg1] = 2;
    tex[gpu::kTssAddressU] = tex[gpu::kTssAddressV] = 3;
    tex[gpu::kTssMinFilter] = tex[gpu::kTssMagFilter] = 1;
    tex[gpu::kTssResultArg] = 1;
    auto& tint = s.tss[1];
    tint[gpu::kTssColorOp] = tint[gpu::kTssAlphaOp] = 4; // MODULATE(TFACTOR, CURRENT)
    tint[gpu::kTssColorArg1] = tint[gpu::kTssAlphaArg1] = 3;
    tint[gpu::kTssColorArg2] = tint[gpu::kTssAlphaArg2] = 1;
    tint[gpu::kTssColorArg0] = tint[gpu::kTssAlphaArg0] = 2; // unread arguments
    tint[gpu::kTssResultArg] = 1;
    gpu::TextureDesc output;
    if (!gpu::Describe(surface, output)) ngb_stop("billboard contract target", surface);
    int layer_order = 0;
    bool clipped_spray = false;
    auto check = [&](uint16_t last, unsigned mask, bool can_batch, uint32_t background = 0, bool zero_last = false, bool long_strip = false, bool resident = false) {
        if (gpu::FixedTextureSampleMask(s) != mask) ngb_stop("billboard contract sampler mask", mask);
        std::vector<uint16_t> indices(resident ? 96 : 14);
        indices[indices.size()-3] = 1; indices[indices.size()-2] = 2; indices.back() = last;
        const unsigned count = long_strip || resident ? unsigned(indices.size()) : 4;
        auto strip = reinterpret_cast<const uint8_t*>(indices.data() + indices.size() - count);
        std::shared_ptr<const gpu::IndexSnapshot> meshes[2];
        if (resident) {
            auto other = indices; other.back() = 0;
            meshes[0] = std::make_shared<gpu::IndexSnapshot>(indices);
            meshes[1] = std::make_shared<gpu::IndexSnapshot>(std::move(other));
        }
        std::array<uint32_t, width * height> reference{};
        const uint32_t common = R32(texture), stamp = R32(texture + 8);
        for (bool batch : {false, true}) {
            uint64_t before = ngb_test_instanced_draws(last == 3);
            g_backend->Clear(s, 0, nullptr, gpu::kClearTarget | gpu::kClearZ, background, 1, 0);
            for (unsigned i = 0; i < gpu::kBillboardsPerDraw + 7; ++i) {
                // A rebind changes the guest's ownership and use stamp. The
                // same picture must still batch when its descriptor is intact.
                W32(texture, common ^ ((i & 1u) << 19));
                W32(texture + 8, stamp + i + 1);
                // Same guest address and count, different final triangle and fetch bounds.
                if (long_strip || layer_order || resident) indices.back() = (i / 4) % 2 ? 0 : last;
                s.transforms[256][12] = i % 2 ? .45f : -.45f;
                s.rs[gpu::kRsTextureFactor] = 0x2008050bu + (i % 3) * 0x04020100u;
                if (layer_order) {
                    s.transforms[256][12] = 0;
                    const bool red = (i % 2 == 0) == (layer_order > 0);
                    s.rs[gpu::kRsTextureFactor] = red ? 0x90e01420 : 0x902014e0;
                }
                if (clipped_spray) s.rs[gpu::kRsTextureFactor] = i % 2 ? 0x807038c0u : 0x80ffffffu;
                if (zero_last && i == gpu::kBillboardsPerDraw + 6) s.rs[gpu::kRsTextureFactor] &= 0xffffff;
                if (clipped_spray && i == gpu::kBillboardsPerDraw + 6) s.rs[gpu::kRsTextureFactor] = 0x00ffffff;
                s.simple[gpu::kMColorWriteEnable / 4] = i < gpu::kBillboardsPerDraw + 2 ? 0x01010101 : 0x00010000;
                if (resident && batch) g_backend->DrawSnapshot(s, 6, 0, meshes[(i / 4) % 2], {0, ~0u}, gpu::CombatEffect::None);
                else if (i % 2) g_backend->DrawPrepared(s, 6, 0, count, strip, {0, ~0u});
                else g_backend->Draw(s, 6, 0, count, strip);
                if (!batch) g_backend->Fence(); // submit individually through the same API
            }
            W32(texture + 8, stamp + gpu::kBillboardsPerDraw + 8);
            g_backend->Draw(s, 6, 0, count, strip); // state inherited from the last instance
            g_backend->Sync(output.data, gpu::TotalSize(output));
            if ((ngb_test_instanced_draws(last == 3) != before) != (batch && can_batch))
                ngb_stop("billboard contract draw path", last);
            for (unsigned y = 0; y < height; ++y) for (unsigned x = 0; x < width; ++x) {
                auto& expected = reference[y * width + x];
                uint32_t pixel = R32(output.data + y * output.pitch + x * 4);
                if (!batch) expected = pixel;
                else if (expected != pixel) ngb_stop("billboard contract pixel mismatch", last);
            }
        }
        if (std::none_of(reference.begin(), reference.end(), [background](uint32_t c) {
                return c != background && (c & 0xffffff) && (c >> 24) && (c >> 24) < 255;
            })) ngb_stop("billboard contract drew no translucent colour", last);
        W32(texture, common);
        W32(texture + 8, stamp);
        return reference;
    };
    NativeMixedStateContract(s, output);
    auto plain = check(3, 1, true);
    check(3, 1, true, 0, false, true);
    check(3, 1, true, 0, false, true, true);
    // Rigid XYZ/UV has no diffuse field. Keep the same stride and write UV
    // where this declaration actually reads it.
    s.vs_handle = 0x102;
    for (unsigned i = 0; i < 4; ++i)
        std::memcpy(HostPtr(vb + sizeof(Vertex)*i + 12, 8), &quad[i].u, 8);
    check(3, 1, true, 0, false, true, true);
    s.vs_handle = 0x142;
    std::memcpy(HostPtr(vb, sizeof quad), quad, sizeof quad);
    tint[gpu::kTssTexCoordIndex] = 0x30001;
    tint[gpu::kTssTextureTransformFlags] = 0x102;
    s.tss[2][gpu::kTssTexCoordIndex] = 0x20002;
    s.tss[3][gpu::kTssTexCoordIndex] = 0x10003;
    if (check(far_index, 1, true) != plain) ngb_stop("empty stages changed billboard pixels", 1);
    s.textures[1] = texture;
    if (check(3, 1, true) != plain) ngb_stop("unread texture changed billboard pixels", 2);
    tint[gpu::kTssAlphaKill] = 4;
    check(3, 3, false); // alpha kill alone consumes the reflected coordinates
    tint[gpu::kTssTexCoordIndex] = tint[gpu::kTssTextureTransformFlags] = 0;
    check(3, 3, true); // two sampled stages with ordinary UVs can share the draw
    tint[gpu::kTssTexCoordIndex] = 0x30001;
    tint[gpu::kTssAlphaKill] = 0;
    tint[gpu::kTssColorOp] = 14;
    check(3, 3, false); // BLENDTEXTUREALPHA implicitly samples even with no TEXTURE arguments
    tint[gpu::kTssColorOp] = 4;
    s.textures[1] = 0;
    tex[gpu::kTssTexCoordIndex] = 0x30000;
    if (check(3, 1, false) == plain) ngb_stop("sampled reflection had no visible effect", 3);
    tex[gpu::kTssTexCoordIndex] = 0;
    s.textures[0] = surface;
    check(3, 1, false, 0xa0603018); // each particle reads the previous one's rendered colour
    // This material can set a screen rectangle from a single world matrix.
    // Its last invisible strip must not suppress the preceding coloured ones.
    bytes = NativeTextureHeader(128, 128, 1, 1, 0x0f, 0, false, false, texture + 12, texture + 16);
    W32(texture + 4, NativeData(bytes));
    block = R32(texture + 4) | 0x80000000u;
    std::memset(HostPtr(block, bytes), 0, bytes);
    for (unsigned i = 0; i < bytes; i += 16) {
        W32(block + i, 255);
        W32(block + i + 8, 0xffff);
    }
    s.textures[0] = texture;
    tex[gpu::kTssColorOp] = tex[gpu::kTssAlphaOp] = 4;
    tex[gpu::kTssColorArg2] = tex[gpu::kTssAlphaArg2] = 1;
    s.simple[gpu::kMDestBlend / 4] = 0x303;
    clipped_spray = true;
    check(3, 1, false, 0xa0573b91);
    clipped_spray = false;
    s.simple[gpu::kMDestBlend / 4] = 1;
    // A BC3 strip with visible texels on both sides of a repeat seam. Compare
    // individual draws and mixed-opacity instances with the generic material.
    bytes = NativeTextureHeader(32, 16, 1, 1, 0x0f, 0, false, false, texture + 12, texture + 16);
    W32(texture + 4, NativeData(bytes));
    block = R32(texture + 4) | 0x80000000u;
    std::memset(HostPtr(block, bytes), 0, bytes);
    for (unsigned i = 0; i < 32; ++i) {
        if (i % 8 == 0 || i % 8 == 7) W32(block + i * 16, 255);
        W32(block + i * 16 + 8, 0xffff);
    }
    s.textures[0] = texture;
    tex[gpu::kTssColorOp] = tex[gpu::kTssAlphaOp] = 4;
    tex[gpu::kTssColorArg2] = tex[gpu::kTssAlphaArg2] = 1;
    tex[gpu::kTssAddressU] = tex[gpu::kTssAddressV] = 1;
    tex[gpu::kTssMinFilter] = tex[gpu::kTssMagFilter] = 2;
    tex[gpu::kTssTextureTransformFlags] = 2;
    s.transforms[16][0] = .5f;
    s.transforms[16][8] = -.25f;
    tint[gpu::kTssColorOp] = 3;
    tint[gpu::kTssColorArg2] = 1;
    // Swap MODULATE's operands to render the same material on the generic path.
    std::swap(tex[gpu::kTssColorArg1],tex[gpu::kTssColorArg2]);
    // With source-over blending, swapping two overlapping instances changes
    // the picture. Compare a single hardware draw against ordered draws.
    s.simple[gpu::kMDestBlend / 4] = 0x303;
    check(3, 1, true, 0xa0573b91, true);
    tint[gpu::kTssColorOp] = 4;
    layer_order = 1;
    auto red_first = check(3, 1, true, 0xa0573b91);
    layer_order = -1;
    if (check(3, 1, true, 0xa0573b91) == red_first) ngb_stop("source-over layer order had no visible effect", 1);
    layer_order = 0;
    tint[gpu::kTssColorOp] = 3;
    s.simple[gpu::kMDestBlend / 4] = 1;
    auto reference = check(3, 1, true, 0, true);
    std::swap(tex[gpu::kTssColorArg1],tex[gpu::kTssColorArg2]);
    if (check(3, 1, true, 0, true) != reference) ngb_stop("sparse additive repeat seam or instance fade", 1);
    std::fprintf(stderr, "[ADDITIVE-CONTRACT-PASS] filtered repeat seams and per-instance opacity\n");
    s.rs[gpu::kRsFogEnable] = 1;
    s.rs[gpu::kRsFogTableMode] = 3;
    s.rs[gpu::kRsFogColor] = 0xff3f78be;
    s.transforms[3][2] = .25f; // clip Z varies across the strip
    for (float near : {2.0f,.5f,.1f}) {
        float far = near + 1;
        std::memcpy(&s.rs[gpu::kRsFogStart], &near, sizeof(near));
        std::memcpy(&s.rs[gpu::kRsFogEnd], &far, sizeof(far));
        std::swap(tex[gpu::kTssColorArg1],tex[gpu::kTssColorArg2]);
        auto generic = check(3, 1, true, 0x281e344c, true);
        std::swap(tex[gpu::kTssColorArg1],tex[gpu::kTssColorArg2]);
        if (check(3, 1, true, 0x281e344c, true) != generic) ngb_stop("linear fog changed particle pixels", 1);
    }
    std::fprintf(stderr, "[BILLBOARD-CONTRACT-PASS] automatic batching, sampler dependencies, reflected and translucent pixels\n");
}

// A depth/stencil image must remain a usable shadow map after rendering and
// on the next frame. Check the sampled result, not only the depth readback.
static void NativeShadowContract() {
    auto require = [](bool okay, unsigned detail) {
        if (!okay) ngb_stop("native shadow contract failed", detail);
    };
    uint32_t scratch = NativePool(4096);
    uint32_t colour = NativeCreateSurface(16, 8, 0x12);
    uint32_t depth = NativeCreateSurface(16, 8, 0x2e);
    gpu::State s = g_state;
    s.rt = {}; s.zs = SurfaceOf(depth); s.viewport = {0,0,16,8,0,1}; s.scissor_count = 0;
    s.vs.reset(); s.ps.reset(); s.vs_handle = 0x20104; // XYZRHW and four texture coordinates
    s.textures.fill(0); s.palettes.fill(0);
    s.rs[gpu::kRsLighting] = s.rs[gpu::kRsCullMode] = s.rs[gpu::kRsZEnable] = 0;
    s.rs[gpu::kRsStencilEnable] = s.rs[gpu::kRsFogEnable] = s.rs[gpu::kRsVertexBlend] = 0;
    s.rs[gpu::kRsShadowFunc] = 0x206; // texel depth >= projected receiver depth
    s.simple[gpu::kMBlendEnable >> 2] = s.simple[gpu::kMAlphaTestEnable >> 2] = 0;
    s.simple[gpu::kMColorWriteEnable >> 2] = 0x01010101;
    for (auto& t : s.tss) t.fill(0);
    auto& t = s.tss[0];
    t[gpu::kTssColorOp] = t[gpu::kTssAlphaOp] = 2;
    t[gpu::kTssColorArg1] = t[gpu::kTssAlphaArg1] = 2;
    t[gpu::kTssResultArg] = 1;
    t[gpu::kTssAddressU] = t[gpu::kTssAddressV] = t[gpu::kTssAddressW] = 3;
    t[gpu::kTssMinFilter] = t[gpu::kTssMagFilter] = 1;
    struct Vertex { float x,y,z,w,u,v,r,q; };
    const float reference = 16777215.f * .5f;
    const Vertex quad[] = {{0,0,.5f,1,0,0,reference,1}, {16,0,.5f,1,16,0,reference,1},
                           {16,8,.5f,1,16,8,reference,1}, {0,8,.5f,1,0,8,reference,1}};
    std::memcpy(HostPtr(scratch + 256, sizeof quad), quad, sizeof quad);
    W32(scratch,0x80000001); W32(scratch + 4,scratch + 256);
    s.streams[0] = {scratch,sizeof(Vertex)};
    gpu::TextureDesc d; require(gpu::Describe(colour,d),1);
    for (unsigned frame = 0; frame < 3; ++frame) {
        s.rt = {}; s.zs = SurfaceOf(depth); s.textures[0] = 0;
        g_backend->Clear(s,0,nullptr,gpu::kClearZ | gpu::kClearStencil,0,1,0x53);
        uint32_t rect[] = {0,0,8,8};
        g_backend->Clear(s,1,reinterpret_cast<const uint8_t*>(rect),gpu::kClearZ,0,frame == 1 ? .75f : .25f,0);
        s.rt = SurfaceOf(colour); s.zs = {}; s.textures[0] = depth;
        g_backend->Draw(s,8,0,4,nullptr);
        g_backend->Present(s.rt); g_backend->FrameWait();
        g_backend->Sync(d.data,gpu::TotalSize(d));
        for (unsigned y = 2; y < 6; ++y) for (unsigned x : {2u,13u}) {
            uint32_t expected = x < 8 && frame != 1 ? 0 : 0xffffff;
            require((R32(d.data + y*d.pitch + x*4) & 0xffffff) == expected,0x100 + frame*128 + y*16 + x);
        }
    }
    std::fprintf(stderr,"[SHADOW-CONTRACT-PASS] depth/stencil map sampled correctly across three frames\n");
}

// The same additive quad is drawn twice against a split-depth background.
// BC3 alpha includes soft values and a repeat seam. Both paths must agree
// in every channel, including the pixels on the occluded side of the blade.
static void NativeCombatContract() {
    using namespace gpu;
    constexpr uint32_t width = 96, height = 64, background = 0x54231c17;
    const uint32_t colour = NativeCreateSurface(width,height,0x12);
    const uint32_t depth = NativeCreateSurface(width,height,0x2e);
    const uint32_t texture = NativeHeader(20);
    const uint32_t bytes = NativeTextureHeader(64,64,1,1,0x0f,0,false,false,texture+12,texture+16);
    W32(texture,0x01040001); W32(texture+4,NativeData(bytes));
    TextureDesc tex, target;
    if (!Describe(texture,tex) || !Describe(colour,target)) ngb_stop("UT fixture surface",0);
    auto* blocks = static_cast<uint8_t*>(HostPtr(tex.data,bytes));
    // One slanted stripe, feathered at both edges.
    for (unsigned by=0;by<16;++by) for (unsigned bx=0;bx<16;++bx) {
        uint8_t* b = blocks + (by*16+bx)*16;
        std::memset(b,0,16); b[0]=255; b[8]=0xff; b[9]=0xff;
        uint64_t codes=0;
        for (int y=0;y<4;++y) for(int x=0;x<4;++x) {
            int u=int(bx*4)+x, v=int(by*4)+y, d=std::abs(u-v);
            unsigned code=(u<5 || u>58 || v<5 || v>58 || d>5) ? 1 : d>=3 ? 5 : 0;
            codes |= uint64_t(code) << (3*(y*4+x));
        }
        std::memcpy(b+2,&codes,6);
    }
    State s=g_state;
    s.rt=SurfaceOf(colour); s.zs=SurfaceOf(depth); s.viewport={0,0,width,height,0,1};
    s.scissor_count=0; s.vs.reset(); s.ps.reset(); s.vs_handle=0x142;
    for (unsigned matrix : {2u,3u,256u}) {
        s.transforms[matrix].fill(0);
        for(unsigned i=0;i<4;++i) s.transforms[matrix][5*i]=1;
    }
    s.rs[kRsLighting]=s.rs[kRsCullMode]=s.rs[kRsFogEnable]=s.rs[kRsVertexBlend]=0;
    s.rs[kRsStencilEnable]=s.rs[kRsSpecularEnable]=0;
    s.rs[kRsZEnable]=1; s.rs[kRsTextureFactor]=0xb5ffffff;
    s.simple[kMZFunc/4]=0x203; s.simple[kMZWriteEnable/4]=0;
    s.simple[kMColorWriteEnable/4]=0x01010101;
    s.simple[kMBlendEnable/4]=1; s.simple[kMSrcBlend/4]=0x302;
    s.simple[kMDestBlend/4]=1; s.simple[kMBlendOp/4]=0x8006; s.simple[kMAlphaTestEnable/4]=0;
    s.palettes.fill(0); s.textures.fill(0); s.textures[0]=texture;
    for(auto& t:s.tss) {t.fill(0); t[kTssColorOp]=1;}
    auto& t=s.tss[0];
    t[kTssColorOp]=t[kTssAlphaOp]=4;
    t[kTssColorArg1]=t[kTssAlphaArg1]=2; t[kTssColorArg2]=t[kTssAlphaArg2]=t[kTssResultArg]=1;
    t[kTssAddressU]=t[kTssAddressV]=t[kTssAddressW]=1; t[kTssMinFilter]=t[kTssMagFilter]=2;
    auto& second=s.tss[1]; second[kTssColorOp]=3; second[kTssColorArg2]=1;
    second[kTssAlphaOp]=4; second[kTssAlphaArg1]=3; second[kTssAlphaArg2]=second[kTssResultArg]=1;
    struct V {float x,y,z; uint32_t colour; float u,v;};
    const V vertices[]={{-1,-1,.5f,0xb0c08070,0,-1},{1,-1,.5f,0xb0c08070,1,-1},
                        {-1,1,.5f,0xb0c08070,0,0},{1,1,.5f,0xb0c08070,1,0}};
    uint32_t vb=NativePool(256);
    W32(vb,0x80000001); W32(vb+4,vb+32);
    std::memcpy(HostPtr(vb+32,sizeof vertices),vertices,sizeof vertices);
    s.streams[0]={vb,sizeof(V)};
    std::vector<uint32_t> expected(width*height);
    unsigned visible=0;
    for (auto role : {CombatEffect::None,CombatEffect::Transparent}) {
        g_backend->Clear(s,0,nullptr,kClearTarget|kClearZ|kClearStencil,background,1,0);
        const uint32_t rect[]={0,0,width/2,height};
        g_backend->Clear(s,1,reinterpret_cast<const uint8_t*>(rect),kClearZ,0,0.25f,0);
        g_backend->Draw(s,6,0,4,nullptr,nullptr,role);
        g_backend->Flush(); g_backend->Sync(target.data,TotalSize(target));
        for (unsigned y=0;y<height;++y) for(unsigned x=0;x<width;++x) {
            uint32_t p=R32(target.data+y*target.pitch+x*4);
            auto& ref=expected[y*width+x];
            if (role==CombatEffect::None) {
                ref=p; visible+=p!=background;
                if (x<width/2 && p!=background) ngb_stop("UT depth mask",y*width+x);
            } else if (p!=ref) ngb_stop("UT additive colour/alpha mismatch",y*width+x);
        }
    }
    if (visible<20 || visible>width*height/3) ngb_stop("UT visible stripe",visible);
    std::fprintf(stderr,"[UT-CONTRACT-PASS] %u RGBA pixels, %u visible, split depth\n",width*height,visible);

    // One whole triangle has zero alpha. The adjacent triangle must keep
    // its soft gradient. The unused second sampler aliases the destination.
    V gradient[4];
    std::memcpy(gradient,vertices,sizeof gradient);
    for (unsigned i=0;i<3;++i) gradient[i].colour &= 0xffffff;
    uint32_t grad_vb = NativePool(256);
    W32(grad_vb,0x80000001); W32(grad_vb+4,grad_vb+32);
    std::memcpy(HostPtr(grad_vb+32,sizeof gradient),gradient,sizeof gradient);
    s.streams[0]={grad_vb,sizeof(V)};
    s.textures[1]=colour;
    const uint32_t report = NativePool(32);
    for (uint32_t dst : {1u,0x303u}) for (int threshold : {-1,0,65}) {
        s.simple[kMDestBlend/4]=dst;
        s.simple[kMAlphaTestEnable/4]=threshold >= 0;
        s.simple[kMAlphaFunc/4]=0x204;
        s.simple[kMAlphaRef/4]=threshold < 0 ? 0 : uint32_t(threshold);
        unsigned painted=0;
        for (bool reference : {true,false}) {
            g_backend->Clear(s,0,nullptr,kClearTarget|kClearZ|kClearStencil,background,1,0);
            if (reference) g_backend->VisibilityBegin();
            g_backend->Draw(s,6,0,4,nullptr);
            if (reference) g_backend->VisibilityEnd(report);
            g_backend->Flush(); g_backend->Sync(target.data,TotalSize(target));
            for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x) {
                unsigned i=y*width+x;
                uint32_t p=R32(target.data+y*target.pitch+x*4);
                if (reference) { expected[i]=p; painted+=p!=background; }
                else if (p!=expected[i]) ngb_stop("source-alpha blend RGBA mismatch",i);
            }
        }
        if (!painted || painted==width*height) ngb_stop("source-alpha gradient missing",painted);
    }
    std::fprintf(stderr,"[ALPHA-CULL-CONTRACT-PASS] both blends, threshold off / 0 / 65, gradient and feedback alias\n");
}

struct NativePresentProbe {
    std::mutex mutex;
    std::condition_variable changed;
    bool consumed = false, allow = false, returned = false, rescued = false;
};
class NativePresentBackend final : public gpu::Backend {
    NativePresentProbe& probe;
public:
    explicit NativePresentBackend(NativePresentProbe& p): probe(p) {}
    bool Init(uint32_t, uint32_t) override { return true; }
    void Clear(const gpu::State&,uint32_t,const uint8_t*,uint32_t,uint32_t,float,uint32_t) override {}
    void Draw(const gpu::State&,uint32_t,uint32_t,uint32_t,const uint8_t*,const gpu::IndexBounds*,gpu::CombatEffect) override {}
    void Copy(const gpu::Surface&,const gpu::Surface&,uint32_t,const uint8_t*,const uint8_t*) override {}
    void Sync(uint32_t,uint32_t) override {}
    void SyncLate(uint32_t) override {}
    void Flush() override {}
    void SetGamma(const uint8_t*) override {}
    void Present(const gpu::Surface& s) override { Present(s, nullptr, nullptr); }
    void Present(const gpu::Surface&, void (*consumed)(void*), void* context) override {
        if (consumed) consumed(context);
        std::unique_lock lock(probe.mutex);
        probe.consumed = true; probe.changed.notify_all();
        probe.changed.wait(lock, [&] { return probe.allow; });
    }
};

static void NativePresentContract() {
    auto require = [](bool okay, unsigned detail) {
        if (!okay) ngb_stop("native present contract failed", detail);
    };
    NativePresentProbe p;
    g_backend = gpu::CreateThreadedBackend(std::make_unique<NativePresentBackend>(p));
    require(g_backend->Init(8, 4), 1);
    g_backend->Present({});
    {
        std::unique_lock lock(p.mutex);
        require(p.changed.wait_for(lock, std::chrono::seconds(2), [&] { return p.consumed; }), 2);
    }
    g_backend->Present({}); // FrameWait now names the first, deliberately stalled present.
    uint32_t fence = g_backend->Fence();
    std::thread rescue([&] {
        std::unique_lock lock(p.mutex);
        if (!p.changed.wait_for(lock, std::chrono::seconds(2), [&] { return p.returned; })) p.rescued = true;
        p.allow = true; p.changed.notify_all();
    });
    g_backend->FrameWait();
    bool fence_pending = g_backend->FencePending(fence);
    {
        std::lock_guard lock(p.mutex);
        p.returned = true; p.changed.notify_all();
    }
    rescue.join();
    g_backend->WaitFence(fence);
    require(!p.rescued && fence_pending && !g_backend->FencePending(fence), 3);
    g_backend.reset();
    std::fprintf(stderr, "[PRESENT-CONTRACT-PASS] frame input consumed before presentation; fences still wait\n");
}
