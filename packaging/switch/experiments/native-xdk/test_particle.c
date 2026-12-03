#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#define RECOMP_GENERATED_CODE
#include "particle_prepare.h"

RECOMP_TLS RecompRegs g_regs;
uint64_t ngb_guest_polls, ngb_reg_entries;
unsigned ngb_pending_dpcs, ngb_poll_mask;
uint32_t ngb_reg_recent[32], ngb_reg_current_va;
unsigned char *ngb_fast_ram, **ngb_guest_banks[64];
uint16_t ngb_fast_page_bytes[1u << 20];
uintptr_t ngb_guest_pointer(uint32_t a, size_t n) {
    if (a <= NGB_RAM_BYTES - n) return (uintptr_t)(ngb_fast_ram + a);
    void *mapped = ngb_ram_span(a,n); assert(mapped); return (uintptr_t)mapped;
}
uintptr_t ngb_guest_scalar_fallback(uint32_t a, size_t n) { return ngb_guest_pointer(a,n); }
void *ngb_guest_high_vector(uint32_t a) { (void)a; abort(); }
void ngb_vector_read_slow(uint32_t a, uint32_t v[4]) { memcpy(v,ngb_fast_ram+a,16); }
void ngb_vector_write_slow(uint32_t a, const uint32_t v[4]) { memcpy(ngb_fast_ram+a,v,16); }
void ngb_poll_due(uint64_t ticket) { (void)ticket; abort(); }
static void checkpoint(uint32_t va) {
    ngb_reg_recent[ngb_reg_entries++ & 31] = ngb_reg_current_va = va;
    ngb_guest_block_poll();
}
#undef RECOMP_ENTRY
#undef RECOMP_ABI_CALL
#define RECOMP_ENTRY(va) checkpoint(va)
#define RECOMP_ABI_CALL(va, fn) fn()
static void sub_002FE0E0(void) { abort(); }
static void sub_002EB2F0(void) { abort(); }
static void sub_000FEFE0(void) { abort(); }
#undef RECOMP_ITAIL
#define RECOMP_ITAIL(target) abort()
#undef RECOMP_SPIN
#define RECOMP_SPIN(target) abort()
static void sub_00308CE0(void) { abort(); }
static void sub_00011110(void) { abort(); }
static void sub_001CA850(void) { abort(); }
#include "reference.inc"
#include "direct/native_order_insert.inc"
#include "../../../../src/d3d/scene_recipe.h"

unsigned ngb_scene_enabled = 1, ngb_native_mesh_enabled = 1;
const NgbSceneRecipe* ngb_scene_recipe(uint32_t model) { (void)model; return NULL; }
#include "direct/native_scene.inc"

enum { node=0x610000, world=0x950180, camera=0x977ce0, matrix_slot=0x950440, stack=0x1101000 };
struct Output {
    RecompRegs regs;
    uint64_t polls, entries;
    uint32_t current, recent[32];
    unsigned char matrix[64], saved[64], record[0x240], frame[0xa0];
};
static void snapshot(struct Output *out) {
    out->regs=g_regs; out->polls=ngb_guest_polls; out->entries=ngb_reg_entries; out->current=ngb_reg_current_va;
    memcpy(out->recent,ngb_reg_recent,sizeof out->recent);
    memcpy(out->matrix,ngb_fast_ram+world,64); memcpy(out->saved,ngb_fast_ram+matrix_slot,64);
    memcpy(out->record,ngb_fast_ram+node,sizeof out->record); memcpy(out->frame,ngb_fast_ram+stack-48,sizeof out->frame);
}
static void seed(unsigned trial) {
    static const uint32_t values[]={0,0x80000000,1,0x807fffff,0xc0000000,0x3f7ffffe,0x7f7fffff,0x3e555555,0x7f800000,0x7fc12345,0xffc05432};
    memset(&g_regs,0x65,sizeof g_regs);
    uint32_t state=trial+1; const uint32_t area[]={node,world-64,camera};
    for(unsigned i=0;i<3;i++) for(unsigned j=0;j<(i==0?0x240:i==1?128:64);j+=4) {
        state=state*1664525u+1013904223u;
        MEM32(area[i]+j)=values[(state>>16) % (trial & 1 ? 6 : sizeof values/sizeof *values)];
    }
    memset(ngb_fast_ram+matrix_slot,0x5c,64); memset(ngb_fast_ram+stack-48,0x93,0xa0);
    MEM32(0xd52688)=matrix_slot+64;
    esi=ebx=edi=node; edx=1; esp=stack;
    ngb_poll_mask=63; ngb_guest_polls=trial%60; ngb_reg_entries=80+trial;
    memset(ngb_reg_recent,0x35,sizeof ngb_reg_recent); ngb_reg_current_va=0x55555555;
}
/* Compare the live tree, every spilled word and all registers. Equal keys,
 * signed depths, unordered floats and left/right chains share this producer. */
static void test_order_insert(void)
{
    enum { pool = 0x950a78, count = 19, sp = stack + 0x800, descriptor = sp + 16 };
    static unsigned char *pages[NGB_RAM_BYTES / 4096];
    ngb_guest_banks[0] = pages;
    pages[sp >> 12] = ngb_fast_ram + (sp & ~4095u);
    const uint32_t keys[] = {0, 0x80000000, 0x3f800000, 0xbf800000, 0x7fc01234, 0xffffffff};
    const uint32_t modes[] = {0x308c6d, 0x308c8e, 0x308cb9};
    for (unsigned trial = 0; trial < 120; ++trial) {
        struct Output expected = {0}, got = {0};
        unsigned char before[512], reference[512], nodes[count * 20];
        for (unsigned native = 0; native < 2; ++native) {
            seed(trial); esp = sp; ngb_guest_polls = 0; ngb_poll_mask = 255;
            MEM32(0x308cc4 + 4 * (trial % 5)) = modes[(trial / 5) % 3];
            MEM32(esp + 4) = 0; MEM32(esp + 8) = descriptor; MEM32(esp + 12) = trial % 5;
            MEM32(0x954724) = pool;
            memset(ngb_fast_ram + sp - sizeof before, 0xba, sizeof before);
            memset(ngb_fast_ram + pool, 0xc7, sizeof nodes);
            for (unsigned j = 0; j < count; ++j) {
                MEM32(descriptor) = j; MEM32(descriptor + 4) = 0x1cb260;
                MEM32(descriptor + 8) = keys[(trial * 17 + ((trial & 1) ? j : j * j)) % 6];
                ngb_guest_polls &= 63; esp = sp;
                if (native) assert(ngb_direct_order_insert()); else sub_00308BF0();
                assert(esp == sp + 4);
                MEM32(sp + 4) = eax;
            }
            assert(MEM32(0x954724) == pool + sizeof nodes);
            if (!native) {
                snapshot(&expected);
                memcpy(reference, ngb_fast_ram + sp - sizeof reference, sizeof reference);
                memcpy(nodes, ngb_fast_ram + pool, sizeof nodes);
            } else {
                snapshot(&got);
                assert(!memcmp(&got, &expected, sizeof got));
                assert(!memcmp(reference, ngb_fast_ram + sp - sizeof reference, sizeof reference));
                assert(!memcmp(nodes, ngb_fast_ram + pool, sizeof nodes));
            }
        }
        esp = sp; ngb_poll_mask = 3; ngb_guest_polls = 3;
        memcpy(before, ngb_fast_ram + sp - sizeof before, sizeof before);
        assert(!ngb_direct_order_insert() && esp == sp);
        assert(!memcmp(before, ngb_fast_ram + sp - sizeof before, sizeof before));
    }
}
/* Run the full publication and enqueue routines from the original guest.
 * Include stack alignment, live asset lookup, matrix copies and the tree key. */
static void test_packets(void)
{
    enum { graphics_asset=0x84001000, handle=0x950790, pool=0x950a78 };
    static unsigned char page[4096], *pages[16384];
    ngb_guest_banks[graphics_asset>>26] = pages; pages[1] = page;
    MEMF(0x4148c8) = 1; MEM32(0xd21e48) = 1;
    MEM32(0x308cc4+12) = 0x308cb9;
    for (unsigned trial=0; trial<32; ++trial) {
        uint32_t asset = (trial & 8) ? graphics_asset : (trial & 16) ? node+0x3000 : stack+0x2800;
        uint32_t model = asset+0x300;
        MEM32(handle) = asset; MEM32(asset+24) = 32; MEM32(asset+32) = asset+64;
        MEM32(asset+64+24) = 32; MEM32(asset+64+32+12) = model;
        MEM32(model+8) = 1; MEM32(model+16) = 0x800;
        MEMF(model+128) = -2; MEMF(model+132) = .5f;
        MEMF(model+136) = .03125f; MEMF(model+140) = -1;
        struct PacketResult {
            RecompRegs regs; uint32_t history[32], current; uint64_t polls, entries;
            unsigned char frame[192], item[24], matrix[64], leaf[20];
        } control={0}, candidate={0};
        for (unsigned native=0; native<2; ++native) {
            seed(trial); ngb_guest_polls=0; g_df=0;
            esp=stack+256+4*(trial%4);
            memset(ngb_fast_ram+esp-160,0xee,192);
            uint32_t world_ptr=trial&1 ? world : (trial&4) ? node+0x1000 : esp+64;
            for (unsigned j=0;j<16;++j) {
                MEMF(world_ptr+j*4)=(float)((int)j-3)*(trial+1)*.3f;
                MEMF(camera+j*4)=(float)((int)j-7)*.13f;
            }
            MEM32(esp+4)=handle; MEM32(esp+8)=trial&2 ? node : 0;
            MEM32(esp+12)=world_ptr; MEMF(esp+16)=.25f+trial*.01f; MEM32(esp+20)=0;
            eax=3; MEM32(0xbcd2f0)=trial; MEM32(0x977108)=trial;
            MEM32(0x9546a4)=0; MEM32(0x954724)=pool;
            uint32_t entry=esp;
            if (native) {
                RecompRegs before=g_regs;
                MEMF(model+140)=0.5f; assert(!particle_model_packet()); MEMF(model+140)=-1;
                MEM32(0xbcd2f0)=383; assert(!particle_model_packet()); MEM32(0xbcd2f0)=trial;
                MEM32(0x977108)=2048; assert(!particle_model_packet()); MEM32(0x977108)=trial;
                ngb_pending_dpcs=1; assert(!particle_model_packet()); ngb_pending_dpcs=0;
                MEM32(esp+12)=esp-64; assert(!particle_model_packet()); MEM32(esp+12)=world_ptr;
                assert(!memcmp(&before,&g_regs,sizeof before) && ngb_guest_polls==0);
                assert(particle_model_packet()); sub_00308BC0(); particle_model_packet_return();
            } else sub_001CA870();
            assert(esp==entry+4 && MEM32(0xbcd2f0)==trial+1 && MEM32(0x977108)==trial+1 &&
                   MEM32(0x9546a4)==pool);
            struct PacketResult *res=native?&candidate:&control;
            res->regs=g_regs; res->polls=ngb_guest_polls; res->entries=ngb_reg_entries; res->current=ngb_reg_current_va;
            memcpy(res->history,ngb_reg_recent,128); memcpy(res->frame,ngb_fast_ram+entry-160,192);
            memcpy(res->item,ngb_fast_ram+0x8c2558+24*trial,24);
            memcpy(res->matrix,ngb_fast_ram+0x957100+64*trial,64);
            memcpy(res->leaf,ngb_fast_ram+pool,20);
        }
        if (memcmp(&control,&candidate,sizeof control)) {
            for (size_t j=0;j<sizeof control;++j) if (((unsigned char*)&control)[j] != ((unsigned char*)&candidate)[j])
                fprintf(stderr,"model packet trial %u byte %zu: %02x vs %02x\n",trial,j,((unsigned char*)&control)[j],((unsigned char*)&candidate)[j]);
            abort();
        }
    }
    for (unsigned n=1;n<=16;++n) {
        struct Output control={0}, candidate={0};
        uint32_t item=0x9b0490+20*n;
        unsigned char desc[20];
        for (unsigned native=0;native<2;++native) {
            seed(n); ngb_guest_polls=0; esi=n;
            MEM32(0x9ac484)=n; MEM32(0x9ac488)=3*n;
            memset(ngb_fast_ram+item,0xcf,20);
            if (native) { assert(particle_line_packet()); snapshot(&candidate); }
            else { sub_003180D0(); snapshot(&control); memcpy(desc,ngb_fast_ram+item,20); }
            assert(MEM32(0x9ac484)==n+1 && MEM32(0x9ac488)==7*n);
        }
        assert(!memcmp(&control,&candidate,sizeof control) && !memcmp(desc,ngb_fast_ram+item,20));
    }
    ngb_guest_polls=63; assert(!particle_model_packet() && !particle_line_packet());
}
static void test_segment(void)
{
    const uint32_t item=node+0x500, vertices=stack+0x400, bp=stack+0x80;
    for (unsigned trial=0;trial<256;++trial) {
        struct Output control={0},candidate={0}; unsigned char expected[32], scratch[64];
        for (unsigned native=0;native<2;++native) {
            seed(trial); ngb_guest_polls=0; esp+=4*(trial%4);
            ebx=item; edi=node; eax=0; edx=node+8;
            g_fp_top=trial%8; g_fp_control_word=((trial%4)<<10)|((trial&4)?0x300:0);
            for (unsigned i=0;i<8;++i) g_fp_stack[i]=11+i;
            MEM32(item)=vertices; MEM8(node+0x230)=(trial&8)?0x61:0x15;
            MEM16(node+0x218)=1+trial%21; MEM32(node+0x210)=trial%(1+MEM16(node+0x218));
            MEM16(node+0x21e)=2; MEMF(0x414920)=255; MEMF(0x4148c8)=1;
            MEM32(esp+0x1c)=edx; MEM32(esp+0x20)=MEM32(esp+0x24)=0; MEMF(esp+0x28)=1;
            memset(ngb_fast_ram+esp-64,0xbb,64); memset(ngb_fast_ram+vertices,0x31,32);
            if (native) {
                assert(particle_segment_vertices(bp)); snapshot(&candidate);
                assert(!memcmp(expected,ngb_fast_ram+vertices,32) && !memcmp(scratch,ngb_fast_ram+esp-64,64));
            } else {
                ref_segment(bp); snapshot(&control);
                memcpy(expected,ngb_fast_ram+vertices,32); memcpy(scratch,ngb_fast_ram+esp-64,64);
            }
        }
        assert(!memcmp(&control,&candidate,sizeof control));
    }
}
static void test_scene_line_geometry(void) {
    const unsigned styles[] = {0x61, 0x62, 0x15, 0x64};
    const uint32_t item = node + 0x500, expected = stack + 0x400, bp = stack + 0x80;
    static unsigned char *pages[16384];
    pages[node >> 12] = ngb_fast_ram + (node & ~4095u);
    ngb_guest_banks[0] = pages;
    for (unsigned count = 2; count <= 16; ++count) for (unsigned trial = 0; trial < 128; ++trial) {
        seed(trial);
        ngb_guest_polls = 0; ngb_poll_mask = 0x7fffffffu;
        ebx = item; edi = node; eax = 0; edx = node + 8;
        g_fp_top = trial % 8;
        g_fp_control_word = ((trial % 4) << 10) | ((trial & 4) ? 0x300 : 0);
        for (unsigned i = 0; i < 8; ++i) g_fp_stack[i] = 11 + i;
        MEM32(item) = expected; MEM16(node + 0x21e) = count;
        MEM16(node + 0x218) = 1 + trial % 37;
        MEM32(node + 0x210) = trial % (1 + MEM16(node + 0x218));
        unsigned style = styles[(trial / 8) % 4];
        MEM8(node + 0x230) = style;
        MEM8(node + 0x22f) = MEM8(node + 0x226) = 1;
        MEMF(0x4148c8) = 1; MEMF(0x414920) = 255;
        MEM32(esp + 0x1c) = edx; MEM32(esp + 0x20) = MEM32(esp + 0x24) = 0;
        MEMF(esp + 0x28) = 1.f / (float)(count - 1);
        for (unsigned i = 0; i < count; ++i) {
            MEMF(node + 16*i) = i + .25f;
            MEMF(node + 16*i + 4) = -2.75f * i;
            MEMF(node + 16*i + 8) = trial;
        }
        MEM32(node + 0x20c) = trial | 0xabcd00;
        ref_segment(bp);
        MEM32(0x954724) = scene_pool; MEM32(0x9546a4) = 0;
        MEM32(0x308cc4 + 12) = 0x308cb9;
        MEM32(0x9ac484) = MEM32(0x9ac488) = 0;
        MEM32(0x125908) = 0x1257b2; MEM8(0x12591c + style - 0xe) = 0;
        const float z[4] = {0, 0, 1, 0};
        assert(scene_line(node, z) == 2);
        assert(!memcmp(ngb_fast_ram + expected, ngb_fast_ram + 0x9ac490, 16 * count));
    }
    ngb_guest_banks[0] = NULL;
    puts("PASS: 1920 original Xbox vs native strip vertex and color comparisons");
}

int main(void) {
    ngb_fast_ram=calloc(1,NGB_RAM_BYTES); assert(ngb_fast_ram);
    for(unsigned i=0;i<NGB_RAM_BYTES/4096;i++) ngb_fast_page_bytes[i]=4096;
    test_order_insert();
    test_packets();
    test_segment();
    test_scene_line_geometry();
    for(unsigned trial=0;trial<128;trial++) for(unsigned which=0;which<4;which++) {
        const uint32_t bp=stack+0x80; struct Output ref={0}, got={0};
        seed(trial);
        switch(which) {
        case 0: ref_move(bp); break;
        case 1: ref_model_a(bp); break;
        case 2: ref_model_b(bp); break;
        default: ref_view(bp); break;
        }
        snapshot(&ref); seed(trial);
        struct Output before={0}; snapshot(&before);
        int ok=which==0?particle_move():which==3?particle_view_position(bp):
            particle_model_matrix(bp,which==1?0x00124aef:0x00124dbf);
        snapshot(&got);
        if(!ok) {
            assert(!(trial & 1) && !memcmp(&before,&got,sizeof before));
            continue;
        }
        if(memcmp(&ref,&got,sizeof ref)) {
            fprintf(stderr,"particle mismatch on kernel %u, trial %u, accepted %d\n",which,trial,ok);
            for(size_t i=0;i<sizeof ref;i++) {
                unsigned char a=((unsigned char*)&ref)[i], b=((unsigned char*)&got)[i];
                if(a!=b) fprintf(stderr,"offset %zu: %02x != %02x\n",i,a,b);
            }
            return 1;
        }
    }
    for(unsigned trial=0;trial<256;trial++) {
        uint32_t index=trial%32, owner=0x4b4e50+index*0x2800;
        if ((trial & 0x12) == 2) continue;
        struct Output ref={0}, got={0};
        for(unsigned native=0;native<2;native++) {
            seed(trial); eax=owner; ngb_guest_polls=5;
            MEM8(owner+0x27a0)=0xff; MEM8(0x8b3eb8+index)=trial;
            if (native) { assert(particle_unlinked_owner()); snapshot(&got); }
            else { sub_001BDD10(); snapshot(&ref); }
        }
        assert(!memcmp(&ref,&got,sizeof ref));
        eax=owner; MEM8(owner+0x27a0)=index; assert(!particle_unlinked_owner());
        MEM8(owner+0x27a0)=0xff; MEM8(0x8b3eb8+index)=2; assert(!particle_unlinked_owner());
    }
    const uint32_t desc=node+0x1000, array=stack+0xff0;
    for(unsigned count=1;count<=16;count++) {
        seed(count); edi=node; ebx=desc; MEM32(desc)=array; MEM8(node+0x230)=0x62; MEM16(node+0x21e)=count;
        memset(ngb_fast_ram+array-1,0xfa,16*count+2);
        ngb_guest_polls=0; assert(particle_flat_vertices());
        assert(eax==16*count && edx==count && ecx==count && esi==MEM32(node+0x20c) && ngb_guest_polls==count*2);
        for(unsigned i=0;i<count;i++) {
            assert(!memcmp(ngb_fast_ram+array+16*i,ngb_fast_ram+node+16*i,12));
            assert(MEM32(array+16*i+12)==esi);
        }
        assert(MEM8(array-1)==0xfa && MEM8(array+16*count)==0xfa);
    }
    ngb_guest_polls=63; assert(!particle_flat_vertices() && !particle_view_position(stack));
    ngb_guest_polls=0; MEM32(desc)=node; assert(!particle_flat_vertices());
    MEM32(desc)=array; ngb_fast_page_bytes[(array+255)>>12]=0; assert(!particle_flat_vertices());
    MEM32(0xd52688)=world+64; assert(!particle_view_position(stack));
    esp=0xfffffff0u; assert(!particle_flat_vertices() && !particle_model_matrix(0,0x00124aef));
    ngb_poll_mask=18; assert(!particle_quiet_polls(1));
    const unsigned masks[]={0,1,3,63,0xffffffff};
    for(unsigned i=0;i<sizeof masks/sizeof *masks;i++) for(unsigned t=0;t<128;t++) {
        ngb_poll_mask=masks[i]; ngb_guest_polls=UINT64_MAX-t;
        int quiet=1;
        for(unsigned n=1;n<=32;n++) {
            if (!((ngb_guest_polls+n) & ngb_poll_mask)) quiet=0;
            assert(particle_quiet_polls(n)==quiet);
        }
    }
    seed(1); ngb_pending_dpcs=1;
    assert(!particle_three_calls_ready() && !particle_flat_vertices() && !particle_view_position(stack));
    puts("PASS particle publication, ordered insertion, arithmetic, matrix stack, scheduling and vertex bounds");
    free(ngb_fast_ram);
}
