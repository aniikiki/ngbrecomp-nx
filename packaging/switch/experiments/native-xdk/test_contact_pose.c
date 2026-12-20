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
static uint8_t *pages[16384];
uint8_t **ngb_guest_banks[64] = {[0] = pages, [32] = pages};

typedef void (*Call)(void);
void call_bounds(Call, void *, void *);
extern void original(void), candidate(void);
void ngb_checkpoint(unsigned va) { abort(); }
void *ngb_gate_ngb_guest_high_vector(unsigned address) { return NULL; }

static void put(void *base, unsigned offset, uint32_t value) {
    memcpy((uint8_t *)base + offset, &value, 4);
}

// A skipped check or a check issued one row late may still leave the same
// final ticket. Compare each delivery and its guest frame as well.
typedef struct {
    uint64_t ticket;
    uint32_t sp, row;
} Delivery;
Delivery *next_delivery, *delivery_end;

typedef struct {
    Delivery events[256];
    unsigned delivered;
    unsigned char g[512], stack[512], rows[128], pos[16], aux[88];
    uint32_t ring[32], va, distance, fps;
    uint64_t tickets, entries;
} State;

static __attribute__((noinline)) void run(unsigned n, Call fn, State *s, int stress) {
    unsigned sp = n % 17 ? 0x1010c10 + (n & 15) : 0x1010090;
    unsigned desc = n % 19 ? 0x1021540 : 0x1021ff0;
    unsigned count = n % 7 + 1;
    if (stress) {
        // Sometimes the last descriptor byte is on the following page.
        desc = n % 3 ? 0x1021540 : 0x1022000 - (36 + (n / 3) % 6);
        count = n % 13 + 1;
    }
    unsigned actor = 0x4b4e50 + (n & 255) * 0x2800;
    unsigned bone = n % 41 ? n % 30 : 32;
    memset(g_regs, n, 512);
    memset(ngb_reg_recent, n, sizeof ngb_reg_recent);
    memset(ram + sp - 480, 0x66, 512);
    memset(ram + 0x7a6450, 0x65, 32);
    memset(ram + 0x7a4760, 0x66, 32);
    memset(ram + 0x7a6870, n, 24);
    memset(ram + 0x950180, n, 64);
    memset(ram + desc, 0, 64);
    put(ram, 0x7a6870, 1);
    put(ram, 0x4148c8, 0x3f800000);
    put(ram, 0xbbba28, count);
    put(ram, 0xdb67c0, n);
    put(ram, desc, 0x1032000);
    put(ram, desc + 4, n % 3 == 0);
    ram[desc + 0x24] = 2;
    ram[desc + 0x25] = n & 255;
    ram[desc + 0x26] = stress ? n & 1 : 1;
    put(ram, 0x4149c4, 0x3d800000);
    for (unsigned i = 0; i < 3; ++i) put(ram, 0x1032000 + i * 4, 0x3f000000);
    put(ram, 0x103200c, 0x3f800000);
    for (unsigned j = 0; j < count; ++j) {
        unsigned box = 0x10640a0 + 96 * j;
        for (unsigned i = 0; i < 3; ++i) {
            put(ram, box + 16 + 4 * i, i == n % 3 ? (n & 1 ? 0x62800000 : 0xe2800000) : 0xd1800000);
            put(ram, box + 32 + 4 * i, 0x52000000);
            // A signalling NaN or overflow on an axis never reached must
            // not produce a spurious floating point exception.
            if (i > n % 3 && !(n % 11)) put(ram, box + 16 + 4 * i, 0x7fa01234u);
            if (i > n % 3 && !(n % 17)) {
                put(ram, box + 16 + 4 * i, 0x7f7fffff);
                put(ram, box + 32 + 4 * i, 0x7f7fffff);
            }
        }
        put(ram, 0x7a79c0 + 8 * j, box | 0x80000000u);
        put(ram, 0x7a79c4 + 8 * j, bone + ((n & 255) << 16));
    }
    const unsigned inputs[] = {actor, actor + 0x8c0, actor + (3 + bone) * 64, 0x950140};
    uint32_t seed = n;
    for (unsigned j = 0; j < 4; ++j) {
        for (unsigned k = 0; k < 16; ++k) {
            seed = seed * 1664525 + 1013904223;
            float v = (int32_t)seed / 268435456.f;
            if (!(n % 13)) v = k % 5 == 0;
            if (!(n % 23)) v = -0.f;
            memcpy(ram + inputs[j] + k * 4, &v, 4);
            if (!(n % 43)) put(ram, inputs[j] + k * 4, 0xbdf12345);
        }
    }
    if (stress) {
        // Adjacent records can use different bones. Bone 32 aliases the
        // actor position and forces the original path in the middle of a run.
        for (unsigned j = 1; j < count; ++j) {
            unsigned index = (bone + j) % 30;
            if (j == count / 2 && !(n % 5)) index = 32;
            put(ram, 0x7a79c4 + 8 * j, index | ((n & 255) << 16));
            if (index != 32) {
                for (unsigned lane = 0; lane < 16; ++lane) {
                    seed = seed * 1664525 + 1013904223;
                    put(ram, actor + (3 + index) * 64 + lane * 4, (seed & 0x807fffffu) | 0x3f000000);
                }
            }
        }
        static const uint32_t values[] = {
            0, 0x80000000, 1, 0x80000001, 0x007fffff, 0x00800000,
            0x7f7fffff, 0xff7fffff, 0x7f800000, 0xff800000, 0x7fa01234, 0xffc00432
        };
        unsigned probe = n / 16;
        put(ram, inputs[probe / 12 % 3] + 4 * (probe / 36 % 16), values[probe % 12]);
    }
    put(g_regs, 0, desc | (n % 11 ? 0 : 0x80000000u));
    put(g_regs, 12, sp);
    ngb_reg_entries = n + 48;
    ngb_guest_polls = n;
    ngb_poll_mask = n % 19 ? 63 : 3;
    ngb_pending_dpcs = !(n % 73);
    ngb_reg_current_va = 0;

    if (stress) {
        ngb_poll_mask = n % 61 ? (1u << ((n / 59) % 12)) - 1u : 69;
        if (!(n % 31)) ngb_guest_polls = UINT64_MAX - n % 19;
    }
    next_delivery = s->events;
    delivery_end = s->events + sizeof s->events / sizeof s->events[0];
    __asm__ volatile("msr fpsr,xzr; isb" ::: "memory");
    call_bounds(fn, ram, ends);
    uint64_t fpsr;
    __asm__ volatile("mrs %0,fpsr" : "=r"(fpsr) :: "memory");
    s->fps = fpsr;
    s->delivered = next_delivery - s->events;
    memcpy(s->g, g_regs, 512);
    memcpy(s->ring, ngb_reg_recent, sizeof s->ring);
    memcpy(s->stack, ram + sp - 480, 512);
    memcpy(s->rows, ram + 0x950140, 128);
    memcpy(s->pos, ram + actor + 0x8c0, 16);
    memcpy(s->aux, ram + 0x7a6450, 32);
    memcpy(s->aux + 32, ram + 0x7a4760, 32);
    memcpy(s->aux + 64, ram + 0x7a6870, 24);
    memcpy(&s->distance, ram + 0xdb67c0, 4);
    s->tickets = ngb_guest_polls;
    s->entries = ngb_reg_entries;
    s->va = ngb_reg_current_va;
}

int main(void) {
    for (unsigned i = 8; i < sizeof ram / 4096; ++i) {
        ngb_fast_page_bytes[i] = ngb_fast_page_bytes[i | 0x80000] = 4096;
        pages[i] = ram + (i << 12);
        ends[i] = 4093 + (i << 12);
        ends[i | 0x80000] = ends[i] | 0x80000000u;
    }
    State a = {0}, b = {0};
    uint64_t saved;
    __asm__ volatile("mrs %0,fpcr" : "=r"(saved));
    for (unsigned n = 0; n < 140000 + 147456; ++n) {
        int stress = n >= 140000;
        // Generate both sets of floating-point inputs in the same mode.
        if (stress) {
            uint64_t mode = (n & 15u) << 22;
            __asm__ volatile("msr fpcr,%0; isb" :: "r"(mode) : "memory");
        }
        run(n, original, &a, stress);
        run(n, candidate, &b, stress);
        if (memcmp(&a, &b, sizeof a)) {
            fprintf(stderr, "Contact pose mismatch at trial %u\n", n);
            return 1;
        }
    }
    __asm__ volatile("msr fpcr,%0; isb" :: "r"(saved) : "memory");
    puts("Contact poses matched 140000 trials and 147456 boundary trials with poll checks");
    return 0;
}
