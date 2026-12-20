/* Advance one channel of interleaved samples. A run ends before either page
 * ends or the next service point, whichever comes first. Copy only this
 * channel's halfwords. The other channel is independently writable. */
#define ngb_guest_scalar_fallback ngb_gate_ngb_guest_scalar_fallback
#define ngb_poll_due ngb_gate_ngb_poll_due
#include "game_regs.h"
extern void ngb_reg_checkpoint(uint32_t);

static inline unsigned unpolled(void) {
    uint32_t mask = ngb_poll_mask;
    return ngb_pending_dpcs || (mask & (mask + 1)) ? 0 : mask & ~(uint32_t)ngb_guest_polls;
}

static inline unsigned limit(unsigned n, unsigned max) {return n < max ? n : max;}
static inline unsigned block(void) {
    unsigned count = limit(rx_a, unpolled());
    if (count < 8) return 0;
    unsigned in = ngb_fast_page_bytes[rx_c >> 12], out = ngb_fast_page_bytes[rx_si >> 12];
    unsigned from = rx_c & 4095u, to = rx_si & 4095u;
    if (in <= from || out <= to) return 0;
    count = limit(count, (in - from)/2);
    count = limit(count, (out - to + 2)/4);
    count &= ~7u;
    if (!count) return 0;
    unsigned char *input = rx_ram + (rx_c & 0x7fffffffu);
    unsigned char *dest = rx_ram + (rx_si & 0x7fffffffu);
    if (overlaps(input, count * 2, dest, count * 4 - 2)) return 0;
    uint16_t values[8];
    for (unsigned i = 0; i < count; i += 8) {
        memcpy(values, input + i*2, 16);
        for (unsigned j = 0; j < 8; ++j)
            memcpy(dest + (i+j)*4, values + j, 2);
    }
    ngb_guest_polls += count;
    rx_d = (rx_d & 0xffff0000u) | values[7];
    rx_c += count * 2;
    rx_si += count * 4;
    rx_a -= count;
    return count;
}

void ngb_reg_sub_00336360(void) {
    ngb_reg_checkpoint(0x336360);
    rx_a = MEM32(rx_sp + 12);
    rx_c = MEM32(rx_sp + 8);
    rx_d = (int32_t)rx_a < 0 ? UINT32_MAX : 0;
    rx_a = (uint32_t)((int32_t)(rx_a - rx_d) >> 1) >> 1;
    PUSH32(rx_sp,rx_si);
    rx_si = MEM32(rx_sp + 8);
    while (rx_a) {
        if (block()) continue;
        ngb_guest_block_poll();
        SET_LO16(rx_d,MEM16(rx_c));
        MEM16(rx_si) = (uint16_t)rx_d;
        rx_c += 2;
        rx_si += 4;
        --rx_a;
    }
    POP32(rx_sp,rx_si);
    rx_sp += 4;
}
