#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern unsigned char g_regs[512];
extern uint64_t ngb_reg_entries, ngb_guest_polls;
extern uint32_t ngb_reg_recent[32], ngb_reg_current_va, ngb_poll_mask, ngb_pending_dpcs;
uint16_t ngb_fast_page_bytes[1 << 20];
static uint32_t ends[1 << 20];
static unsigned char ram[0x4200000] __attribute__((aligned(64)));

typedef void (*Call)(void);
void call_bounds(Call, void *, void *);
extern void ngb_original_box(void), ngb_reg_sub_002E4470(void);
extern void ngb_original_rule(void), ngb_reg_sub_0003B420(void);
void ngb_checkpoint(unsigned va) { abort(); }

static void put(void *base, unsigned offset, uint32_t value) {
    memcpy((unsigned char *)base + offset, &value, 4);
}

static void rule(unsigned n, unsigned stack) {
    static const unsigned targets[] = {0x3af60, 0x3af6c, 0x3af44, 0x3af52, 0x3b0c7, 0x3b0d2};
    unsigned actor = 0x500000 + (n % 37 == 0 ? 0x858 : n % 64);
    unsigned descriptor = 0x600000 + (n % 29 == 0 ? 0xffc : n % 64);
    // The first guest push saves EBX at stack - 4. The descriptor or
    // the actor index may name those bytes through either RAM alias.
    if (n % 97 == 0 && (n & 255) > 18) descriptor = stack - 6;
    if (n % 89 == 0) actor = stack - 128 - 0x2774;
    unsigned type = n % 22;
    unsigned target = targets[(n / 22) % 6];
    if (n % 4 == 2 && target != 0x3b0d2) type += 0x100;
    unsigned value = type > 255 ? 0xfe01 : (n % 13 ? n % 32767 : 0);
    memset(ram + actor + 0x2774, n % 13 ? n : 0, 125);
    put(ram, 0x3b12c + (type & 255) * 4, target);
    put(ram, descriptor + 2, type | (value << 16));
    put(g_regs, 0, n ^ 9876);
    put(g_regs, 4, actor | ((n & 0x80) ? 0x80000000u : 0));
    put(g_regs, 8, descriptor | ((n & 0x100) ? 0x80000000u : 0));
}

extern void run_actor_base(void), run_actor_fast(void), run_ten_base(void), run_ten_fast(void);

static void sequence(unsigned n, unsigned stack, int ten) {
    static const unsigned targets[] = {0x3af60, 0x3af6c, 0x3af44, 0x3af52, 0x3b0c7};
    unsigned actor = 0x4968b0 + 0xdd0 * (n % 4);
    unsigned start = (n % 13 ? 0x84100000u : 0x81008000u) + (n % 7 ? 32 * (n % 127) : 0xfc2);
    unsigned length = 1 + n % 80, group = ten ? 10 : 1 + n % 8;
    unsigned last = start + (length - 1) * 32;
    put(g_regs, 0, ten ? 0 : 123);
    put(g_regs, 4, actor);
    put(g_regs, 8, start);
    put(g_regs, 16, ten ? last : 123);
    put(g_regs, 20, start);
    put(g_regs, 24, actor);
    memset(ram + stack - 80, 0, 160);
    put(ram, stack, ten ? 0x1932ee : 0x3b265);
    put(ram, stack + 4, ten ? 0 : 0x75);
    if (!ten) {
        put(ram, stack + 20, last);
        put(ram, stack + 28, group);
    }
    memset(ram + actor + 0x2774, n & 31, 125);
    for (unsigned k = 0; k < 19; ++k) put(ram, 0x3b12c + 4 * k, targets[k % 5]);
    for (unsigned k = 0; k <= length; ++k) {
        unsigned item = (start & 0x7fffffff) + 32 * k;
        unsigned type = (n + k) % 22;
        if (ten && k && (k + n) % 13 == 0) type |= 0x8000;
        put(ram, item, k == length ? 0 : k && (n + k) % 11 == 0 ? group + 1 : group);
        // Include a real primary match partway through some runs.
        if (n % 5 && (n + k) % 23 == 0) put(ram, item + 2, 2 | ((n & 31) << 16));
        else put(ram, item + 2, type | 0x7edd0000u);
    }
    ngb_guest_polls = n % 137 ? n : UINT64_MAX - n % 12;
    ngb_reg_entries = n % 151 ? 64 + n : UINT64_MAX - 256;
    ngb_pending_dpcs = n % 17 == 0;
    ngb_poll_mask = n % 17 == 4 ? 0x15 : (1u << (n % 9)) - 1;
}

static void actors(unsigned n, unsigned stack) { sequence(n, stack, 0); }
static void tens(unsigned n, unsigned stack) { sequence(n, stack, 1); }

static void box(unsigned n, unsigned stack) {
    unsigned address = 0x9284c0 + (n % 50) * 0xd0;
    unsigned point = 0x600000 + (n % 29 == 0 ? 0xffc : n % 64);
    unsigned type = n % 8;
    memset(ram + address, 0, 208);
    put(ram, 0x4148c8, 0x3f800000);
    put(ram, address + 0xc0, n % 13 == 0 ? 5 : type % 4);
    uint32_t seed = n;
    for (unsigned k = 0; k < 12; ++k) {
        seed = seed * 1664525 + 1013904223;
        float c = n % 3 ? (k % 5 == 0) : (int32_t)seed / 268435456.f;
        memcpy(ram + address + 0x40 + k * 4, &c, 4);
        if (n % 37 == 0) put(ram, address + 0x40 + k * 4, seed);
    }
    for (unsigned k = 0; k < 3; ++k) {
        put(ram, address + 0x90 + 4 * k, 0x3f800000);
        put(ram, point + 4 * k, k == type / 2 ? (n % 2 ? 0x40000000 : 0xbf800000) : 0x3f000000);
    }
    if (n % 89 == 0) point = stack - 16;
    put(ram, stack + 4, address);
    memset(ram + stack + 8, 0, 12);
    put(g_regs, 0, point | ((n & 128) ? 0x80000000u : 0));
    put(g_regs, 4, 0x5678);
    put(g_regs, 8, 0x9abc);
}

typedef struct {
    uint8_t regs[512], frame[160];
    uint32_t history[32], va, due;
    uint64_t entries, polls;
} Snapshot;

uint32_t due;
static void compare(const char *name, void (*prepare)(unsigned, unsigned), Call original, Call fast) {
    Snapshot results[2] = {0};
    for (unsigned n = 0; n < 60000; ++n) {
        unsigned stack = n % 19 == 0 ? 0x101000a : 0x1010100 + (n & 7);
        for (unsigned j = 0; j < 2; ++j) {
            memset(g_regs, n, 512);
            memset(ngb_reg_recent, n, 128);
            memset(ram + stack - 80, 0x4f, 160);
            put(g_regs, 12, stack);
            ngb_reg_entries = 48 + n;
            ngb_guest_polls = n;
            ngb_poll_mask = n % 23 ? 63 : 3;
            ngb_pending_dpcs = n % 73 == 0;
            due = ngb_reg_current_va = 0;
            prepare(n, stack);
            call_bounds(j ? fast : original, ram, ends);
            Snapshot *s = &results[j];
            memcpy(s->regs, g_regs, sizeof s->regs);
            memcpy(s->frame, ram + stack - 80, sizeof s->frame);
            memcpy(s->history, ngb_reg_recent, sizeof s->history);
            s->va = ngb_reg_current_va;
            s->due = due;
            s->entries = ngb_reg_entries;
            s->polls = ngb_guest_polls;
        }
        if (memcmp(results, results + 1, sizeof(Snapshot))) {
            fprintf(stderr, "%s at trial %u differs from the retained guest\n", name, n);
            exit(1);
        }
    }
    printf("%s passed 60000 trials\n", name);
}

int main(void) {
    for (unsigned i = 8; i < sizeof ram / 4096; ++i) {
        ngb_fast_page_bytes[i] = ngb_fast_page_bytes[i | 0x80000] = 4096;
        ends[i] = 4093 + (i << 12);
        ends[i | 0x80000] = ends[i] | 0x80000000u;
    }
    compare("actor", rule, ngb_original_rule, ngb_reg_sub_0003B420);
    compare("actor rule loop", actors, run_actor_base, run_actor_fast);
    compare("group ten loop", tens, run_ten_base, run_ten_fast);
    compare("box", box, ngb_original_box, ngb_reg_sub_002E4470);
}
