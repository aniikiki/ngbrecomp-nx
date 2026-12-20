#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

extern uint8_t g_regs[512];
extern uint64_t ngb_reg_entries, ngb_guest_polls;
extern uint32_t ngb_reg_recent[32], ngb_reg_current_va, ngb_poll_mask, ngb_pending_dpcs;
uint16_t ngb_fast_page_bytes[1 << 20];
static uint32_t ends[1 << 20];
static uint8_t ram[0x1100000] __attribute__((aligned(64)));
uint8_t *ngb_fast_ram = ram;

typedef void (*Call)(void);
void call_bounds(Call, void *, void *);
void ngb_checkpoint(unsigned va) { (void)va; abort(); }
extern void ngb_original_channel(void), ngb_reg_sub_00336360(void);
extern void ngb_original_decoder(void), ngb_reg_sub_003433F0(void);

static unsigned sp, src, left, right, base, trial;
static uint32_t seed;
static uint32_t next_word(void) { return seed = seed * 1664525u + 1013904223u; }
static void put(void *p, unsigned off, uint32_t v) { memcpy((uint8_t *)p + off, &v, 4); }

struct State {
    uint32_t recent[32], va, mask, pending;
    uint64_t polls, entries, count, hash;
    uint8_t regs[512], stack[192], first[4600], second[384], history[32], input[2300];
};
static struct State result;
__asm__(".text\n.global ngb_gate_ngb_poll_due\nngb_gate_ngb_poll_due:\n"
        " mov w0,w19\n mov w1,w20\n mov w2,w21\n mov w3,w22\n"
        " mov w4,w23\n mov w5,w24\n mov w6,w25\n b record_poll\n");

void record_poll(uint32_t a, uint32_t c, uint32_t d, uint32_t st, uint32_t b, uint32_t si, uint32_t di) {
    uint64_t hash = ngb_guest_polls;
    const uint32_t regs[] = {a, c, d, st, b, si, di};
    for (unsigned i = 0; i < 7; ++i) hash = hash * 1711 + regs[i];
    for (unsigned i = 0; i < 104; ++i) hash = hash * 131 + ram[st + i];
    for (unsigned i = 0; i < 32; ++i) hash = hash * 131 + ram[left + i] + 3 * ram[right + i];
    result.hash = result.hash * 173 + hash;
    // A callback can clear the queue, change the poll interval or edit input.
    if (++result.count == 2) ngb_pending_dpcs = 0;
    if (result.count == 3 && trial % 17 == 0) ngb_poll_mask = 63;
    if (result.count == 4 && trial % 7 == 0) ram[src + 64] ^= 0x5e;
}

static void setup(unsigned n, int decoder) {
    seed = n + 97800;
    memset(&result, 0, sizeof result);
    sp = 0x1020200 + (n % 23 == 0 ? n & 3 : n % 19 ? 0 : 0xdf0);
    src = 0x1040000 + (n % 21 ? 1024 : 4084);
    base = 0x1030400;
    left = 0x1050000 + (n % 31 == 0 ? 4089 : 500 + n % 4);
    right = n % 73 ? 0x1060220 : left + 8;
    for (unsigned i = 0; i < sizeof g_regs; i += 4) put(g_regs, i, next_word());
    for (unsigned i = 0; i < 2400; i += 4) put(ram, sp - 96 + i, next_word());
    for (unsigned i = 0; i < 32; i += 4) put(ram, base + i, next_word());
    for (unsigned i = 0; i < 2300; i += 4) put(ram, src + i, next_word());
    memset(ram + left - 4, n, 4604);
    memset(ram + right, n, 384);
    if (decoder) {
        for (int i = 0; i < 6; ++i) {
            ram[src + i * 36] &= 0x7f;
            ram[src + i * 36 + 18] &= 0x7f;
        }
        if (n % 27 == 0) ram[src + n % 5 * 36 + (n & 1 ? 0 : 18)] |= 0x80;
        for (int i = 0; i < 16; ++i)
            put(ram, 0x3e5ac8 + i * 4, n % 11 ? (uint32_t)(i < 8 ? i : i - 16) : next_word());
        put(ram, sp + 4, src | (n % 5 ? 0 : 0x80000000u));
        put(ram, sp + 8, n % 12 + 1);
        put(ram, sp + 12, left);
        put(ram, sp + 16, base);
        put(ram, sp + 20, right);
        put(ram, sp + 24, base + 4);
        put(ram, sp + 28, next_word());
        put(ram, sp + 32, next_word());
        put(ram, sp + 36, base + 8);
        put(ram, sp + 40, next_word());
        put(ram, sp + 44, next_word());
    } else {
        unsigned len = n % 4 == 0 ? n % 260 : n % 4400;
        unsigned input = src;
        if (n % 19 == 0) input = left + 4;
        if (n % 29 == 0) input = left - 4;
        if (n % 101 == 0) input = sp - 4;
        put(ram, sp + 4, left | ((n & 8) ? 0x80000000u : 0));
        put(ram, sp + 8, input | ((n & 16) ? 0x80000000u : 0));
        put(ram, sp + 12, n % 139 == 0 ? ~0u : len);
    }
    put(g_regs, 12, sp);
    ngb_reg_entries = n + 81;
    ngb_guest_polls = n % 89 ? n : UINT64_MAX - 50;
    ngb_reg_current_va = 0;
    memset(ngb_reg_recent, n, 128);
    unsigned masks[] = {0, 1, 3, 7, 15, 63, 127, 255, 511, ~0u, 14, 69};
    ngb_poll_mask = n % 2 ? masks[n / 2 % 12] : decoder ? 63 : 16383;
    ngb_pending_dpcs = n % 59 == 0;
}

static void run(int decoder, Call fn) {
    setup(trial, decoder);
    call_bounds(fn, ram, ends);
    memcpy(result.recent, ngb_reg_recent, 128);
    result.va = ngb_reg_current_va;
    result.polls = ngb_guest_polls;
    result.mask = ngb_poll_mask;
    result.pending = ngb_pending_dpcs;
    result.entries = ngb_reg_entries;
    memcpy(result.regs, g_regs, 512);
    memcpy(result.stack, ram + sp - 96, sizeof result.stack);
    memcpy(result.first, ram + left, sizeof result.first);
    memcpy(result.second, ram + right, sizeof result.second);
    memcpy(result.history, ram + base, sizeof result.history);
    memcpy(result.input, ram + src, sizeof result.input);
}

int main(void) {
    for (unsigned i = 8; i < sizeof(ram) / 4096; ++i) {
        ngb_fast_page_bytes[i] = ngb_fast_page_bytes[i | 0x80000] = 4096;
        ends[i] = 4093 + (i << 12);
        ends[i | 0x80000] = ends[i] | 0x80000000u;
    }
    for (int decoder = 0; decoder <= 1; ++decoder) {
        for (trial = 0; trial < (decoder ? 40000 : 20000); ++trial) {
            run(decoder, decoder ? ngb_original_decoder : ngb_original_channel);
            struct State reference = result;
            run(decoder, decoder ? ngb_reg_sub_003433F0 : ngb_reg_sub_00336360);
            if (memcmp(&result, &reference, sizeof result)) {
                unsigned off = 0;
                while (((uint8_t *)&result)[off] == ((uint8_t *)&reference)[off]) ++off;
                fprintf(stderr, "decoder %d trial %u byte %u differs\n", decoder, trial, off);
                return 1;
            }
        }
        printf("%s passed %u trials\n", decoder ? "decoder" : "channel", trial);
    }
}
