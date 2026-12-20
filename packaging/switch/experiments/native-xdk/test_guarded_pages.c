/* Compare span markers with independent byte-range checks. The two mapping
 * implementations are prepared by the same transform used by the player. */
#include "vm.c"
#include "contiguous.c"
#include "span_gate.h"
#include <assert.h>
#include <stdio.h>

static uint32_t state = 1319017;
static unsigned probes, scalar, spans, aliases, aligned;

/* Exercise every width used by the generated guest on actual VM mappings,
 * including decommitted pages and physical aliases with changing backing. */
static void check_gate(uint32_t address) {
    for (unsigned width = 8; width <= 20; width += 4) {
        int expected = (address & 4095u) + width <= ngb_fast_page_bytes[address >> 12];
        assert(ngb_reg_span(opening_end4, address, width) == expected);
    }
}

static uint32_t next_value(void) {
    return state = state * 1664525 + 1013904223;
}

static int ordinary(uint32_t address, unsigned bytes) {
    if (address < PAGE || address >= NGB_RAM_BYTES || bytes > NGB_RAM_BYTES - address) return 0;
    if (address / PAGE <= NGB_TICK_COUNT / PAGE &&
        (address + bytes - 1) / PAGE >= NGB_TICK_COUNT / PAGE) return 0;
    if (address < NGB_VM_END && address + bytes > NGB_VM_BEGIN)
        return ngb_vm_access(address, bytes);
    return 1;
}

static int32_t displacement(unsigned i) {
    if (!i) return -4096;
    if (i == 1) return 4092;
    return (int32_t)(next_value() % 8189) - 4096;
}

static void check_page(unsigned page) {
    uint32_t start = page * PAGE, end = opening_end4[page];
    assert(!!(end & 1) == !!(end & 2));
    if (end & 1) {
        assert(ordinary(start - PAGE, PAGE * 3));
        assert(ordinary(start + PAGE - 1 + 4080, 16));
        for (int n = -1; n <= 1; ++n)
            for (unsigned offset = 4065; offset <= 4080; ++offset)
                assert(ordinary(start + n * PAGE + offset, 16));
    }
    for (unsigned i = 0; i < 5; ++i) {
        uint32_t address = start + (i == 4 ? next_value() % PAGE : PAGE - 1 - i);
        check_gate(address);
        int32_t delta = displacement(i);
        if (address < end) {
            assert(ordinary(address, 4));
            ++scalar;
        }
        if (end & 2) {
            assert(ordinary(address + delta, 4));
            ++spans;
        }
        ++probes;
    }
}

static void check_vm(void) {
    unsigned char *ram = calloc(1, NGB_RAM_BYTES);
    assert(ram);
    ngb_vm_init(ram);
    for (unsigned i = 0; i < NGB_RAM_BYTES / PAGE; ++i) check_page(i);
    for (unsigned i = 0; i < 6000; ++i) {
        unsigned count = next_value() % 9 + 1;
        unsigned first = i % 5 == 0 ? 0 : i % 5 == 1 ? PAGES - count : next_value() % (PAGES - count);
        uint32_t base = NGB_VM_BEGIN + first * PAGE, size = count * PAGE;
        unsigned begin = base / PAGE;
        assert(!ngb_vm_allocate(&base, &size, 0, COMMIT | RESERVE, 4));
        uint32_t addr = base + (next_value() % count) * PAGE, bytes = PAGE;
        for (unsigned step = 0; step < 4; ++step) {
            if (step == 1) assert(!ngb_vm_free(&addr, &bytes, 0x4000));
            if (step == 2) assert(!ngb_vm_allocate(&addr, &bytes, 0, COMMIT, 4));
            if (step == 3) {
                size = 0;
                assert(!ngb_vm_free(&base, &size, 0x8000));
            }
            for (unsigned j = begin - 2; j <= begin + count + 1; ++j) check_page(j);
        }
    }
    ngb_vm_init(NULL);
    free(ram);
    for (unsigned i = 0; i < (1u << 20); ++i) assert(!opening_end4[i]);
    assert(scalar && spans);
}

static void check_aliases(uint32_t base, unsigned count, int mapped) {
    for (unsigned page = base / PAGE - 1; page <= base / PAGE + count; ++page) {
        uint32_t start = page * PAGE, end = opening_end4[page];
        int valid = ngb_contiguous_pointer_raw(start, PAGE) != NULL;
        int same = ngb_contiguous_pointer_raw(start - PAGE, PAGE * 3) != NULL;
        assert(!!end == (mapped && valid));
        assert(!(end & 1) && !!(end & 2) == (mapped && same));
        for (unsigned i = 0; i < 20; ++i) {
            uint32_t origin = start + (i < 4 ? 4095 - i : i < 8 ? i - 4 : next_value() % PAGE);
            check_gate(origin);
            uint32_t width = 1u << (next_value() % 3);
            int32_t delta = displacement(i % 4);
            uint32_t addr = origin + delta;
            uint8_t *ptr = physical_ram + (origin - XBOX_CONTIG_BASE);
            if (origin < end) assert(ngb_contiguous_pointer_raw(origin, 4) == ptr);
            if ((end & 2) && !(addr & (width - 1))) {
                assert(mapped && ngb_contiguous_pointer_raw(addr, width) == ptr + delta);
                assert(addr / PAGE == (addr + width - 1) / PAGE);
                ++aligned;
            }
            ++aliases;
        }
    }
}

int main(void) {
    check_vm();
    uint8_t *ram = calloc(1, XBOX_CONTIG_SIZE);
    assert(ram);
    ngb_vm_init(ram);
    ngb_contiguous_set_ram(ram);
    ngb_contiguous_map_guest_banks(1);
    for (unsigned i = 0; i < 1600; ++i) {
        uint32_t lo = XBOX_CONTIG_ALLOC_BASE + (next_value() % 10000) * PAGE;
        unsigned n = 2 + next_value() % 12, m = 1 + next_value() % 9;
        uint32_t a = ngb_contiguous_allocate(n * PAGE, lo, ~0u, PAGE, 4);
        uint32_t b = ngb_contiguous_allocate(m * PAGE, lo, ~0u, PAGE, 0x404);
        assert(a == lo + XBOX_CONTIG_BASE && b == a + n * PAGE);
        check_aliases(a, n + m, 1);
        if (!(i % 16)) {
            ngb_contiguous_map_guest_banks(0);
            check_aliases(a, n + m, 0);
            ngb_contiguous_map_guest_banks(1);
            check_aliases(a, n + m, 1);
        }
        assert(ngb_contiguous_free(a));
        check_aliases(a, n + m, 1);
        assert(ngb_contiguous_free(b));
        check_aliases(a, n + m, 1);
    }
    ngb_contiguous_reset();
    ngb_vm_init(NULL);
    free(ram);
    assert(aligned);
    printf("VM %u checks (%u scalar, %u spans), aliases %u checks (%u aligned)\n",
           probes, scalar, spans, aliases, aligned);
}
