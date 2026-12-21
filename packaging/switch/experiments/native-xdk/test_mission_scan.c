/* Standalone host check for the mission table prefix. */
#include <assert.h>
#include <stdint.h>
#include <string.h>

static uint64_t ngb_guest_polls;
static unsigned ngb_pending_dpcs, ngb_poll_mask;
static unsigned char page[4096];

static const void *ngb_ram_span(uint32_t address, size_t bytes)
{
    if (address >= sizeof(page) || bytes > sizeof(page) - address) return NULL;
    return page + address;
}

#include "../../runtime/direct/mission_scan.h"

int main(void)
{
    const unsigned masks[] = {0, 3, 5, 7, 15, 63, 255, UINT32_MAX};
    /* An unaligned table also exercises the packed loads. */
    const unsigned table = 1;
    for (unsigned end = 5; end <= 255; ++end) {
        memset(page, 0, sizeof(page));
        uint16_t stop = 0x200;
        memcpy(page + table + 2 * end, &stop, sizeof(stop));
        for (unsigned m = 0; m < sizeof(masks) / sizeof(*masks); ++m) {
            ngb_poll_mask = masks[m];
            for (unsigned i = 0; i <= 256; ++i) {
                uint64_t start = UINT64_MAX - i;
                ngb_guest_polls = start;
                unsigned next = ngb_mission_prefix(table, 4);
                assert(next >= 4 && next < end && next % 4 == 0);
                assert(ngb_guest_polls == start + next - 4);
                for (unsigned j = 1; j <= next - 4; ++j)
                    assert(((start + j) & ngb_poll_mask) != 0);
                if (end == 13 && masks[m] == 63 && i == 63) assert(next == 12);
            }
        }
    }
    ngb_guest_polls = 0;
    ngb_poll_mask = 63;
    assert(ngb_mission_prefix(4080, 4) == 4);
    ngb_pending_dpcs = 1;
    assert(ngb_mission_prefix(table, 4) == 4);
    assert(ngb_guest_polls == 0);
}
