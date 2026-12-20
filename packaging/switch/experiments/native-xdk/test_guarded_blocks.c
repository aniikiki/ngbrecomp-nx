#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fields.h"
#include "cases.h"

extern Run side0[], side1[];

static uint32_t state = 0x59378112;
static uint32_t random_word(void) {
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

static void fill(void *ptr, size_t bytes, unsigned special) {
    static const uint32_t values[] = {
        0, 0x80000000, 1, 0x80000001, 0x007fffff, 0x00800000, 0x7f7fffff, 0x7f800000,
        0xff800000, 0x7fa00123, 0xffc13579, 0x7fed1234, 0x3f800000, 0x3f800001, 0xbacdef01, 0x12345
    };
    for (size_t i = 0; i < bytes; i += 4) {
        uint32_t value = random_word();
        if (special) value = values[value & 15];
        memcpy((unsigned char *)ptr + i, &value, 4);
    }
}

static void write_flags(uint64_t v) {
    __asm__ volatile("msr fpsr, %0" : : "r"(v) : "memory");
}

static uint64_t flags(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, fpsr" : "=r"(v) : : "memory");
    return v;
}

static void control(uint64_t v) {
    __asm__ volatile("msr fpcr, %0" : : "r"(v) : "memory");
}

enum { START = 0x1000000, WINDOW = 0x40000, SIZE = START + WINDOW, TRIALS = 64 };

int main(void) {
    unsigned char *a = malloc(SIZE), *b = malloc(SIZE);
    if (!a || !b) return 2;
    fill(a, SIZE, 0);
    memcpy(b, a, SIZE);
    for (unsigned i = 0; i < BLOCKS; ++i) {
        for (unsigned n = 0; n < TRIALS; ++n) {
            Snapshot x, y;
            fill(&x, sizeof x, n & 1);
            /* Include identical and overlapping bases and unaligned page ends. */
            unsigned center = START + WINDOW / 2 + ((n & 4) ? 4095 : 0);
            for (unsigned k = 0; k < 8; ++k) {
                unsigned offset = n % 3 == 0 ? 0 : random_word() & (n % 3 == 1 ? 63 : 8191);
                x.regs[k] = center + ((n & 8) ? offset & ~3u : offset);
            }
            x.flags[4] &= 1;
            memcpy(&y, &x, sizeof y);
            unsigned data = START + WINDOW / 2 - 1024;
            fill(a + data, 16384, n & 1);
            memcpy(b + data, a + data, 16384);
            control((uint64_t)(n % 8) << 22);
            unsigned initial = random_word() & 31;
            write_flags(initial);
            side0[i](&x, a);
            uint64_t before = flags();
            write_flags(initial);
            side1[i](&y, b);
            uint64_t after = flags();
            int mismatch = memcmp(&x, &y, sizeof x) || before != after || memcmp(a + START, b + START, WINDOW);
            for (const unsigned *p = image[i]; *p; ++p)
                mismatch |= !!memcmp(a + *p, b + *p, 4);
            if (mismatch) {
                fprintf(stderr, "Guest %08x block %u trial %u differs\n", guest[i], i, n);
                return 1;
            }
        }
    }
    control(0);
    write_flags(0);
    if (memcmp(a, b, SIZE)) return 1;
    free(a);
    free(b);
    printf("%u runs, %u trials matched registers, memory and floating-point status\n", BLOCKS, BLOCKS * TRIALS);
}
