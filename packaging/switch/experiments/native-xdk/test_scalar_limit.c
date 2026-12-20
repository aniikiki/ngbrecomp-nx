/* Never dereference synthetic addresses. Check every byte on both sides
 * of the page limit, including the last page in the address space. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>

extern uintptr_t try_scalar(uint32_t, unsigned, uintptr_t, const uint32_t *);
static uint32_t end[1 << 20];

int main(void) {
    unsigned n = 0;
    const uintptr_t ram = 0x100000000ull;
    const uint32_t pages[] = {0, 7, 8, 1023, 0x80000, 0x84000, 0xfffff};
    const uint32_t limits[] = {0, 1, 18, 4089, 4090, 4091, 4092, 4093};
    for (unsigned i = 0; i < sizeof pages / sizeof *pages; ++i) {
        unsigned page = pages[i];
        uint32_t start = page << 12;
        for (unsigned j = 0; j < sizeof limits / sizeof *limits; ++j) {
            unsigned bytes = limits[j];
            end[page] = bytes ? start + bytes : 0;
            for (unsigned pos = 0; pos < 4096; ++pos) {
                uint32_t va = start + pos;
                for (unsigned width = 1; width <= 8; ++width) {
                    int allowed = width <= 4 && (pos < bytes || (bytes >= 4090 && pos + width <= 4096));
                    uintptr_t expected = allowed ? ram + (va & 0x7fffffffu) : 0;
                    assert(try_scalar(va, width, ram, end) == expected);
                    ++n;
                }
            }
        }
    }
    printf("Validated %u scalar exits and page-end accesses\n", n);
}
