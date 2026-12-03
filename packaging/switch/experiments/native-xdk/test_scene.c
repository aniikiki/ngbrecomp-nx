/* CPU contract for the native scene collector. No game data or GPU is needed. */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "../../../../src/d3d/scene_recipe.h"

#define NGB_RAM_BYTES (16u << 20)
static uint8_t memory[NGB_RAM_BYTES] __attribute__((aligned(16)));
static uint8_t *ngb_fast_ram = memory;
#define MEM32(p) (*(uint32_t*)(memory + (p)))
#define MEM16(p) (*(uint16_t*)(memory + (p)))
#define MEM8(p) memory[(p)]
#define MEMF(p) (*(float*)(memory + (p)))
static void *ngb_ram_span(uint32_t p, unsigned size) {
    return p < NGB_RAM_BYTES && size <= NGB_RAM_BYTES - p ? memory + p : NULL;
}
static uint32_t g_ebp, g_seh_ebp;
static unsigned ngb_native_mesh_enabled = 1, ngb_pending_dpcs, g_df, g_fp_control_word = 0x37f;
unsigned ngb_scene_enabled = 1;
static NgbSceneRecipe recipe;
const NgbSceneRecipe *ngb_scene_recipe(uint32_t model) { return model == 0x20000 ? &recipe : NULL; }
#include "../../runtime/direct/native_scene.inc"

static void reset_list(void) {
    memset(memory + 0x954698, 0, 140);
    MEM32(0x954724) = scene_pool;
    const uint32_t order[] = {0x308c8e,0x308c6d,0x308c8e,0x308cb9,0x308c8e};
    memcpy(memory + 0x308cc4, order, sizeof order);
}
static void check_order(void) {
    reset_list();
    uint32_t out[3], root = 0x9546a4;
    const float z[] = {3, 3, 5, 1, NAN};
    for (unsigned i = 0; i < 5; ++i) {
        ScenePass p = {3, 0x111, scene_bits(z[i])};
        assert(scene_publish(0, 100 + i, &p, 1, out));
    }
    assert(MEM32(root) == scene_pool);
    assert(MEM32(scene_pool + 12) == scene_pool + 40);
    assert(MEM32(scene_pool + 16) == scene_pool + 20);
    assert(MEM32(scene_pool + 36) == scene_pool + 60);
    assert(MEM32(scene_pool + 76) == scene_pool + 80);
    uint32_t next = MEM32(0x954724);
    MEM32(0x954698 + 4) = scene_pool + 1;
    MEM32(next) = 0xdeadbeef;
    ScenePass bad[] = {{2,0x222,1},{1,0x222,1}};
    assert(!scene_publish(0, 1, bad, 2, out));
    assert(MEM32(0x954724) == next && !MEM32(0x954698 + 8) && MEM32(next) == 0xdeadbeef);
    MEM32(0x954724) = scene_pool + scene_capacity * scene_stride;
    assert(!scene_publish(0, 1, bad, 1, out));
    reset_list();
    assert(ngb_scene_fading_item(2, 123, scene_bits(12.f), out));
    assert(out[0] == out[2] && MEM32(out[0]+4) == 0x1cb260);
    assert(ngb_scene_fading_item(2, 456, scene_bits(13.f), out));
    assert(MEM32(out[0]+12) == out[2] && out[1] == scene_bits(13.f));
    ngb_pending_dpcs = 1;
    assert(!ngb_scene_fading_item(2, 789, scene_bits(14.f), out));
    ngb_pending_dpcs = 0;
}
static void check_model(void) {
    reset_list();
    enum { stack = 0x1000, model = 0x20000, pose = 0x40000, live = 0x50000, packet = 0x8c2558 };
    recipe.count = MEM32(model + 8) = 1;
    recipe.header = MEM32(model + 16) = 0x0200;
    MEMF(0x4148c8) = 1.f;
    MEM32(stack + 44) = pose;
    MEM32(stack + 36) = 0x1234;
    MEMF(stack + 48) = .4f; MEMF(stack + 16) = 30.f;
    for (unsigned i = 0; i < 16; ++i) MEMF(pose + 4*i) = i;
    uint32_t out[3];
    assert(ngb_scene_instance(stack, model, packet, 9, 0, 0, out));
    assert(MEM32(0xbcd2f0) == 1 && MEM32(0x977108) == 1);
    assert(MEM32(packet) == 0x957100 && !memcmp(memory + pose, memory + MEM32(packet), 64));
    assert(MEM32(packet+12) == 9 && MEMF(packet+16) == .4f);
    assert(MEM32(0x9546a4) == scene_pool && MEM32(scene_pool+4) == 0x1cb260);
    MEMF(live + 36) = 1.f; MEMF(stack + 12) = 10.f;
    assert(ngb_scene_instance(stack, model, live, 0, stack, 1, out));
    assert(g_ebp == stack && g_seh_ebp == stack);
    assert(MEM32(0x95469c) == scene_pool + 20 && MEM32(scene_pool+24) == 0x1cb510);
    MEM32(model + 16) ^= 0x10000;
    assert(!ngb_scene_instance(stack, model, live, 0, stack, 1, out));
}
static void check_pass_plan(void) {
    reset_list();
    const uint32_t stack = 0x1000, model = 0x20000, live = 0x50000;
    NgbScenePart parts[] = {{0,1,9},{0,4,7},{0,16,3}};
    recipe = (NgbSceneRecipe){3,0x01001f00,parts,{9,0,7,0,3}};
    MEM32(model+8) = 3; MEM32(model+16) = recipe.header;
    for (unsigned i = 0; i < 3; ++i) {
        MEM8(model + 0x91 + 32*i) = parts[i].pass;
        MEM8(model + 0x92 + 32*i) = parts[i].priority;
    }
    MEMF(stack+12) = 20; MEM32(stack+8) = 6; MEMF(live+36) = 1;
    MEMF(0x977e38) = 100; MEMF(0x4148c0) = .5f;
    uint32_t out[3], root = 0x954698 + 6*5*4;
    assert(ngb_scene_instance(stack,model,live,0,stack,1,out));
    const unsigned callbacks[] = {0x1cb550,0x1cb5d0,0x1cb590,0x1cb670,0x1cb6b0,0x1cb6f0};
    for (unsigned i = 0; i < 6; ++i) assert(MEM32(scene_pool+20*i+4) == callbacks[i]);
    assert(MEMF(scene_pool+28) == 20 && MEMF(scene_pool+48) == 60);
    assert(MEM32(root+12) == scene_pool+20 && MEM32(scene_pool+32) == scene_pool+40);
    assert(MEM32(scene_pool+68) == 9 && MEM32(scene_pool+88) == 7 && MEM32(scene_pool+108) == 3);
    MEM8(model + 0x92) = 11;
    assert(!ngb_scene_instance(stack,model,live,0,stack,1,out));
    assert(MEM32(0x954724) == scene_pool + 120);
    recipe = (NgbSceneRecipe){0};
}

static void check_emitter(void) {
    reset_list();
    const uint32_t a = 0x60000, b = a + 0x240, c = b + 0x240;
    MEMF(0x4148c8) = 1.f; MEMF(0x414920) = 255.f;
    MEM32(0xd52688) = 0x40040;
    for (unsigned i = 0; i < 4; ++i) MEMF(0x950140 + 20*i) = MEMF(0x977ce0 + 20*i) = 1;
    MEM32(a + 0x1e4) = b; MEM32(b + 0x1e4) = c;
    for (uint32_t p = a; p <= c; p += 0x240) {
        MEM8(p + 0x22f) = MEM8(p + 0x226) = 1;
        MEM16(p + 0x21e) = 2; MEM16(p + 0x218) = 8; MEM32(p + 0x210) = 4;
        MEM32(p + 0x20c) = 0xfeabcd12; MEMF(p + 0x108) = (float)(p - a);
    }
    MEM8(a + 0x230) = 0x62; MEM8(b + 0x230) = 0x61; MEM8(c + 0x230) = 0x24;
    MEM32(0x125908) = 0x1257b2;
    assert(ngb_scene_lines(a) == c);
    assert(MEM32(0x9ac484) == 2 && MEM32(0x9ac488) == 16);
    assert(MEM32(0x9ac490 + 12) == 0xfeabcd12 && MEM32(0x9ac490+28) == 0xfeabcd12);
    assert(MEM32(0x9ac490+44) == 0x7fabcd12 && MEM32(0x9ac490+60) == 0xfd0202);
    assert(MEM32(scene_pool+12) == scene_pool+20 && MEMF(scene_pool+28) == (float)(b-a));
    assert(ngb_scene_lines(c) == c && MEM32(0x9ac484) == 2);
}
int main(void) {
    check_order(); check_model(); check_pass_plan(); check_emitter();
    puts("native scene ordering, fallback, poses and emitter checks passed");
}
