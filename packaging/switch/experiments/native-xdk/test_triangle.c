#include <fenv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern unsigned char g_regs[512];
extern uint64_t ngb_reg_entries, ngb_guest_polls;
extern uint32_t ngb_reg_recent[32], ngb_reg_current_va, ngb_poll_mask, ngb_pending_dpcs;
uint16_t ngb_fast_page_bytes[1 << 20];
static uint32_t ends[1 << 20];
static unsigned char ram[0x1100000] __attribute__((aligned(64)));

typedef void (*Call)(void);
void call_bounds(Call, void *, void *);
extern void ngb_original_triangle(void), ngb_reg_sub_00142910(void);
void ngb_checkpoint(unsigned va) { abort(); }

static const uint32_t scratch[] = {0xdb67c0, 0xdb6880, 0x7a3550, 0x7a6000, 0x7cd3d0, 0x7c3070};
static unsigned sp, face, point, vertices, plane;
static uint32_t seed;

static uint32_t next(void) { return seed = seed * 1664525u + 1013904223u; }

static void put(void *p, unsigned offset, unsigned value) {
    memcpy((unsigned char *)p + (offset & 0x7fffffffu), &value, 4);
}

static void fill(unsigned addr, float value) {
    memcpy(ram + (addr & 0x7fffffffu), &value, 4);
}

static void setup(unsigned n) {
    seed = n + 2190;
    memset(g_regs, n, 512);
    memset(ngb_reg_recent, n, sizeof ngb_reg_recent);
    sp = n % 79 ? 0x1010c20 + (n & 15) : 0x1010044;
    face = n % 43 ? sp + 20 : 0x1023044;
    point = sp + (n % 41 ? 76 : 48);
    vertices = n % 37 ? 0x81064200 : 0x1064ff9;
    plane = n % 31 ? 0x81022300 : vertices;
    if (!(n % 67)) plane = 0x1029ff9;
    if (!(n % 61)) vertices = sp - 160;
    if (!(n % 89)) face = 0x902040;
    memset(ram + sp - 192, n, 320);
    put(g_regs, 12, sp);
    put(g_regs, 4, face);
    put(g_regs, 24, point);
    put(g_regs, 0, next() & (n & 1 ? ~0u : ~255u));
    put(g_regs, 44, n % 8);
    put(g_regs, 52, n % 5 ? 0x37f : 0x7f);
    put(ram, sp + 4, plane);
    for (unsigned i = 0; i < 3; ++i) put(ram, face + 4 * i, vertices + 16 * i);
    for (unsigned j = 0; j < 4; ++j) {
        for (unsigned i = 0; i < 3; ++i) {
            float v = (int32_t)next() / 1073741824.f;
            if (!(n % 13)) v = 0;
            if (!(n % 29)) v = j == i;
            fill(vertices + 16 * i + 4 * j, v);
        }
        float a = (int32_t)next() / 1073741824.f;
        float b = (int32_t)next() / 1073741824.f;
        if (!(n % 17)) b = j == 1;
        if (!(n % 53)) a = -0.f;
        fill(point + 4 * j, j == 3 && n % 7 ? a * 2.5f : a);
        fill(plane + 4 * j, b);
    }
    if (!(n % 97)) put(ram, point, 0x7f800000u);
    if (!(n % 101)) put(ram, point + 4, 0x7fc01234u);
    if (!(n % 103)) put(ram, plane, 0x7fc04567u);
    if (!(n % 109)) put(ram, vertices + 8, 0x80000001u);
    if (!(n % 127)) put(ram, point + 12, 0x7f7fffff);
    fill(0x4148c8, 1.f);
    fill(0x41494c, -1.f);
    for (unsigned i = 0; i < 6; ++i) memset(ram + scratch[i], n, 16);
    ngb_guest_polls = n;
    ngb_reg_entries = 64 + n;
    ngb_reg_current_va = 0;
    ngb_pending_dpcs = !(n % 83);
    ngb_poll_mask = n % 73 ? 63 : 3;
}

typedef struct {
    uint8_t regs[512], stack[320], inputs[64], position[16], normal[16], output[6][16];
    uint32_t recent[32], address, exceptions;
    uint64_t polls, entries;
} Result;

static void run(Call f, unsigned n, Result *result) {
    setup(n);
    feclearexcept(FE_ALL_EXCEPT);
    call_bounds(f, ram, ends);
    result->exceptions = fetestexcept(FE_ALL_EXCEPT);
    memcpy(result->regs, g_regs, 512);
    memcpy(result->stack, ram + sp - 192, 320);
    memcpy(result->inputs, ram + (vertices & 0x7fffffffu), 64);
    memcpy(result->normal, ram + (plane & 0x7fffffffu), 16);
    memcpy(result->position, ram + point, 16);
    for (unsigned i = 0; i < 6; ++i) memcpy(result->output[i], ram + scratch[i], 16);
    memcpy(result->recent, ngb_reg_recent, sizeof result->recent);
    result->address = ngb_reg_current_va;
    result->polls = ngb_guest_polls;
    result->entries = ngb_reg_entries;
}

int main(void) {
    for (unsigned i = 8; i < sizeof ram / 4096; ++i) {
        ngb_fast_page_bytes[i] = ngb_fast_page_bytes[i | 0x80000] = 4096;
        ends[i] = 4093 + (i << 12);
        ends[i | 0x80000] = ends[i] | 0x80000000u;
    }
    Result a = {0}, b = {0};
    unsigned hits = 0;
    for (unsigned n = 0; n < 240000; ++n) {
        run(ngb_original_triangle, n, &a);
        run(ngb_reg_sub_00142910, n, &b);
        if (memcmp(&a, &b, sizeof a) || a.polls - n > 7) {
            fprintf(stderr, "Contact mismatch at trial %u, polls %lu vs %lu\n", n, a.polls, b.polls);
            return 1;
        }
        hits += b.regs[0] != 0;
    }
    printf("Contact path matched 240000 trials, %u hits\n", hits);
    return !hits || hits == 240000;
}
