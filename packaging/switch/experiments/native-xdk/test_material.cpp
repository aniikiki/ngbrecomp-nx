#include <array>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <unordered_map>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif
#include "gpu/backend.h"

static std::vector<uint8_t> memory(64 * 1024 * 1024);
constexpr uint32_t moving_material = 0x1200000;
alignas(16) static std::array<uint8_t, 4096> replacement_page;
static uint32_t remap_on_bind;
static bool remapped;
void* HostPtr(uint32_t a, size_t n = 4) {
    if (remapped && a - moving_material < replacement_page.size() &&
        n <= replacement_page.size() - (a - moving_material)) return replacement_page.data() + (a - moving_material);
    if (uint64_t(a) + n > memory.size()) std::abort();
    return memory.data() + a;
}
const void* ReadPtr(uint32_t a, size_t n) { return HostPtr(a, n); }
namespace kernel {
const void* ReadPage(uint32_t a, size_t n) {
    return n <= 4096 - (a & 4095) && uint64_t(a) + n <= memory.size() ? ReadPtr(a, n) : nullptr;
}
}
#define MEM32(a) (*static_cast<uint32_t*>(HostPtr(uint32_t(a))))
#define MEM8(a) (*static_cast<uint8_t*>(HostPtr(uint32_t(a), 1)))
#define MEMF(a) (*static_cast<float*>(HostPtr(uint32_t(a))))
uint32_t R32(uint32_t a) { return MEM32(a); }
void W32(uint32_t a, uint32_t v) { MEM32(a) = v; }
constexpr uint32_t kRenderState = 0x3d83d8, kTextureState = 0x3d5d10;
constexpr uint32_t kDevicePtr = 0x3d83c8, kNativeDevice = 0x2000000;
gpu::State g_state;
bool native_mesh_coherent;
uint32_t native_mesh_changed;
using Groups = gpu::PreparedState;
std::unordered_map<uint32_t, std::shared_ptr<gpu::VertexShader>> g_vs;
std::vector<std::array<uint32_t, 2>> bindings;
static uint32_t bind_mutation, bind_xor = 1;
void NativeBind(uint32_t old, uint32_t next) {
    if (old != next) {
        bindings.push_back({old, next});
        if (remap_on_bind && next == remap_on_bind) remapped = true;
        if (bind_mutation) W32(bind_mutation, R32(bind_mutation) ^ bind_xor);
        native_mesh_changed |= Groups::HeaderWrite(old) | Groups::HeaderWrite(next);
    }
}
void SetDrawStream(unsigned stream, uint32_t buffer, uint32_t stride) {
    auto& slot = g_state.streams[stream];
    if (slot.vb != buffer) native_mesh_changed |= Groups::BoundHeader(stream) | Groups::HeaderWrite(buffer);
    if (slot.vb != buffer || slot.stride != stride) native_mesh_changed |= Groups::StreamBinding(stream);
    slot = {buffer, stride};
}
void NativeFlush() {}
enum { ND_STATE };
struct NativeDiagScope { explicit NativeDiagScope(unsigned) {} };
// Cache coherence with independent guest and renderer writes is exercised in test_simple.cpp.
void RememberSimpleWrite(unsigned, unsigned, uint32_t) {}
#include "native_material.inc"

uint32_t eax, ecx, edx, ebx, esp, esi, edi, g_ebp, g_seh_ebp, g_df;
union Xmm { float f[4]; } xmm0;
Xmm XMM_SCALAR(float f) { return {{f,0,0,0}}; }
#define RECOMP_ENTRY(a) ((void)0)
#define RECOMP_ABI_CALL(a,f) f()
#define PUSH32(s,v) do { (s) -= 4; MEM32(s) = (v); } while (0)
#define POP32(s,v) do { (v) = MEM32(s); (s) += 4; } while (0)
#define CMP_EQ(a,b) ((a)==(b))
#define CMP_NE(a,b) ((a)!=(b))
#define CMP_L(a,b) ((a)<(b))
#define HI8(a) (((a)>>8)&255)
#define LO8(a) ((a)&255)
#define RECOMP_PARITY8(a) (!__builtin_parity(unsigned(uint8_t(a))))
void ngb_guest_block_poll() {}
void* ngb_guest_pointer(uint32_t a, size_t n) { return HostPtr(a,n); }
void* ngb_ram_span(uint32_t a, size_t n) { return HostPtr(a,n); }
void sub_0030D630();
void sub_003C9030() {
    uint32_t shader = MEM32(esp+4); W32(kNativeDevice+0x794, shader);
    g_state.vs_handle = shader; g_state.vs.reset();
    if (shader&1) { auto it = g_vs.find(shader); if (it!=g_vs.end()) g_state.vs=it->second; }
    esp+=8;
}
void sub_003C8710() {
    uint32_t stride=MEM32(esp+4);
    NativeBind(MEM32(0x3d93b0),ebx); MEM32(0x3d93b0)=ebx; MEM32(0x3d93a8)=stride;
    g_state.streams[0]={ebx,stride}; esp+=8;
}
void Complex(unsigned state) {
    uint32_t v=MEM32(esp+4); MEM32(kRenderState+state*4)=v; g_state.rs[state]=v; esp+=8;
}
void sub_003C5340() { Complex(147); }
void sub_003C5BE0() { Complex(137); }
void sub_003C5500() { Complex(144); }
void sub_003C5460() { Complex(143); }
void sub_003C5C60() {
    g_state.simple[(ecx&0x1ffc)/4]=edx;
    switch(ecx&0x1ffc) {
    case 0x304: MEM32(0x3d84c4)=edx; break;
    case 0x340: MEM32(0x3d84cc)=edx; break;
    case 0x344: MEM32(0x3d84d0)=edx; break;
    case 0x348: MEM32(0x3d84d4)=edx; break;
    case 0x34c: MEM32(0x3d8504)=edx; break;
    case 0x368: MEM32(0x3d84f4)=edx; break;
    case 0x35c: MEM32(0x3d84d8)=edx; break;
    default: std::abort();
    }
    esp+=4;
}
void sub_003C79A0() {
    uint32_t handle=MEM32(esp+4), slot=kNativeDevice+0xf88+eax*4;
    NativeBind(MEM32(slot),handle); MEM32(slot)=handle; g_state.textures[eax]=handle; esp+=8;
}
void sub_003C5C90() {
    uint32_t value=MEM32(esp+4); MEM32(kTextureState+esi*128+28*4)=value;
    g_state.tss[esi][gpu::kTssTexCoordIndex]=value; esp+=8;
}
void sub_003C7160() {
    std::memcpy(HostPtr(kNativeDevice+0xc60+eax*64,64),HostPtr(edx,64),64);
    std::memcpy(g_state.transforms[eax+14].data(),HostPtr(edx,64),64); esp+=4;
}
#include "reference.inc"

struct Range { uint32_t start, size; };
const Range ranges[]={{0x977000,4096},{0x3d5000,0x5000},{kNativeDevice,0x2000},
                      {0x44b000,4096},{0x1200000,0x2000},{0xc05000,4096},{0xc0e000,4096}};
struct Snapshot {
    std::vector<uint8_t> bytes;
    gpu::State state;
    Snapshot() : state(g_state) {
        for(auto r:ranges) {
            const auto* data=static_cast<uint8_t*>(HostPtr(r.start,r.size));
            bytes.insert(bytes.end(),data,data+r.size);
        }
    }
    void Restore() const {
        size_t n=0;
        for(auto r:ranges) { std::memcpy(HostPtr(r.start,r.size),bytes.data()+n,r.size); n+=r.size; }
        g_state=state; bindings.clear();
    }
};
void Reference(uint32_t address) {
    esp=0x3000000; esi=address; PUSH32(esp,0); sub_0030B7E0();
    uint32_t count=MEM32(address+8);
    edi=address+0x60+(MEM32(address+0x20)?0x50:0);
    for(unsigned stage=0;stage<count;++stage,edi+=0x40) {
        eax=stage; PUSH32(esp,0); sub_0030BA30();
    }
    if(esp!=0x3000000) std::abort();
}
// The title can write each of the three banks separately. A change in one
// colour/alpha word must preserve the other seven words in every bank.
static void TestCombiner() {
    material::Tables<true> tables;
    for (bool coherent : {false, true}) for (unsigned mask = 1; mask < 256; ++mask) {
        unsigned stage = mask % 4;
        auto* cache = &tables.Cached(0x9779a8 + stage * 128);
        auto* deferred = tables.ts + stage * 32 + 12;
        auto* state = &g_state.tss[stage][12];
        uint32_t wanted[8];
        for (unsigned i = 0; i < 8; ++i) {
            cache[i] = 10 + i;
            deferred[i] = 20 + i;
            state[i] = 30 + i;
            wanted[i] = (mask & (1u << i)) ? 40 + i : cache[i];
        }
        tables.dirty = 4;
        native_mesh_changed = 0;
        native_mesh_coherent = coherent;
        material::ApplyCombiner(tables, stage, wanted, true);
        for (unsigned i = 0; i < 8; ++i) {
            bool changed = (mask & (1u << i)) != 0;
            if (cache[i] != wanted[i] || deferred[i] != (changed ? wanted[i] : 20+i) ||
                state[i] != (coherent && changed ? wanted[i] : 30+i)) std::abort();
        }
        if (tables.dirty != 0x804 || native_mesh_changed != Groups::TextureStage(stage)) std::abort();
    }
    native_mesh_coherent = false;
}

// Compare a warm material with the ordinary prepared path after an inline
// edit. Both the game and a binding's release callback can edit the same RAM.
static void TestPreparedMaterial() {
    constexpr uint32_t base = 0x1200000, vertex = base + 0x1800, top = 0x3000000;
    constexpr uint32_t cached[] = {0x9777bc, 0x9777c4, 0x9777c8, 0x9777cc, 0x9777d0,
        0x9777ec, 0x977840, 0x977868, 0x9778f4, 0x97790c, 0x977910, 0x97791c,
        0x977968, 0x977984, 0x977988, 0x97798c, 0x977990, 0x9779a8, 0x9779ac,
        0x9779b0, 0x9779b4, 0x9779b8, 0x9779bc, 0x9779c0, 0x9779c4, 0x9779cc, 0x9779e8};
    auto texture = [](uint32_t a, unsigned first = 0) {
        uint32_t t = a + 0x60 + (R32(a + 0x20) ? 0x50 : 0) + first * 0x40;
        for (unsigned i = first; i < R32(a + 8); ++i, t += 0x40) material::Texture<true>(i, t);
    };
    for (bool lit : {false, true}) for (unsigned test = 0; test < 68; ++test) {
        for (auto r : ranges) std::memset(HostPtr(r.start, r.size), 0, r.size);
        g_state = {}; bindings.clear(); native_mesh_coherent = true; bind_mutation = 0; bind_xor = 1;
        uint32_t a = test == 57 ? base + 0xfa0 : test == 62 ? 0x977400 : base, slot = top;
        W32(kDevicePtr, kNativeDevice); W32(a + 4, vertex); W32(a + 8, 1);
        W32(vertex, 0x142); W32(vertex + 8, base + 0x1c00); W32(vertex + 16, 24);
        W32(a + 0x20, lit);
        const uint32_t stage = a + (lit ? 0xb0 : 0x60);
        if (lit) {
            for (unsigned i = 0; i < 17; ++i) MEMF(a + 0x60 + 4*i) = float(i) / 8;
            W32(a + 0xa4, 1); W32(a + 0xa8, 2); W32(a + 0xac, 3);
        }
        W32(stage + 4, base + 0x1d00);
        for (unsigned w = 9; w <= 17; ++w) W32(a + 4*w, 0x100 + w);
        for (unsigned w = 4; w <= 14; ++w) W32(stage + 4*w, 0x200 + w);
        if (a >= base) mesh_assets::Register(a, base + 0x4000);
        W32(0x44b3c0, 1);
        if (test == 0) {
            // Two instances can refer to one registered mesh while an effect
            // edits its blend source. Check the register the draw actually uses.
            const uint32_t original = R32(a + 56);
            for (uint32_t src : {0x302u, 1u, original}) {
                W32(a + 56, src);
                material::FixedParameters<true>(a);
                if (R32(0x9777c8) != src || R32(kRenderState + 62 * 4) != src ||
                    g_state.simple[0x344 / 4] != src) std::abort();
            }
        }
        material::Fixed<true>(a); texture(a);
        material::PrepareMesh(a, slot, [](uint32_t,uint32_t,uint32_t){ return true; });
        if (test >= 1 && test <= 10) W32(a + 4*(test + 7), R32(a + 4*(test + 7)) ^ 1);
        if (test >= 11 && test <= 22) {
            uint32_t field = stage + 4*(test - 7);
            W32(field, R32(field) ^ 1);
        }
        if (test >= 23 && test < 23 + std::size(cached)) {
            uint32_t field = cached[test - 23];
            W32(field, R32(field) ^ 1);
        }
        switch (test) {
        case 50: W32(0x44b3c0, 0); break;
        case 51: W32(stage + 4, base + 0x1e00); break;
        case 52: W32(vertex + 8, base + 0x1f00); bind_mutation = stage + 0x10; break;
        case 53: W32(a + 0x50, 1); break;
        case 54: W32(a + 8, 2); break;
        case 55: slot = a + 0x70; break;
        case 56: slot = material::cache_base; break;
        case 58: W32(a + 8, 0); break;
        case 59: W32(vertex + 16, 32); break;
        case 60: slot = a + 0x60 + 1; break;
        case 61: W32(vertex, 0x144); break;
        case 62: W32(a + 0x38, 1); break;
        case 63: slot = (a + 0x70) | 0x80000000u; break;
        case 64: W32(stage + 4, base + 0x1e00); bind_mutation = stage + 0x10; break;
        case 65: W32(stage + 4, base + 0x1e00); bind_mutation = a + 8; break;
        case 66: W32(stage + 4, base + 0x1e00); bind_mutation = a + 8; bind_xor = 3; break;
        case 67: W32(stage + 4, base + 0x1e00); break;
        }
        Snapshot before; bindings.clear(); native_mesh_changed = 0;
        material::Fixed<true>(a); texture(a);
        Snapshot expected; auto ordered = bindings; uint32_t changed = native_mesh_changed;
        before.Restore(); native_mesh_changed = 0;
        bool ready = material::PrepareMesh(a, slot, [test](uint32_t,uint32_t,uint32_t){ return test != 67; });
        texture(a, ready ? 1 : 0);
        Snapshot actual;
        bool must_fall_back = (test >= 53 && test <= 58) || test == 60 || test == 62 || test == 63 || test == 67;
        if (actual.bytes != expected.bytes || std::memcmp(&actual.state, &expected.state, sizeof(gpu::State)) ||
            ordered != bindings || changed != native_mesh_changed ||
            (must_fall_back && ready) || ((test == 0 || test == 61 || (test >= 64 && test <= 66)) && !ready)) {
            std::fprintf(stderr, "prepared material case %u lit %d failed, stage ready %d\n", test, lit, ready);
            std::abort();
        }
    }
    native_mesh_coherent = false; bind_mutation = 0; bind_xor = 1;
}
// A binding can release an allocation and map different backing memory at
// the same guest address before the title reads the sampler.
static void TestRemappedSampler() {
    constexpr uint32_t a = moving_material, vertex = a + 0x1800, handle = a + 0x1d00;
    for (bool lit : {false, true}) {
        for (auto r : ranges) std::memset(HostPtr(r.start, r.size), 0, r.size);
        g_state = {};
        W32(kDevicePtr, kNativeDevice); W32(a + 4, vertex); W32(a + 8, 1); W32(a + 0x20, lit);
        uint32_t texture = a + (lit ? 0xb0 : 0x60);
        W32(texture + 4, handle); W32(texture + 16, 3);
        std::memcpy(replacement_page.data(), HostPtr(a, 4096), 4096);
        const uint32_t live_op = 4;
        std::memcpy(replacement_page.data() + (texture - a) + 16, &live_op, 4);
        remap_on_bind = handle;
        bool ready = material::PrepareMesh(a, 0x3000000, [](uint32_t,uint32_t,uint32_t){ return true; });
        if (!ready || !remapped || R32(0x9779a8) != live_op || g_state.textures[0] != handle) std::abort();
        remap_on_bind = 0; remapped = false;
    }
}

// Start with live constants and dirty bits that differ from the title cache.
// Equal numeric values must preserve those bytes, including the sign of zero.
static void TestLightingReuse() {
    constexpr uint32_t a = 0x1200000, light = a + 0x60, prev = 0x977b78;
    for (unsigned word = 0; word < 20; ++word) for (unsigned change = 0; change < 4; ++change) {
        for (auto r : ranges) std::memset(HostPtr(r.start, r.size), 0, r.size);
        g_state = {}; W32(kDevicePtr, kNativeDevice); W32(a + 4, a + 0x1000); W32(a + 0x20, 1);
        Reference(a);
        W32(0x3d83d0, 0);
        std::memset(HostPtr(kNativeDevice + 0xf00, 68), 0x5a, 68);
        const uint32_t values[] = {0, 0x80000000u, 0x7fc00012u, 0x3f800000u};
        W32(light + 4 * word, values[change]);
        // A cached NaN with the same payload is still unequal to itself.
        if (word < 17 && change == 2) W32(prev + 4 * word, values[change]);
        Snapshot before;
        Reference(a);
        Snapshot expected;
        before.Restore();
        material::Fixed(a);
        Snapshot actual;
        if (actual.bytes != expected.bytes) std::abort();
    }
}

int main() {
    TestCombiner();
    TestPreparedMaterial();
    TestLightingReuse();
    TestRemappedSampler();
    std::mt19937 random(0x30bca0);
    constexpr uint32_t address=0x1200000, vertex=0x1201000;
    for(unsigned test=0;test<20000;++test) {
        for(auto r:ranges) for(unsigned i=0;i<r.size;i+=4) MEM32(r.start+i)=random();
        MEM32(kDevicePtr)=kNativeDevice; MEM32(address+4)=vertex;
        MEM32(address+8)=test%5; MEM32(address+0x20)=(test/5)%2;
        MEM32(0x44b3c0)=test%3; MEM32(vertex)=(test%3)*2;
        // Include +/-zero, infinities and NaNs, plus the ordinary changed case.
        const uint32_t floats[]={0,0x80000000,0x3f800000,0x7f800000,0xff800000,0x7fc00001};
        for(unsigned i=0;i<17;++i) {
            MEM32(address+0x60+i*4)=floats[random()%6];
            MEM32(0x977b78+i*4)=test%3?MEM32(address+0x60+i*4):floats[random()%6];
        }
        // Alternating fresh and repeated material application exercises cache hits.
        if(test&1) {
            Reference(address);
            // Effects also change material words and the title cache in place.
            unsigned change = (test / 2) % 9;
            switch (change) {
            case 1: MEM32(address + 14 * 4) ^= 1; break;
            case 2: MEM32(0x97790c) ^= 1; break;
            case 3: MEM32(0x44b3c0) ^= 3; break;
            case 4: case 5: case 6: case 7: case 8:
                if (MEM32(address + 8)) {
                    unsigned stage = (test / 18) % MEM32(address + 8);
                    uint32_t texture = address + 0x60 + (MEM32(address + 0x20) ? 0x50 : 0) + stage * 0x40;
                    const uint32_t words[] = {texture + 11 * 4, texture + 12 * 4, 0x9779cc + stage * 128,
                                              texture + 15 * 4, 0x977bc4 + stage * 4};
                    MEM32(words[change - 4]) ^= change == 7 ? 0x10000 : 1;
                }
                break;
            }
        }
        Snapshot before; bindings.clear(); Reference(address);
        Snapshot expected; auto expected_bindings=bindings;
        before.Restore();
        if(!material::Submit(address)) std::abort();
        Snapshot actual;
        if(actual.bytes!=expected.bytes || bindings!=expected_bindings ||
           std::memcmp(&actual.state,&expected.state,sizeof(gpu::State))) {
            for(size_t i=0;i<actual.bytes.size();++i) if(actual.bytes[i]!=expected.bytes[i]) {
                size_t n=i; uint32_t a=0; for(auto r:ranges) { if(n<r.size) {a=r.start+n;break;} n-=r.size; }
                std::fprintf(stderr,"case %u: memory %08x actual=%02x expected=%02x\n",test,a,actual.bytes[i],expected.bytes[i]);break;
            }
            std::fprintf(stderr,"FAIL case %u state=%d bindings=%d\n",test,
                std::memcmp(&actual.state,&expected.state,sizeof(gpu::State)),bindings!=expected_bindings);
            return 1;
        }
    }
    MEM32(address+8)=5; Snapshot before;
    if(material::Submit(address) || Snapshot().bytes!=before.bytes) std::abort();
    std::puts("PASS: 20000 generated-reference material comparisons; invalid count leaves state untouched");
    return 0;
}
