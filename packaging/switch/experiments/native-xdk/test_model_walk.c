/* Compare each live register assignment against a scalar list walk.
 * A prefix may stop early at a mapping or poll boundary. It must leave
 * the remaining node and ticket exactly where the original loop resumes. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint64_t ticket;
    uint32_t node, left, key, finished;
} Walk;

void walk0(Walk *, const unsigned char *);
void walk1(Walk *, const unsigned char *);
void walk2(Walk *, const unsigned char *);
static unsigned char image[1u << 24];
static uint32_t seed = 195691;

static uint32_t next(void) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static uint32_t load(uint32_t va) {
    uint32_t value;
    memcpy(&value, image + va, sizeof value);
    return value;
}

static void scalar(Walk *w) {
    while (w->left >= 6 && w->node >= 0x9000 && w->node <= 0xfff000) {
        for (unsigned i = 0; i < 6; ++i) {
            if (load(w->node + 12) >= w->key) {
                w->finished = 1;
                return;
            }
            uint32_t link = load(w->node + 4);
            if (!link) {
                w->finished = 1;
                return;
            }
            uint32_t prior = w->node;
            w->node = link;
            w->ticket++;
            w->left--;
            if (prior - link != 84) break;
        }
    }
    if (!w->left) w->finished = 1;
}

int main(void) {
    void (*const tests[])(Walk *, const unsigned char *) = {walk0, walk1, walk2};
    for (unsigned n = 0; n < 131072; ++n) {
        uint32_t start = n % 3 ? 0x9300 + next() % 0xfe0000 : 0xfff000 - n % 16;
        if (!(n % 7)) start = 0x8ff8 + n % 19;
        for (unsigned i = 0; i < 64; ++i) {
            uint32_t pos = start - i * 84;
            uint32_t link = pos - 84;
            if (i == n % 49) {
                const uint32_t links[] = {0, start, 0xffffffff, 0x8000ffff, 0x8fff, pos - 168, pos};
                link = links[n % 7];
            }
            uint32_t key = i == (n / 3) % 64 ? next() : i;
            memcpy(image + pos + 4, &link, 4);
            memcpy(image + pos + 12, &key, 4);
        }
        if (!(n % 59)) start |= 0x80000000u;
        Walk input = {n % 2 ? UINT64_MAX - n % 34 : next(), start, n % 63 + 1,
                      n % 11 ? n % 65 : next(), 0};
        Walk expected = input;
        scalar(&expected);
        for (unsigned j = 0; j < 3; ++j) {
            Walk actual = input;
            tests[j](&actual, image);
            assert(actual.node == expected.node && actual.key == expected.key);
            assert(actual.left == expected.left && actual.ticket == expected.ticket);
            assert(actual.finished == expected.finished);
        }
    }
    puts("Model walk: 131072 cases on each of three register layouts");
}
