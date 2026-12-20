#include <fenv.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern uint8_t g_regs[512];
extern uint64_t ngb_reg_entries, ngb_guest_polls;
extern unsigned ngb_reg_current_va, ngb_reg_recent[32], ngb_pending_dpcs, ngb_poll_mask;
void ngb_checkpoint(unsigned va) { (void)va; __builtin_trap(); }
void *ngb_gate_ngb_guest_high_vector(unsigned address) { (void)address; return NULL; }
void ngb_reg_sub_0036FDB8(void), __wrap_ngb_reg_sub_0036FDB8(void);
void ngb_reg_sub_00328232(void), __wrap_ngb_reg_sub_00328232(void);
void ngb_reg_sub_0037A5C5(void), __wrap_ngb_reg_sub_0037A5C5(void);
unsigned product_fallback;
void ngb_reg_sub_00317DC0(void), __wrap_ngb_reg_sub_00317DC0(void);
unsigned light_fallback;
// Use libm on both calls so a cache hit on the second call cannot hide a flag.
double ngb_light_sin(double a) { return sin(a); }
double ngb_light_cos(double a) { return cos(a); }
static _Alignas(16) uint8_t ram[0x1040000];
uint16_t ngb_fast_page_bytes[1 << 20];
static uint32_t page_ends[1 << 20];
static uint8_t *pages[16384];
uint8_t **ngb_guest_banks[64] = { [0] = pages, [32] = pages };

typedef void (*Entry)(void);
void call_bounds(Entry entry, void *base, void *limits);
void reference_00305950(void), reference_003059A0(void), reference_003066B0(void);
void native_00305950(void), native_003059A0(void), native_003066B0(void);

static void word(void *base, uint32_t offset, uint32_t value) {
    memcpy((uint8_t *)base + offset, &value, 4);
}

static const struct { uint32_t offset, bytes; } regions[] = {
    {0x950180, 96}, {0xd52688, 4}, {0x1000000, 512}, {0x1000f80, 256}, {0x1010000, 512}
};

static void reset(uint32_t trial) {
    uint32_t random = trial;
    ngb_reg_entries = 64 + trial;
    ngb_guest_polls = trial;
    ngb_poll_mask = 63;
    ngb_pending_dpcs = trial % 23 == 0;
    ngb_reg_current_va = 0;
    memset(ngb_reg_recent, 0, sizeof ngb_reg_recent);
    for (size_t i = 0; i < sizeof regions / sizeof *regions; ++i)
        for (unsigned j = 0; j < regions[i].bytes; j += 4) {
            random = random * 1664525u + 1013904223u;
            /* Cover ordinary products as well as overflows and NaN payloads. */
            uint32_t bits = random;
            if (trial & 1) {
                float value = (int32_t)random / 268435456.0f;
                memcpy(&bits, &value, sizeof bits);
            }
            word(ram, regions[i].offset + j, bits);
        }
    word(ram, 0x4148c8, 0x3f800000);
    uint32_t stack = (trial % 17 ? 0x10000c0 : 0x1001004) + (trial & 15);
    uint32_t pose = trial % 11 ? 0x1010040 : 0x1000fe0;
    uint32_t vector = 0x1010100;
    if (trial % 5 == 0) pose = 0x950180;
    if (trial % 7 == 0) vector = 0x9501ac;
    if (trial % 13 == 0) vector = stack - 8;
    if (trial & 16) pose |= 0x80000000;
    if (trial & 32) stack |= 0x80000000;
    if (trial & 64) vector |= 0x80000000;
    memset(g_regs, trial, sizeof g_regs);
    word(g_regs, 0, trial % 4);
    word(g_regs, 4, pose);
    word(g_regs, 8, vector);
    word(g_regs, 12, stack);
    word(g_regs, 44, trial % 8);
    word(g_regs, 52, 0x7f | ((trial / 8) % 16 << 8));
    double input = (int32_t)random / 4194304.0;
    if (trial % 3 == 0) input = (int)(trial % 17) - 8.5;
    if (trial % 5 == 0) input = (int)(trial % 7) - 3;
    if (trial % 11 == 0) input = -0.0;
    if (trial % 13 == 0) input = (trial & 1 ? 1 : -1) * (0x1p30 - (trial % 4) * 0.25);
    if (trial % 19 == 0) input = trial & 1 ? 0x1p-150 : -0x1p-150;
    memcpy(g_regs + 56 + (trial % 8) * 8, &input, 8);
    uint32_t sp = stack & 0x7fffffffu;
    word(ram, sp + 4, trial % 3 == 0 ? pose : trial % 3 == 1 ? 0x950180 : stack + 4);
    word(ram, sp + 8, pose);
    word(ram, sp + 12, trial % 7 ? 0x1010100 : 0x950180);
    word(ram, 0xd52688, pose - (trial % 4 > 1 ? 64 * (trial % 4 - 1) : 0));
}

static void snapshot(uint8_t *out) {
    memcpy(out, g_regs, sizeof g_regs);
    out += sizeof g_regs;
    memcpy(out, &ngb_guest_polls, 8);
    memcpy(out + 8, &ngb_reg_entries, 8);
    memcpy(out + 16, &ngb_reg_current_va, 4);
    memcpy(out + 20, ngb_reg_recent, sizeof ngb_reg_recent);
    out += 20 + sizeof ngb_reg_recent;
    for (size_t i = 0; i < sizeof regions / sizeof *regions; ++i) {
        memcpy(out, ram + regions[i].offset, regions[i].bytes);
        out += regions[i].bytes;
    }
}

static int check_light_table(void) {
    const int modes[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    const uint32_t targets[] = {0x317e3d, 0x317e54, 0x317e71, 0x317e8e};
    Entry run[] = {ngb_reg_sub_00317DC0, __wrap_ngb_reg_sub_00317DC0};
    struct {
        uint8_t state[2304], lights[996], frame[160];
        int flags;
    } out[2] = {0};
    unsigned fast[2] = {0};
    for (unsigned i = 0; i < 320000; ++i) {
        if (!(i % 40000)) fesetround(modes[(i / 40000) % 4]);
        const unsigned slot = i < 160000 ? (i >> 4) % 8 : 0;
        for (unsigned j = 0; j < 2; ++j) {
            reset(i);
            /* Exercise poll boundaries independently of the chosen light slot. */
            ngb_guest_polls = (59u * i) % 217u;
            uint32_t sp = i % 31 ? 0x1000284 + (i & 15) : 0x1001004;
            uint32_t src = 0x1012180 + ((i >> 3) & 3);
            if (!(i % 19)) src = 0x1011ff4;
            if (!(i % 23)) src = 0x9ac0a0 + slot * 124 + 8;
            if (!(i % 29)) src = sp - 12;
            word(g_regs, 0, slot);
            word(g_regs, 12, sp | (i & 256 ? 0x80000000u : 0));
            word(g_regs, 20, src | (i & 512 ? 0x80000000u : 0));
            word(g_regs, 44, (i >> 5) & 7);
            word(g_regs, 52, 0x3f | ((i >> 3) & 0xf00));
            memset(ram + 0x9ac0a0, i, sizeof out[j].lights);
            memset(ram + sp - 112, i + 1, sizeof out[j].frame);
            for (unsigned k = 0; k < 4; ++k)
                word(ram, 0x317fe8 + 4*k, targets[i % 17 ? k : 3 - k]);
            for (unsigned k = 0; k < 3; ++k) word(ram, 0x44d3a4 + 4*k, k + 3);
            word(ram, 0x414abc, 0x3e800000);
            word(ram, 0x414920, 0x437f0000);
            const float angle = 0x1.921fb6p-14f;
            memcpy(ram + 0x41495c, &angle, 4);
            uint32_t seed = i;
            for (unsigned k = 1; k < 19; ++k) {
                seed = seed * 1664525u + 1013904223u;
                uint32_t bits = seed;
                if (i % 7 && k < 7) {
                    float x = (int32_t)seed / 2147483648.0f;
                    memcpy(&bits, &x, 4);
                }
                if (i % 3 && (k == 7 || k == 8)) bits &= 65535;
                word(ram, src + 4*k, bits);
            }
            word(ram, src, (i >> 7) % 5);
            // Force slot zero in the second half. Include signed zeros,
            // ties and the neighbours of the fast conversion limits.
            if (i >= 160000) {
                static const uint32_t tests[] = {
                    0, 0x80000000, 1, 0x80000001, 0x3f000000, 0xbf000000,
                    0x3f800000, 0xbf800000, 0x3effffff, 0x3f000001, 0xbeffffff, 0xbf000001,
                    0x3f7fffff, 0x3f800001, 0xbf7fffff, 0xbf800001,
                    0x49800000, 0xc9800000, 0x49800001, 0xc9800001,
                    0x7f800000, 0x7fc00000, 0x7fa00100, 0xff800000
                };
                static const uint32_t scales[] = {
                    0, 0x80000000, 1, 0x3f800000, 0xbf800000, 0x437f0000,
                    0x43800000, 0xc3800000, 0x43800001, 0x7fc00000
                };
                for (unsigned k = 1; k <= 3; ++k) {
                    seed = seed * 1664525u + 1013904223u;
                    unsigned index = (seed >> 8) % (sizeof tests / sizeof *tests);
                    word(ram, src + 4 * k, tests[index]);
                }
                word(ram, 0x414920, scales[(i / 7) % (sizeof scales / sizeof *scales)]);
            }
            light_fallback = 0;
            feclearexcept(FE_ALL_EXCEPT);
            call_bounds(run[j], ram, page_ends);
            out[j].flags = fetestexcept(FE_ALL_EXCEPT);
            snapshot(out[j].state);
            memcpy(out[j].lights, ram + 0x9ac0a0, sizeof out[j].lights);
            memcpy(out[j].frame, ram + sp - 112, sizeof out[j].frame);
        }
        if (memcmp(out, out + 1, sizeof out[0])) {
            fprintf(stderr, "light table differed at trial %u, slot %u, flags %x/%x\n",
                    i, slot, out[0].flags, out[1].flags);
            return 1;
        }
        if (!light_fallback) ++fast[slot != 0];
    }
    fesetround(FE_TONEAREST);
    if (!fast[0] || !fast[1]) return 1;
    printf("320000 lights matched retained state and flags (%u first, %u additional fast)\n",
           fast[0], fast[1]);
    return 0;
}

static int check_projection_range(void) {
    const int modes[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    Entry run[] = {ngb_reg_sub_0037A5C5, __wrap_ngb_reg_sub_0037A5C5};
    uint8_t state[2][2304] = {0};
    const uint32_t sp = 0x10000c0, left = 0x1010040, right = 0x1010100;
    // The projection coefficient can exceed 2^30. Check both neighbours
    // of the new bounds and the extremes of addition and cancellation.
    const uint32_t edge[] = {0xce9d5b34, 187u << 23, (187u << 23) - 1, 97u << 23,
                             (187u << 23) + 1, (97u << 23) - 1, 0x7f800000, 0xffc12345};
    for (unsigned i = 0; i < 32768; ++i) {
        if (!(i % 8192)) fesetround(modes[i / 8192]);
        int flags[2];
        for (unsigned j = 0; j < 2; ++j) {
            reset(i);
            ngb_guest_polls = i & 31;
            ngb_pending_dpcs = 0;
            word(g_regs, 12, sp);
            word(g_regs, 40, 0);
            word(ram, sp + 4, i & 128 ? left : 0x1010180);
            word(ram, sp + 8, left);
            word(ram, sp + 12, right);
            uint32_t random = i;
            for (unsigned k = 0; k < 32; ++k) {
                random = random * 1664525u + 1013904223u;
                uint32_t bits = (random & 0x807fffffu) | ((97 + (random >> 23) % 90) << 23);
                if ((i & 768) == 256) bits = 187u << 23;
                if ((i & 768) == 512) bits = (97u << 23) | ((k & 1) << 31);
                word(ram, (k < 16 ? left : right) + 4 * (k % 16), bits);
            }
            word(ram, right + 56, edge[(i >> 10) & 7]);
            product_fallback = 0;
            feclearexcept(FE_ALL_EXCEPT);
            call_bounds(run[j], ram, page_ends);
            flags[j] = fetestexcept(FE_ALL_EXCEPT);
            snapshot(state[j]);
        }
        if (product_fallback != ((i >> 12) & 1) || flags[0] != flags[1] ||
            memcmp(state[0], state[1], sizeof state[0])) {
            fprintf(stderr, "projection range differed at trial %u, fallback %u, flags %x/%x\n",
                    i, product_fallback, flags[0], flags[1]);
            return 1;
        }
    }
    fesetround(FE_TONEAREST);
    puts("32768 projection products matched retained state, flags and range guards");
    return 0;
}

static int check_x87_products(void) {
    const int modes[] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    Entry run[] = {ngb_reg_sub_0037A5C5, __wrap_ngb_reg_sub_0037A5C5};
    uint8_t state[2][2304] = {0};
    for (unsigned i = 0; i < 40000; ++i) {
        if (!(i % 10000)) fesetround(modes[i / 10000]);
        for (unsigned j = 0; j < 2; ++j) {
            reset(i);
            word(g_regs, 40, 0);
            uint32_t sp;
            memcpy(&sp, g_regs + 12, 4);
            sp &= 0x7fffffff;
            // Exercise both in-place algorithms, partial overlap, the save
            // area and a split destination, including their physical aliases.
            unsigned dest = 0x1010180;
            if (i % 4 == 0) dest = 0x1010040;
            if (i % 5 == 0) dest = 0x1010100;
            if (i % 19 == 0) dest = sp - 12;
            if (i % 23 == 0) dest = 0x1000ff0;
            if (i % 29 == 0) dest = 0x1010044;
            if (i % 31 == 0) dest = sp + 4;
            word(ram, sp + 4, dest | ((i & 8) ? 0x80000000u : 0));
            word(ram, sp + 8, 0x1010040 | ((i & 16) ? 0x80000000u : 0));
            word(ram, sp + 12, 0x1010100 | ((i & 32) ? 0x80000000u : 0));
            call_bounds(run[j], ram, page_ends);
            snapshot(state[j]);
        }
        if (memcmp(state[0], state[1], sizeof state[0])) {
            fprintf(stderr, "x87 product differed at trial %u\n", i);
            return 1;
        }
    }
    fesetround(FE_TONEAREST);
    puts("40000 x87 products matched retained slots, registers, spills and poll tickets");
    return 0;
}

void reference_contact(void), native_contact(void);

static int check_contacts(void) {
    const int modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO};
    unsigned exits[6] = {0};
    for (unsigned trial = 0; trial < 40000; ++trial) {
        if (!(trial % 10000)) fesetround(modes[trial / 10000]);
        reset(trial);
        uint32_t alias = (trial & 2) ? 0x80000000u : 0;
        uint32_t stack = (trial % 17 ? 0x1010000 : 0x1010fe0) + (trial & 15);
        uint16_t count = 1 + (trial % 127);
        memcpy(ram + 0x1000006, &count, sizeof count);
        uint32_t seed = trial;
        for (unsigned i = 1; i <= count; ++i) {
            unsigned node = 0x1000000 + i * 64;
            word(ram, node + 16, (i + 1) * 64);
            for (unsigned j = 32; j <= 56; j += 4) {
                seed = seed * 1664525u + 1013904223u;
                uint32_t bits = seed;
                if (trial & 1) {
                    float value = (int32_t)seed / 268435456.0f;
                    memcpy(&bits, &value, sizeof bits);
                }
                word(ram, node + j, bits);
            }
        }
        word(g_regs, 0, (trial % 23 ? 0x1000040 : 0x1000fe0) | alias);
        word(g_regs, 12, stack | (alias ^ 0x80000000u));
        word(g_regs, 16, trial % 101 ? 0 : 0x89abfffa);
        word(g_regs, 20, 0x1000000 | alias);
        word(g_regs, 136, 0);
        word(g_regs, 168, trial % 3 ? 0x40400000 : seed);
        word(ram, 0x4149c4, trial % 5 ? 0x3c23d70a : 0x7fa00001);
        word(ram, 0x7a8064, trial % 313 == 0);
        ngb_poll_mask = (1u << (trial % 9)) - 1;
        uint8_t input[512], expected[512], frame[64], saved[64];
        memcpy(input, g_regs, sizeof input);
        memcpy(frame, ram + stack, sizeof frame);
        feclearexcept(FE_ALL_EXCEPT);
        call_bounds(reference_contact, ram, page_ends);
        int flags = fetestexcept(FE_ALL_EXCEPT);
        uint64_t tickets = ngb_guest_polls;
        memcpy(expected, g_regs, sizeof expected);
        memcpy(saved, ram + stack, sizeof saved);
        memcpy(g_regs, input, sizeof input);
        memcpy(ram + stack, frame, sizeof frame);
        ngb_guest_polls = trial;
        feclearexcept(FE_ALL_EXCEPT);
        call_bounds(native_contact, ram, page_ends);
        if (flags != fetestexcept(FE_ALL_EXCEPT) || tickets != ngb_guest_polls ||
            memcmp(g_regs, expected, sizeof expected) || memcmp(saved, ram + stack, sizeof saved) ||
            g_regs[8] < 1 || g_regs[8] > 5) {
            fprintf(stderr, "Contact trial %u differs\n", trial);
            return 1;
        }
        ++exits[g_regs[8]];
    }
    fesetround(FE_TONEAREST);
    printf("Contact scans matched %u hits, %u exhausted, %u polls, %u filters, %u access checks\n",
           exits[1], exits[2], exits[3], exits[4], exits[5]);
    for (unsigned i = 1; i <= 5; ++i) if (!exits[i]) return 1;
    return 0;
}

int main(void) {
    for (uint32_t p = 0; p < sizeof ram / 4096; ++p) {
        pages[p] = ram + (p << 12);
        ngb_fast_page_bytes[p] = ngb_fast_page_bytes[p | 0x80000] = 4096;
        page_ends[p] = (p << 12) + 4093;
        page_ends[p | 0x80000] = page_ends[p] | 0x80000000;
    }
    if (check_contacts() || check_x87_products() || check_projection_range() || check_light_table()) return 1;
    Entry ref[] = {reference_00305950, reference_003059A0, reference_003066B0, ngb_reg_sub_00328232, ngb_reg_sub_0036FDB8};
    Entry run[] = {native_00305950, native_003059A0, native_003066B0, __wrap_ngb_reg_sub_00328232, __wrap_ngb_reg_sub_0036FDB8};
    uint8_t before[2304] = {0}, after[2304] = {0};
    for (unsigned fn = 0; fn < 5; ++fn)
        for (unsigned trial = 0; trial < 10000; ++trial) {
            reset(trial);
            call_bounds(ref[fn], ram, page_ends);
            snapshot(before);
            reset(trial);
            call_bounds(run[fn], ram, page_ends);
            snapshot(after);
            for (unsigned i = 0; i < sizeof before; ++i)
                if (before[i] != after[i]) {
                    fprintf(stderr, "Matrix %u trial %u byte %u differed (%02x vs %02x)\n",
                            fn, trial, i, before[i], after[i]);
                    return 1;
                }
        }
    puts("40000 pose operations and 10000 float conversions matched retained registers, matrices and guest stack");
}
