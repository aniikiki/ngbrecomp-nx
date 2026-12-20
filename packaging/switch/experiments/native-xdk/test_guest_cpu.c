#include <assert.h>
#include <fenv.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "model_angle.h"

extern uint64_t ngb_reg_entries, ngb_guest_polls;
extern unsigned ngb_reg_current_va, ngb_reg_recent[32], ngb_pending_dpcs, ngb_poll_mask;
void test_entry(unsigned va);
uint64_t test_lookup(void *ram, unsigned *limits, unsigned start, unsigned key, unsigned keep_end);
static unsigned events, polls;
void ngb_gate_ngb_poll_due(uint64_t ticket) {
    assert(ticket == ngb_guest_polls);
    ++polls;
}
void ngb_checkpoint(unsigned va) {
    ++events;
    ngb_reg_current_va = va;
    ngb_reg_recent[ngb_reg_entries++ & 31] = va;
    if (!(++ngb_guest_polls & ngb_poll_mask) || ngb_pending_dpcs)
        ngb_gate_ngb_poll_due(ngb_guest_polls);
}

static void entries(void) {
    unsigned ring[32] = {0}, due = 0, slow = 0;
    const unsigned special[] = {0x17a010, 0x31dc50, 0x3cc310};
    for (unsigned i = 0; i < 65536; ++i) {
        unsigned va = i % 37 < 3 ? special[i % 37] : 0x100000 + i;
        ngb_poll_mask = (1u << (i % 9)) - 1;
        ngb_pending_dpcs = i % 61 == 0;
        ring[i & 31] = va;
        slow += i < 48 || i % 37 < 3;
        due += !((i + 1) & ngb_poll_mask) || ngb_pending_dpcs;
        test_entry(va);
        assert(ngb_reg_entries == i + 1 && ngb_guest_polls == i + 1 && ngb_reg_current_va == va);
        assert(!memcmp(ring, ngb_reg_recent, sizeof ring) && slow == events && due == polls);
    }
}

static void entry_boundaries(void) {
    const unsigned special[] = {0x17a010, 0x31dc50, 0x3cc310};
    unsigned expected = events;
    ngb_pending_dpcs = 0;
    ngb_poll_mask = 63;
    for (unsigned i = 0; i < 3; ++i) {
        // A candidate needs the full comparison even if only one bit differs.
        for (unsigned bit = 0; bit < 32; ++bit) {
            unsigned va = special[i] ^ (1u << bit);
            test_entry(va);
            assert(events == expected && ngb_reg_current_va == va);
        }
        test_entry(special[i]);
        ++expected;
        assert(events == expected && ngb_reg_current_va == special[i]);
    }
    ngb_reg_entries = ngb_guest_polls = UINT64_MAX - 9;
    unsigned before = polls;
    for (unsigned i = 0; i < 75; ++i) test_entry(0x300000 + i);
    // The incremented counter takes every value from 0 through 48.
    assert(ngb_reg_entries == 65 && ngb_guest_polls == 65);
    assert(events == expected + 49 && polls == before + 2);
}

static void check_search(unsigned *ram, unsigned *limits, unsigned start, unsigned key, unsigned keep_end) {
    unsigned node = start;
    uint64_t tickets = ngb_guest_polls;
    uint64_t result = 0;
    while (!ngb_pending_dpcs && ((tickets + 1) & ngb_poll_mask)) {
        unsigned offset = (node & 0x7fffffffu) / 4;
        unsigned value = ram[offset + 3];
        if (value >= key) {
            result = ((uint64_t)value << 32) | 1;
            ++tickets;
            break;
        }
        if (!ram[offset + 1]) break;
        ++tickets;
        node = ram[offset + 1];
    }
    assert(test_lookup(ram, limits, start, key, keep_end) == (node | result) && ngb_guest_polls == tickets);
}

static void searches(void) {
    unsigned ram[4096] = {0};
    static unsigned limits[1 << 20] = {0, 8192 - 3, 12288 - 3, 0};
    limits[0x80001] = 0x80000000u | limits[1];
    limits[0x80002] = 0x80000000u | limits[2];
    for (unsigned i = 0; i < 512; ++i) {
        unsigned node = 4096 + i * 16;
        ram[node / 4 + 1] = i == 511 ? 0 : node + 16;
        ram[node / 4 + 3] = 2 * i;
    }
    for (unsigned i = 0; i < 65536; ++i) {
        unsigned key = i % 1027, node = i % 3 ? 4096 : 7984;
        // Alternate low and physical aliases across the page boundary.
        unsigned alias = i & 2 ? 0x80000000u : 0;
        unsigned start = node | alias;
        ram[8176 / 4 + 1] = 8192 | alias;
        ngb_guest_polls = i / 131;
        ngb_pending_dpcs = i % 113 == 0;
        ngb_poll_mask = (1u << (i % 9)) - 1;
        check_search(ram, limits, start, key, i & 1);
    }
    // Exercise the backwards layout, including a full page transition.
    // Disturb any of the four links or keys inside a group.
    for (unsigned i = 0; i < 65536; ++i) {
        const unsigned alias = i & 2 ? 0x80000000u : 0;
        const unsigned top = 8192 + 42 * 84;
        const unsigned defect = i % 83;
        for (unsigned pg = 1; pg <= 2; ++pg) {
            limits[pg] = (pg << 12) + 4090 + ((i >> (pg * 2)) & 3);
            limits[pg | 0x80000] = limits[pg] | 0x80000000u;
        }
        for (unsigned j = 0; j < 86; ++j) {
            unsigned at = top - j * 84;
            unsigned next = j + 1;
            if (j == defect && i % 5 == 1) ++next;
            unsigned link = next == 86 ? 0 : (top - next * 84) | alias;
            unsigned id = j * 2;
            if (j == defect && i % 5 == 2) link = 0;
            if (j == defect && i % 5 == 3) link ^= 0x80000000u;
            if (j == defect && i % 5 == 4) id = UINT32_MAX;
            ram[at / 4 + 1] = link;
            ram[at / 4 + 3] = id;
        }
        ngb_guest_polls = i % 17 ? i / 7 : UINT64_MAX - i % 71;
        ngb_pending_dpcs = i % 127 == 0;
        ngb_poll_mask = i % 19 == 0 ? 0x59 : (1u << (3 + i % 6)) - 1;
        check_search(ram, limits, top | alias, i % 193, i & 1);
    }
    // A hit in the last slot advances four tickets, even if the very
    // next one is due. Check both guest continuations and a broken link.
    ngb_pending_dpcs = 0;
    ngb_poll_mask = 63;
    for (unsigned slot = 0; slot < 4; ++slot) {
        for (unsigned spare = 0; spare <= 5; ++spare) {
            for (unsigned variant = 0; variant < 8; ++variant) {
                const unsigned top = 8192 + 8 * 84;
                const unsigned alias = (variant & 2) ? 0x80000000u : 0;
                for (unsigned j = 0; j < 5; ++j) {
                    unsigned at = top - j * 84;
                    ram[at / 4 + 1] = (at - 84) | alias;
                    ram[at / 4 + 3] = j == slot ? UINT32_MAX : j;
                }
                if (variant & 4) ram[(top - slot * 84) / 4 + 1] = 0;
                ngb_guest_polls = 63 - spare;
                check_search(ram, limits, top | alias, 4, variant & 1);
            }
        }
    }
    ngb_guest_polls = ngb_pending_dpcs = 0;
    ngb_poll_mask = 63;
    // Reject stale, truncated and unmapped entries before reading RAM.
    for (unsigned limit = 4080; limit <= 4096; ++limit) {
        if (limit >= 4090 && limit <= 4093) continue;
        limits[1] = 4096 + limit;
        assert(test_lookup(ram, limits, 4096, 0, 1) == 4096 && !ngb_guest_polls);
    }
    limits[1] = 8192 - 3;
    ram[8184 / 4 + 1] = ram[12288 / 4 + 1] = 4096;
    assert(test_lookup(ram, limits, 8184, 1, 0) == 8184 && !ngb_guest_polls);
    assert(test_lookup(ram, limits, 0xfffffff8u, 1, 1) == 0xfffffff8u && !ngb_guest_polls);
    assert(test_lookup(ram, limits, 12288, 1, 1) == 12288 && !ngb_guest_polls);
}

static void angles(void) {
    const double special[] = {0, -0.0, 0x1p-1074, -0x1p-1050, 1e30, -1e30, INFINITY, -INFINITY, NAN};
    const int modes[] = {FE_TONEAREST, FE_UPWARD, FE_DOWNWARD, FE_TOWARDZERO, FE_TONEAREST};
    double (*volatile reference[])(double) = {sin, cos};
    for (unsigned mode = 0; mode < sizeof modes / sizeof *modes; ++mode) {
        assert(fesetround(modes[mode]) == 0);
        for (unsigned i = 0; i < 8192; ++i) {
            double x = i < sizeof special / sizeof *special ? special[i] :
                (double)(int32_t)(i * 2654435761u) * 0x1p-28;
            for (unsigned fn = 0; fn < 2; ++fn) {
                double expected = reference[fn](x);
                for (int hit = 0; hit < 2; ++hit) {
                    double actual = model_angle(x, fn);
                    assert(!memcmp(&actual, &expected, sizeof actual));
                }
            }
        }
    }
    puts("Light direction math matched libm bit for bit, including signed zero and non-default rounding");
}

typedef uint64_t PoolScan(void *, unsigned *, unsigned, unsigned);
extern PoolScan original_pool_a, original_pool_b, native_pool_a, native_pool_b;

static void model_pool(void) {
    enum { base = 0xd28680, stride = 84, count = 2048, top = base + stride * count };
    static uint8_t ram[top];
    static unsigned ends[(top + 4095) / 4096];
    for (unsigned page = base >> 12; page <= (top - 1) >> 12; ++page)
        ends[page] = (page << 12) + 4093;
    for (unsigned i = 0; i < count; ++i)
        ram[base + stride * i + 16] = 1 + i % 255;
    const unsigned masks[] = {0, 1, 3, 7, 15, 31, 63, 255, 1023, 10, 0xffffffffu};
    for (unsigned i = 0; i < 131072; ++i) {
        unsigned seed = i * 2654435761u;
        unsigned cursor = top - stride * (i % 3 ? seed % count : 0);
        unsigned empty = base + stride * ((seed >> 16) % count) + 16;
        uint8_t saved = ram[empty];
        if (i % 4) ram[empty] = 0;
        ngb_pending_dpcs = i % 31 == 0;
        ngb_poll_mask = masks[i % (sizeof masks / sizeof masks[0])];
        uint64_t start = i % 37 ? seed >> 8 : UINT64_MAX - (i % 63);
        ngb_guest_polls = start;
        uint64_t expected = (i & 1 ? original_pool_a : original_pool_b)(ram, ends, cursor, seed);
        uint64_t next = ngb_guest_polls;
        ngb_guest_polls = start;
        uint64_t actual = (i & 1 ? native_pool_a : native_pool_b)(ram, ends, cursor, seed);
        assert(next == ngb_guest_polls && actual == expected);
        ram[empty] = saved;
    }
    puts("131072 model pool scans matched both retained loops");
}

int main(void) {
    entries();
    entry_boundaries();
    searches();
    model_pool();
    angles();
    puts("65710 entries and 131264 list searches matched event, poll and history checks");
}
