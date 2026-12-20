#include <fenv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t g_regs[512];
extern uint64_t ngb_reg_entries, ngb_guest_polls;
extern uint32_t ngb_reg_recent[32], ngb_reg_current_va, ngb_poll_mask, ngb_pending_dpcs;
uint16_t ngb_fast_page_bytes[1 << 20];
static uint32_t ends[1 << 20];
static uint8_t ram[0x1100000] __attribute__((aligned(64)));
static uint8_t *pages[16384];
uint8_t **ngb_guest_banks[64] = {[0] = pages, [32] = pages};

typedef void (*Call)(void);
void call_bounds(Call, void *, void *);
void ngb_checkpoint(unsigned va) { (void)va; abort(); }
void *ngb_gate_ngb_guest_high_vector(unsigned address) { (void)address; return NULL; }

#define DECL(addr) extern void ngb_original_##addr(void), ngb_reg_sub_##addr(void)
DECL(00303DA0);
DECL(00303F90);
DECL(00304FD0);
DECL(000110D0);
DECL(00011110);
DECL(001BB990);
extern void __real_ngb_reg_sub_001D9D20(void), ngb_model_midpoint(void);
extern void __real_ngb_reg_sub_00304820(void), ngb_model_blend(void);
#define MOTION_DECL(addr) extern void __real_ngb_reg_sub_##addr(void), ngb_reg_sub_##addr(void)
MOTION_DECL(00077270);
MOTION_DECL(00305870);
MOTION_DECL(00305D60);
MOTION_DECL(003068E0);
MOTION_DECL(00306AE0);
MOTION_DECL(00306CE0);
MOTION_DECL(003067E0);
MOTION_DECL(003069E0);
MOTION_DECL(00306BE0);
unsigned fallbacks;

#define ROW(addr) {#addr, {ngb_original_##addr, ngb_reg_sub_##addr}}
#define MOTION_ROW(addr) {#addr, {__real_ngb_reg_sub_##addr, ngb_reg_sub_##addr}}
enum {
    COPY, ROTATE, NORMALIZE, LENGTH, TRANSFORM, NORMAL, MIDPOINT, BLEND,
    SAVE, THREE_POINTS, SLOT, ROTATE_X, ROTATE_Y, ROTATE_Z, TICKS_X, TICKS_Y, TICKS_Z,
};
static const struct {
    const char *name;
    Call entry[2];
} tests[] = {
    [COPY] = ROW(00303DA0), [ROTATE] = ROW(00303F90), [NORMALIZE] = ROW(00304FD0),
    [LENGTH] = ROW(000110D0), [TRANSFORM] = ROW(00011110), [NORMAL] = ROW(001BB990),
    [MIDPOINT] = {"001D9D20", {__real_ngb_reg_sub_001D9D20, ngb_model_midpoint}},
    [BLEND] = {"00304820", {__real_ngb_reg_sub_00304820, ngb_model_blend}},
    [SAVE] = MOTION_ROW(00305870), [THREE_POINTS] = MOTION_ROW(00305D60),
    [SLOT] = MOTION_ROW(00077270),
    [ROTATE_X] = MOTION_ROW(003068E0),
    [ROTATE_Y] = MOTION_ROW(00306AE0),
    [ROTATE_Z] = MOTION_ROW(00306CE0),
    [TICKS_X] = MOTION_ROW(003067E0),
    [TICKS_Y] = MOTION_ROW(003069E0),
    [TICKS_Z] = MOTION_ROW(00306BE0),
};

enum { DATA = 0x1020e80, MATRIX = 0x950180 };
struct snapshot {
    uint8_t reg[512], memory[640], scratch[1024], frame[480], stack_top[4], axis[16], counter[4], slots[192], last[64];
    uint64_t polls, entries;
    uint32_t history[32], va;
};

static void put(uint8_t *base, unsigned offset, uint32_t value) {
    memcpy(base + offset, &value, 4);
}

static void set_input(unsigned mode, unsigned n, unsigned sp) {
    memset(g_regs, n, 512);
    memset(ngb_reg_recent, n, sizeof ngb_reg_recent);
    memset(ram + sp - 112, n, 480);
    put(ram, 0xd52688, DATA + 576);
    memset(ram + MATRIX, n, 1024);
    ngb_guest_polls = n;
    ngb_reg_entries = 512 + n;
    ngb_pending_dpcs = n % 163 == 0;
    ngb_poll_mask = n % 73 == 0 ? 3 : 63;

    // Cover partial and in-place writes, unaligned data, physical aliases,
    // page crossings and collisions with the original stack spills.
    uint32_t a = DATA + 112 + (n & 7), b = DATA + 232 + ((n >> 3) & 7), d = DATA + 384;
    if (n % 29 == 0) d = a;
    if (n % 6 == 0) { a = DATA + 96; b = DATA + 224; }
    if (n % 31 == 0) d = b;
    if (n % 37 == 0) d = a + 8;
    if (n % 43 == 0) d = b + 4;
    if (n % 47 == 0) d = sp - 16;
    if (n % 53 == 0) a = sp - 8;
    if (n % 59 == 0) d = DATA + 379;
    if (n % 11 == 0) a |= 0x80000000u;
    if (n % 17 == 0) b |= 0x80000000u;
    if (n % 19 == 0) d |= 0x80000000u;

    uint32_t seed = n;
    for (unsigned i = 0; i < 160; ++i) {
        seed = seed * 1664525 + 1013904223;
        float f = (int32_t)seed / 268435456.f;
        if (n % 13 == 0) f = i % 5 == 0;
        if (n % 23 == 0) f = -0.f;
        memcpy(ram + DATA + 4 * i, &f, 4);
        if (n % 41 == 0) put(ram, DATA + 4 * i, seed);
    }
    put(g_regs, 12, sp);
    put(g_regs, 44, n & 7);
    put(g_regs, 52, 0x7f | ((n / 8) % 16 << 8));
    put(ram, 0x4148c8, 0x3f800000);
    const double epsilon = 0.00001;
    memcpy(ram + 0x4149e8, &epsilon, 8);

    switch (mode) {
    case BLEND: {
        // Two matrices in the caller frame, a distinct output or a
        // deliberate alias, and the original pose-stack scratch space.
        unsigned out = n % 37 ? sp + 256 : sp + 112;
        unsigned saved = n % 173 ? 0x950480 - (n % 7) * 64 : 0x9501c0;
        if (n % 5) put(ram, sp - 20, 0);
        put(ram, 0xd52688, saved + 64);
        put(ram, sp + 4, out);
        put(ram, sp + 8, sp + 176);
        put(ram, sp + 12, n % 43 ? 0x3f000000 : seed);
        memcpy(ram + sp + 112, ram + DATA + 80, 128);
        put(g_regs, 0, 0);
        put(g_regs, 20, n % 113 ? sp + 112 : sp + 120);
        if (!(n % 19)) memcpy(ram + sp + 176, ram + sp + 112, 64);
        break;
    }
    case SAVE:
        // Include a null source, a source overwritten by the save, and
        // overlap between the matrix stack and a guest stack spill.
        if (n % 47 == 0) d = sp - 64;
        if (n % 7 == 0) a = d;
        if (n % 13 == 0) d = MATRIX + 16;
        put(ram, 0xd52688, d + 64);
        put(ram, sp + 4, n % 5 == 0 ? 0 : a);
        break;
    case THREE_POINTS:
        memcpy(ram + MATRIX, ram + DATA, 64);
        if (n % 17 == 0) d = MATRIX + 16;
        put(g_regs, 0, n % 5 ? 3 : n % 7 + 1);
        put(g_regs, 8, d);
        put(ram, sp + 4, a);
        break;
    case SLOT:
        put(g_regs, 40, n % 107 == 0);
        put(ram, 0x977108, n % 101 ? (n % 113 ? 42 : 2047) : 2048);
        memset(ram + 0x957100 + 2047 * 64, n, 64);
        memset(ram + 0x957100 + 41 * 64, n, 192);
        if (n % 103 == 0) a = 0;
        if (n % 29 == 0) a = 0x957100 + 42 * 64 + 4;
        if (n % 131 == 0) a = sp - 12;
        if (n % 59 == 0) a = DATA + 368;
        put(g_regs, 0, a);
        break;
    case ROTATE_X: case ROTATE_Y: case ROTATE_Z:
    case TICKS_X: case TICKS_Y: case TICKS_Z: {
        uint32_t angle;
        memcpy(&angle, ram + DATA, 4);
        put(ram, 0x41495c, 0x38c90fdb);
        if (mode >= TICKS_X) angle = n % 31 ? seed & 65535 : seed;
        else if (n % 29 == 0) angle = seed;
        put(ram, sp + 4, angle);
        memcpy(ram + MATRIX, ram + DATA + 16, 64);
        break;
    }
    case MIDPOINT:
        put(ram, 0x41494c, 0xbf800000);
        put(ram, 0x4148c0, 0x3f000000);
        memcpy(ram + 0x42d330, ram + DATA, 16);
        if (n % 113 == 0) put(ram, 0x42d330, n | 0x7f800000);
        if (n % 71 == 0) a = MATRIX;
        if (n % 97 == 0) b = MATRIX;
        if (n % 79 == 0) d = MATRIX + 16;
        put(ram, sp + 4, d);
        put(ram, sp + 8, a);
        put(ram, sp + 12, b);
        put(ram, sp + 16, n % 43 ? 0x3e800000 : seed);
        put(g_regs, 0, 0);
        put(g_regs, 8, n % 41 ? DATA + 32 : MATRIX + 8);
        break;
    case NORMAL:
        put(ram, 0x404340, n % 7 ? 0x7fffffff : ~0u);
        put(ram, 0x404344, n % 13 ? 0 : ~0u);
        put(ram, sp + 4, d);
        put(ram, sp + 8, n % 5 ? DATA + 208 : d);
        put(ram, sp + 12, n % 23 ? DATA + 320 : d + 4);
        put(ram, sp + 16, a);
        put(ram, sp + 20, b);
        put(ram, sp + 24, DATA + 40);
        break;
    case ROTATE:
        put(g_regs, 0, a);
        put(g_regs, 4, b);
        put(ram, sp + 4, d);
        break;
    case LENGTH:
        put(ram, sp + 4, a);
        break;
    case TRANSFORM:
        put(ram, sp + 4, d);
        put(ram, sp + 8, a);
        put(ram, sp + 12, b);
        break;
    default:
        put(g_regs, 4, d);
        put(g_regs, 8, a);
    }
}

static void capture(struct snapshot *s, unsigned sp) {
    memcpy(s->reg, g_regs, sizeof s->reg);
    memcpy(s->memory, ram + DATA, sizeof s->memory);
    memcpy(s->frame, ram + sp - 112, sizeof s->frame);
    memcpy(s->scratch, ram + MATRIX, sizeof s->scratch);
    memcpy(s->stack_top, ram + 0xd52688, sizeof s->stack_top);
    memcpy(s->axis, ram + 0x42d330, sizeof s->axis);
    memcpy(s->counter, ram + 0x977108, sizeof s->counter);
    memcpy(s->last, ram + 0x957100 + 2047 * 64, sizeof s->last);
    memcpy(s->slots, ram + 0x957100 + 41 * 64, sizeof s->slots);
    s->polls = ngb_guest_polls;
    s->entries = ngb_reg_entries;
    memcpy(s->history, ngb_reg_recent, sizeof s->history);
    s->va = ngb_reg_current_va;
}

int main(void) {
    for (unsigned i = 8; i < sizeof ram / 4096; ++i) {
        ngb_fast_page_bytes[i] = ngb_fast_page_bytes[i | 0x80000] = 4096;
        pages[i] = ram + (i << 12);
        ends[i] = 4093 + (i << 12);
        ends[i | 0x80000] = ends[i] | 0x80000000u;
    }
    static struct snapshot shots[2];
    for (unsigned mode = 0; mode < sizeof tests / sizeof tests[0]; ++mode) {
        static const int rounds[] = {FE_TONEAREST, FE_TOWARDZERO, FE_DOWNWARD, FE_UPWARD};
        fallbacks = 0;
        const unsigned trials = mode >= MIDPOINT ? 160000 : 40000;
        for (unsigned n = 0; n < trials; ++n) {
            if (n % 40000 == 0 && fesetround(rounds[n / 40000])) abort();
            unsigned sp = n % 89 == 0 ? 0x1010004 : 0x1010300 + (n & (mode >= MIDPOINT ? 15 : 7));
            if (mode == BLEND && n % 11 && n % 89) sp = 0x1010300;
            int flags[2];
            for (unsigned j = 0; j < 2; ++j) {
                set_input(mode, n, sp);
                feclearexcept(FE_ALL_EXCEPT);
                call_bounds(tests[mode].entry[j], ram, ends);
                flags[j] = fetestexcept(FE_ALL_EXCEPT);
                capture(&shots[j], sp);
            }
            if (mode >= MIDPOINT && flags[0] != flags[1]) {
                fprintf(stderr, "%s trial %u flags %x != %x\n", tests[mode].name, n, flags[0], flags[1]);
                return 1;
            }
            if (memcmp(shots, shots + 1, sizeof *shots)) {
                const uint8_t *a = (const uint8_t *)&shots[0], *b = (const uint8_t *)&shots[1];
                size_t at = 0;
                while (a[at] == b[at]) ++at;
                fprintf(stderr, "%s trial %u offset %zu: %02x != %02x\n",
                        tests[mode].name, n, at, a[at], b[at]);
                return 1;
            }
        }
        if (mode >= MIDPOINT) {
            if (!fallbacks || fallbacks == trials) abort();
            printf("%s fast %u, fallback %u\n", tests[mode].name, trials - fallbacks, fallbacks);
        }
        printf("%s passed %u cases\n", tests[mode].name, trials);
    }
}
