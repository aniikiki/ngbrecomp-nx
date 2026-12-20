// Compare the producer with the generated functions using the same mutable
// tree. Record the actual stack at the draw and the complete post-call state.
#define MEM16(a) (*static_cast<uint16_t*>(HostPtr(a, 2)))
#define SMEM16(a) int16_t(MEM16(a))
#define ZX16(a) uint32_t(uint16_t(a))
#define ICALL_TRACE_SIZE 16
static uint32_t g_icall_trace[ICALL_TRACE_SIZE], g_icall_trace_idx, g_icall_count;
#define RECOMP_ICALL_IS_CODE(t) ((t) != 0)
#define RECOMP_ICALL_OBSERVE_SITE(s,t) ((void)0)
#define RECOMP_ICALL_OBSERVE(t,r) ((void)0)
static std::vector<uint32_t> ordered_trace;
static constexpr uint32_t tree = 0x1201800, args = 0x1201100, top = 0x3001000;
static unsigned line_hits;
static void ngb_stop(const char*, uint32_t) { std::abort(); }
static void capture_ordered(uint32_t event) {
    ordered_trace.insert(ordered_trace.end(), {event, eax, ecx, edx, ebx, esi, edi, esp});
    for (unsigned a = esp; a <= top + 4; a += 4) ordered_trace.push_back(MEM32(a));
    for (float f : xmm0.f) {
        uint32_t bits; std::memcpy(&bits, &f, 4); ordered_trace.push_back(bits);
    }
}
void sub_00308D50(); void sub_00318410(); void sub_001CB260(); void sub_001CB510();
void sub_00308130() {
    if (model_depth) std::abort();
    capture_ordered(0x308130);
    MEM32(0x977940) ^= MEM32(esp + 4);
    ecx = edx = eax = 0x1234;
    esp += 4;
}
void sub_0030B020() {
    if (model_depth) std::abort();
    capture_ordered(0x30b020);
    MEM32(esi + 0x24) = 0x3f000000;
    esp += 4;
}
void sub_003C98C0() { capture_ordered(0x3c98c0); esp += 20; }
void ngb_d3d_prepared_line(uint32_t regs[8]) {
    ++line_hits;
    if (!model_depth || regs[0]!=eax || regs[1]!=ecx || regs[2]!=edx || regs[3]!=ebx ||
        regs[4]!=esp || regs[5]!=g_ebp || regs[6]!=esi || regs[7]!=edi) std::abort();
    sub_003C98C0(); regs[4]=esp;
}
void sub_003C56A0() { capture_ordered(0x3c56a0); Complex(150); }
void sub_003C5B10() { Complex(139); }
// The fixtures never exhaust the inline FIFO.
void sub_003CAB80() { std::abort(); } void sub_003C67B0() { std::abort(); }
void sub_003C8F10() { std::abort(); } void sub_003C6300() { std::abort(); }
void sub_003C6100() { std::abort(); }
static void ordered_icall(uint32_t t, uint32_t before, uint32_t) {
    g_icall_trace[g_icall_trace_idx++ % ICALL_TRACE_SIZE]=t; ++g_icall_count;
    if (t==0x318410) sub_00318410();
    else if (t==0x1cb260) sub_001CB260();
    else if (t==0x1cb510) sub_001CB510();
    else if (!t) { esp=before; eax=0; }
    else {
        if (model_depth) std::abort();
        capture_ordered(t);
        MEM32(tree+16)=tree+80; // The pending sibling must be read after this callback.
        MEM32(0x977944)=MEM32(args+4);
        esp+=4;
    }
}
#undef RECOMP_ICALL_SAFE_AT
#define RECOMP_ICALL_SAFE_AT(t,b,s) ordered_icall(t,b,s)
#undef RECOMP_ENTRY
#define RECOMP_ENTRY(va) (++ngb_guest_polls)
#define ngb_guest_block_poll() (++ngb_guest_polls)
#define CMP_GE(a,b) ((a)>=(b))
static void sorted_mesh_call() {
    if (!ngb_native_mesh_enabled || !ngb_direct_mesh()) sub_0030BCA0();
}
#include "reference_render_list.inc"
#undef CMP_GE
#undef ngb_guest_block_poll
static int ordered_hook(int fn) {
    if (fn == D3DF_D3DDevice_SetRenderState_LineWidth) sub_003C56A0();
    else if (fn == D3DF_D3DDevice_SetTexture) sub_003C79A0();
    else if (fn == D3DF_D3DDevice_SetVertexShader) sub_003C9030();
    else std::abort();
    return 1;
}
#define d3d_hook ordered_hook
#define NGB_NATIVE_XDK
#include "../../runtime/direct/native_render_list.inc"
#undef NGB_NATIVE_XDK
#undef d3d_hook
#undef RECOMP_ENTRY
#define RECOMP_ENTRY(va) ((void)0)

static bool accept_scene_instances;
static std::vector<unsigned> previous_stages;
extern "C" int ngb_scene_draw_instance(uint32_t, unsigned, int enter, NgbSceneMaterial* material) {
    if (!accept_scene_instances) return 0;
    if (enter) ngb_d3d_model_scope(1);
    previous_stages.push_back(material->stages);
    material->stages = 1;
    return 1;
}

static void test_list_material_boundary() {
    std::memset(HostPtr(tree, 100), 0, 100);
    for (unsigned i = 0; i < 5; ++i) {
        uint32_t node = tree + 20 * i;
        MEM32(node) = args; MEM32(node + 4) = i == 2 ? 0x123456 : 0x1cb260;
        if (i < 4) MEM32(node + 16) = node + 20;
    }
    MEM32(args + 20) = 0; MEMF(args + 16) = 1;
    MEM32(0xd21e48) = 1; ngb_pending_dpcs = 0; g_df = 0;
    accept_scene_instances = true;
    esp = top; MEM32(esp + 4) = tree;
    if (!ngb_direct_render_list() || model_depth || esp != top + 4 ||
        previous_stages != std::vector<unsigned>{NGB_SCENE_NO_MATERIAL, 1, NGB_SCENE_NO_MATERIAL, 1})
        std::abort();
    accept_scene_instances = false;
}

static void test_render_list() {
    for (unsigned test=0; test<512; ++test) {
        std::vector<uint32_t> expected;
        for (bool native : {false,true}) {
            for (auto r:ranges) std::memset(HostPtr(r.start,r.size),0,r.size);
            std::memset(HostPtr(top-384,392),0,392);
            MEM32(kDevicePtr)=kNativeDevice; MEMF(0x4148c8)=1;
            MEM32(0x9776c8)=0x42; MEM32(0x9778fc)=0x1b02;
            MEM32(0x977bd4)=MEM32(0x977bd8)=MEM32(0x977bdc)=0x950140;
            MEM32(0x9779a8)=MEM32(0x9779b8)=2;
            MEM32(0x977a28)=MEM32(0x977a38)=1;
            MEM32(0x97790c)=test&1; MEMF(0x977944)=test&2?1.5f:1.f;
            for (unsigned i=0;i<5;++i) {
                uint32_t node=tree+20*i, arg=args+64*i;
                MEM32(node)=arg; MEM32(node+4)=0x318410;
                MEM32(arg)=0x1240000+i*64; MEMF(arg+4)=test&32?2.5f:MEMF(0x977944);
                MEM32(arg+8)=test&1; MEM16(arg+14)=1+(test%9); MEM16(arg+18)=test%3;
                MEM16(arg+12)=(test>>6)%3; MEM16(arg+16)=MEM16(arg+14)*(test%4);
            }
            MEM32(tree+12)=tree+20; MEM32(tree+16)=tree+60;
            MEM32(tree+20+16)=tree+40;
            MEM32(tree+4)=0x123456;
            if (test&4) { MEM32(tree+40+4)=0x1cb260; MEM32(args+128)=0x950140;
                MEM32(args+128+8)=0x1201400; MEM32(args+128+16)=0x3f800000; }
            if (test&8) { MEM32(tree+80+4)=0; }
            if (test&16) {
                uint32_t arg = args + 128;
                MEM32(tree+40+4) = 0x1cb510;
                MEM32(arg+0x14) = 0x1201400; MEM32(arg+0x18) = 0;
                MEM32(arg+0x1c) = 0x950140; MEM32(arg+0x24) = 0x3f800000;
                MEM32(arg+0x3c) = test & 4;
            }
            uint32_t mode=0x44b788+12*(test%3);
            MEM32(mode)=MEM32(0x9777bc)=1;
            MEM32(mode+4)=MEM32(0x9777c8)=0x302;
            MEM32(mode+8)=MEM32(0x9777cc)=1;
            if (test&16) MEM32(0x9779a8)=3; // First line has ordinary state changes.
            if (test & 256) {
                // A textured model immediately before a line. Vary each
                // binding, world, sampler, blend and lighting independently.
                if (test & 1) MEM32(0x977bd4) = args;
                if (test & 2) MEM32(0x9776c8) = 0x142;
                if (test & 4) MEM32(kNativeDevice+0xf88) = MEM32(0x977968) = args;
                if (test & 8) MEM32(kNativeDevice+0xf8c) = MEM32(0x97796c) = args+64;
                if (test & 16) MEM32(0x977a28) = MEM32(0x977a38) = 4;
                if (test & 32) MEM32(0x977868) = MEM32(0x977840) = 1;
                if (test & 64) MEM32(0x9777c8) = 1;
                if (test & 128) MEM32(0x9779b0) = MEM32(0x9779c0) = 2;
            }
            ngb_pending_dpcs=0; ngb_poll_mask=63; ngb_guest_polls=test%64;
            g_df=0; model_depth=0; g_icall_count=g_icall_trace_idx=0;
            std::fill(std::begin(g_icall_trace),std::end(g_icall_trace),0);
            eax=ecx=edx=0; ebx=11; esi=22; edi=33; g_ebp=44; g_seh_ebp=55;
            xmm0={{6,7,8,9}}; esp=top; MEM32(esp+4)=tree;
            ordered_trace.clear(); bindings.clear();
            if (native) { if (!ngb_direct_render_list()) std::abort(); }
            else sub_00308D50();
            capture_ordered(0);
            for (auto binding : bindings) ordered_trace.insert(ordered_trace.end(), binding.begin(), binding.end());
            for (auto range : ranges) {
                const auto* words = static_cast<const uint32_t*>(HostPtr(range.start, range.size));
                ordered_trace.insert(ordered_trace.end(), words, words + range.size/4);
            }
            for (unsigned i=0;i<96;++i) ordered_trace.push_back(MEM32(top-380+i*4));
            ordered_trace.insert(ordered_trace.end(),std::begin(g_icall_trace),std::end(g_icall_trace));
            ordered_trace.push_back(g_icall_count);
            if (model_depth || (!(test&8) && esp!=top+4)) { std::fprintf(stderr,"bad tree return %u %d %x %d\n",test,native,esp,model_depth); std::abort(); }
            if (!native) expected=ordered_trace;
            else if (expected!=ordered_trace) {
                std::fprintf(stderr,"ordered render list case %u differs at word %zu\n",test,
                    size_t(std::mismatch(expected.begin(),expected.end(),ordered_trace.begin(),ordered_trace.end()).first-expected.begin()));
                std::abort();
            }
        }
    }
    if (line_hits<100) std::abort();
    std::printf("PASS: 512 mutable render lists and %u prepared line calls, including stack, order and draw inputs\n",line_hits);
}


// At the pool limit a sorted insertion can produce a completely one-sided
// tree. Check the whole guest stack and poll count through that traversal.
static void test_deep_render_list() {
    constexpr uint32_t pool=0x950a78, model=0x1201400, count=768;
    std::vector<uint8_t> expected;
    uint64_t expected_polls=0;
    for (bool native : {false,true}) {
        std::memset(HostPtr(pool,20*count),0,20*count);
        std::memset(HostPtr(top-16384,16392),0xb6,16392);
        for (uint32_t i=0;i<count;++i) {
            uint32_t node=pool+20*i;
            MEM32(node)=args; MEM32(node+4)=0x1cb260;
            if (i+1<count) MEM32(node+12)=node+20;
        }
        MEM32(args)=0x950140; MEM32(args+8)=model; MEMF(args+16)=1; MEM32(args+20)=0;
        MEM32(model+8)=0; MEM32(0xd21e48)=1; MEM32(0x977bd4)=0x950140;
        eax=ecx=edx=0; ebx=17; esi=23; edi=31; g_ebp=5; g_seh_ebp=9;
        g_df=0; esp=top; MEM32(esp+4)=pool;
        ngb_guest_polls=0; ngb_poll_mask=63; ngb_pending_dpcs=0;
        g_icall_trace_idx=g_icall_count=0;
        if(native) { if(!ngb_direct_render_list()) std::abort(); } else sub_00308D50();
        if(esp!=top+4 || g_icall_count!=count || model_depth) std::abort();
        auto* stack=static_cast<const uint8_t*>(HostPtr(top-16384,16392));
        if(native) {
            if(expected_polls!=ngb_guest_polls || std::memcmp(stack,expected.data(),expected.size())) std::abort();
        } else {
            expected.assign(stack,stack+16392); expected_polls=ngb_guest_polls;
        }
    }
    std::puts("PASS: 768-deep live render list, guest frames, calls and scheduling");
}

// Empty command slots may combine poll tickets only while no interrupt or
// worker is due. Let a due poll change the remaining mesh count mid-model.
static void test_model_polls() {
    constexpr uint32_t model = 0x1201800, material = 0x1201400;
    for (unsigned start=0; start<64; ++start) {
        for (unsigned pending : {0u,1u}) {
            std::vector<uint32_t> expected;
            for (bool native : {false,true}) {
                ngb_guest_polls=start; ngb_poll_mask=7; ngb_pending_dpcs=pending;
                MEM32(0xd21e48)=0; MEM32(0x977bd4)=0x950140;
                MEM32(model+8)=3;
                for (unsigned i=0;i<3;++i) MEM32(model+0x94+i*32)=material;
                std::memset(HostPtr(top-256,280),0,280);
                esp=top; MEM32(esp+4)=model;
                eax=0x950140; ebx=11; esi=22; edi=33; g_df=0;
                ordered_trace.clear();
                observe_poll=[](uint64_t ticket) {
                    ordered_trace.push_back(uint32_t(ticket));
                    ordered_trace.push_back(MEM32(model+8));
                    MEM32(model+8)=2;
                };
                if (native) ngb_direct_model(); else sub_003078B0();
                observe_poll=nullptr;
                ordered_trace.push_back(uint32_t(ngb_guest_polls));
                if (!native) expected=ordered_trace;
                else if (expected!=ordered_trace) std::abort();
            }
        }
    }
    ngb_pending_dpcs=0;
    std::puts("PASS: 128 model scheduler comparisons, including pending callbacks");
}

static void test_sorted_part(unsigned test, uint32_t mat, float alpha)
{
    constexpr uint32_t payload=args+0x80, instance=args+0x100, model=args+0x200;
    constexpr uint32_t world=args+0x300, commands=args+0x400;
    const bool lit=test&1;
    uint32_t index=(test/2)%3, kind=test%97==0?9:unsigned(lit);
    MEM32(payload)=kind;
    MEM32(payload+4)=instance;
    MEM32(payload+8)=index;
    MEMF(payload+12)=alpha;
    MEM32(instance+(lit?28:0))=world;
    MEM32(instance+(lit?20:8))=model;
    MEM32(instance+(lit?24:20))=test%7==0?0:commands;
    MEMF(instance+36)=alpha;
    MEM32(instance+60)=test&2;
    MEM32(model+0x94+32*index)=mat;
    for(unsigned i=0;i<16;++i)MEM32(world+4*i)=0x3f000000u+test+i;
    MEM32(0xd21e48)=test%9?1:4;
    MEM32(0xd21e40)=test&1?3:1;
    MEM32(0x977bd4)=test&4?world:0;
    constexpr uint32_t chain=commands+96;
    uint32_t head=commands;
    if (test&8) {
        MEM32(head)=UINT32_MAX;
        MEM32(head+4)=0x1550;
        MEM32(head+8)=(test&16)?chain:0;
        MEM32(head+12)=0x1554;
        MEM32(head+16)=head+32;
        MEM8(chain)=0xff; MEM8(chain+1)=10;
        MEM32(chain+4)=0x555; MEM32(chain+8)=0x777;
        MEM32(chain+12)=test&32?chain+16:0;
        MEM8(chain+16)=0xff; MEM8(chain+17)=10;
        MEM32(chain+20)=0x556; MEM32(chain+24)=0x778;
        MEM32(chain+28)=0;
        head+=32;
    }
    MEM32(head)=index+int(test%3)-1;
    MEM32(head+4)=0; MEM32(head+8)=0; MEM32(head+12)=0;
    MEM32(head+16)=test%5?head+32:0;
    MEM32(head+32)=index; MEM32(head+36)=0; MEM32(head+40)=0;
    MEM32(head+44)=0; MEM32(head+48)=0;

    Snapshot input;
    auto run=[&](bool native) {
        input.Restore();
        std::memset(HostPtr(top-640,648),0xa5,648);
        esp=top; MEM32(esp)=0x308d6f; MEM32(esp+4)=payload;
        ebx=0xaaaa;esi=0xbbbb;edi=0xcccc;g_seh_ebp=0xdddd;g_ebp=0xeeee;
        eax=0x101;ecx=payload;edx=0x202;xmm0={{6,7,8,9}};
        g_df=0; ngb_guest_polls=test%64; ngb_poll_mask=63; ngb_pending_dpcs=test%43==0;
        ordered_trace.clear(); bindings.clear(); events.clear(); draws.clear();
        model_depth=native?1:0;
        if(native)render_sorted_part();
        else sub_001CB3B0();
        if (model_depth!=unsigned(native)||esp!=top+4)std::abort();
        model_depth=0; ngb_pending_dpcs=0;
        SyncState(); capture_ordered(0);
        for(unsigned offset=0;offset<648;offset+=4)ordered_trace.push_back(MEM32(top-640+offset));
        ordered_trace.push_back(ngb_guest_polls);
        return Snapshot();
    };
    Snapshot ref=run(false);
    auto trace=ordered_trace;auto bind=bindings;auto cmds=events;auto states=draws;
    Snapshot got=run(true);
    bool ok=draws.size()==states.size();
    for(size_t i=0;i<draws.size()&&ok;++i)ok=!std::memcmp(&draws[i],&states[i],sizeof(gpu::State));
    if(!ok||trace!=ordered_trace||bind!=bindings||cmds!=events||ref.bytes!=got.bytes){
        size_t pos=std::mismatch(trace.begin(),trace.end(),ordered_trace.begin(),ordered_trace.end()).first-trace.begin();
        std::fprintf(stderr,"sorted case %u first trace mismatch %zu (%x/%x) memory %d binds %d events %d draws %d\n",
           test,pos,pos<trace.size()?trace[pos]:0u,pos<ordered_trace.size()?ordered_trace[pos]:0u,
           ref.bytes!=got.bytes,bind!=bindings,cmds!=events,!ok);
        std::abort();
    }
    input.Restore();
    ngb_guest_polls=test; ngb_poll_mask=test%3?63:3;
}
