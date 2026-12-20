#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* These values have the layout consumed by the retained game objects. */
_Alignas(16) uint8_t g_regs[512];
static _Alignas(16) uint8_t ram[0x1040000];
uint16_t ngb_fast_page_bytes[1 << 20];
static uint32_t page_ends[1 << 20];
uint32_t ngb_pending_dpcs, ngb_poll_mask = UINT32_MAX;
uint64_t ngb_guest_polls;
void reference_bounds(void), native_bounds(void);
void call_bounds(void (*entry)(void), void *base, void *pages);

static uint32_t random_state;
static uint32_t next_random(void) {
    random_state = random_state * 1664525u + 1013904223u;
    return random_state;
}

static void word(uint32_t address, uint32_t value) {
    memcpy(ram + (address & 0x7fffffffu), &value, sizeof value);
}

static void scalar(uint32_t address, float value) {
    memcpy(ram + (address & 0x7fffffffu), &value, sizeof value);
}

static void reset(unsigned trial) {
    uint32_t stack = 0x1000814, matrix = trial % 17 ? 0xa1000 : stack + 0x30;
    uint32_t sphere = 0xa2000 + (trial % 11 == 0 ? 4092 : 0);
    uint32_t depth = trial % 9 ? 0x1001030 : 0, top = trial % 8;
    uint16_t control = trial % 2 ? 0x37f : 0x7f;
    random_state = trial + 943;
    for (unsigned i = 0; i < sizeof g_regs; ++i) g_regs[i] = next_random();
    memset(ram + 0xfff000, 0x55, 0x4000);
    if (trial % 19 == 0) matrix |= 0x80000000u;
    for (unsigned i = 0; i < 16; ++i) {
        const float identity = i % 5 == 0 ? 1.f : 0.f;
        scalar(matrix + 4*i, identity + ((int)(next_random() % 21) - 10) * .025f);
        scalar(0x977ce0 + 4*i, identity + ((int)(next_random() % 17) - 8) * .02f);
        scalar(0x977d20 + 4*i, identity);
    }
    for (unsigned i = 0; i < 3; ++i)
        scalar(sphere + 4*i, ((int)(next_random() % 123) - 60) * .1f);
    scalar(sphere + 12, trial % 8 ? (float)(next_random() % 20) * .2f : -1.f);
    if (trial % 47 == 0) word(matrix + 8, 0x7fc12345);
    if (trial % 53 == 0) word(sphere + 4, 0x7f800000);
    if (trial % 59 == 0) word(matrix + 20, 0x80000000);
    scalar(0x977e30, 1.15f + (float)(trial % 7) * .07f);
    scalar(0x977e34, -2.f);
    scalar(0x977e38, 30.f);
    scalar(0x4148c0, .5f);
    scalar(0x4148c8, 1.f);
    scalar(0x41494c, -1.f);
    word(stack + 4, matrix);
    word(stack + 8, sphere);
    memcpy(g_regs + 8, &depth, sizeof depth);
    memcpy(g_regs + 12, &stack, sizeof stack);
    memcpy(g_regs + 44, &top, sizeof top);
    memcpy(g_regs + 52, &control, sizeof control);
    ngb_guest_polls = 0;
}

int main(void) {
    uint8_t registers[sizeof g_regs], stack[8192];
    for (uint32_t page = 0; page < (1u << 20); ++page) {
        uint32_t base = page << 12;
        if ((base & 0x7fffffffu) >= sizeof ram) continue;
        page_ends[page] = base + 4093;
        ngb_fast_page_bytes[page] = 4096;
    }
    for (unsigned trial = 0; trial < 10000; ++trial) {
        reset(trial);
        call_bounds(reference_bounds, ram, page_ends);
        memcpy(registers, g_regs, sizeof registers);
        memcpy(stack, ram + 0x1000000, sizeof stack);
        uint64_t polls = ngb_guest_polls;
        reset(trial);
        call_bounds(native_bounds, ram, page_ends);
        if (memcmp(registers, g_regs, sizeof registers) || memcmp(stack, ram + 0x1000000, sizeof stack) ||
            ngb_guest_polls != polls) {
            fprintf(stderr, "Model bounds differed from the original at trial %u\n", trial);
            return 1;
        }
    }
    puts("Model bounds: 10000 original/native calls matched registers, visibility, depth, scratch and polls");
}
