#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Alignas(16) uint32_t g_regs[128];
static uint8_t ram[0x300000];
uint16_t ngb_fast_page_bytes[1 << 20];
static uint32_t pages[1 << 20];
uint32_t ngb_pending_dpcs, ngb_poll_mask;
uint64_t ngb_guest_polls;
void original(void), native(void);
void call_bounds(void (*entry)(void), void *base, void *limits);

/* Every jump table slot below has a known handler. */
void recomp_lookup_kernel(void) { abort(); }
void recomp_lookup_manual(void) { abort(); }
void recomp_lookup(void) { abort(); }
void recomp_icall_fail_log(void) { abort(); }
void ngb_gate_indirect(void) { abort(); }
void ngb_guest_block_poll(void) { abort(); }

struct Result {
    uint32_t state[128];
    uint8_t stack[128];
    uint64_t ticket;
    unsigned count;
    struct { uint64_t ticket; uint32_t ecx, edx; } polls[768];
};
static struct Result result;

__asm__(".text\n.global ngb_gate_ngb_poll_due\nngb_gate_ngb_poll_due:\n"
        "mov w0,w20\nmov w1,w21\nb observe_poll\n");
void observe_poll(uint32_t ecx, uint32_t edx) {
    unsigned i = result.count++;
    if (i >= sizeof result.polls / sizeof *result.polls) abort();
    result.polls[i].ticket = ngb_guest_polls;
    result.polls[i].ecx = ecx;
    result.polls[i].edx = edx;
    if (i == 1) ngb_pending_dpcs = 0;
}

static uint32_t rng;
static uint32_t next_random(void) {
    return rng = rng * 1664525u + 1013904223u;
}
static void store(uint32_t address, uint32_t value) {
    memcpy(ram + (address & 0x7fffffffu), &value, 4);
}

static void evaluate(unsigned trial, void (*entry)(void)) {
    enum { stack = 0x2fff20 };
    static const uint32_t masks[] = {0, 1, 3, 7, 15, 31, 127, 511, 1023, 0xffff,
                                     0x80000001u, 26, 13, UINT32_MAX};
    rng = trial + 721;
    memset(&result, 0, sizeof result);
    for (unsigned j = 0; j < 128; j++) g_regs[j] = next_random();
    g_regs[3] = stack;
    memset(ram + stack - 64, 0x5d, 128);
    uint32_t start = 0x210000 + next_random() % 4096;
    if (trial % 3 == 0) start |= 0x80000000u;
    store(stack - 12, 0);
    store(stack + 4, 0x10000);
    store(stack + 8, start);
    store(stack + 12, stack + 36);
    store(0x126d8, 0x1b000);
    store(0x1b018, 0);
    unsigned words = next_random() % 240;
    for (unsigned j = 0; j < words; j++) {
        if (j + 3 < words && next_random() % 19 == 0) {
            store(start + 4*j, 0x90000001u + next_random() % 12);
            store(start + 4*++j, trial % 9 ? next_random() % 100 : 0);
            store(start + 4*++j, trial % 9 ? 0xfffff : 0);
            store(start + 4*++j, 0x1342);
        } else {
            uint32_t word = next_random() % 5 == 0 ? 0x9000000eu : next_random() & 0x7fffffffu;
            store(start + 4*j, word);
        }
    }
    store(start + 4*words, 0x9000000du);
    if (trial % 5 == 0) store(start, 0x9000000du);
    ngb_poll_mask = masks[trial % (sizeof masks / sizeof *masks)];
    ngb_pending_dpcs = trial % 23 == 0;
    ngb_guest_polls = trial % 4 ? next_random() : UINT64_MAX - next_random() % 64;
    unsigned k = start >> 12;
    pages[k] = trial % 11 ? ((k + 1) << 12) - 3 : 0;
    call_bounds(entry, ram, pages);
    memcpy(result.state, g_regs, sizeof g_regs);
    memcpy(result.stack, ram + stack - 64, sizeof result.stack);
    result.ticket = ngb_guest_polls;
}

int main(void) {
    for (unsigned k = 0; k < 1u << 20; k++) {
        if ((k & 0x7ffff) >= 0x300) continue;
        ngb_fast_page_bytes[k] = 4096;
        pages[k] = ((k + 1) << 12) - 3;
    }
    const uint32_t handlers[] = {0x149d0b, 0x149f5c, 0x14a19e};
    for (unsigned j = 0; j < 12; j++) store(0x14a3a0 + 4*j, handlers[j / 4]);
    for (unsigned trial = 0; trial < 45000; trial++) {
        evaluate(trial, original);
        struct Result want = result;
        evaluate(trial, native);
        if (memcmp(&result, &want, sizeof result)) {
            fprintf(stderr, "actor scan mismatch on trial %u\n", trial);
            return 1;
        }
    }
    puts("actor scan matched the retained guest on 45000 trials");
}
