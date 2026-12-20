#pragma once
/* Private ABI for helpers called from the retained ARM guest. Entry gates
 * keep the guest CPU and its RAM mapping in x19..x28. Do not call these
 * functions from the public C wrappers without the register gate. */
#include "switch_guest_regs.h"
#include "arm_math.h"

register uint32_t rx_a asm("x19");
register uint32_t rx_c asm("x20");
register uint32_t rx_d asm("x21");
register uint32_t rx_sp asm("x22");
register uint32_t rx_b asm("x23");
register uint32_t rx_si asm("x24");
register uint32_t rx_di asm("x25");
register unsigned char *rx_ram asm("x26");
register uint32_t *rx_limits asm("x27");
register RecompRegs *rx_regs asm("x28");
#ifndef NGB_FAULT_ONLY
extern uint64_t ngb_reg_entries;
extern uint32_t ngb_reg_recent[32], ngb_reg_current_va;
#define NGB_RECORD_ENTRY(va) (ngb_reg_current_va = ngb_reg_recent[ngb_reg_entries++ & 31] = (va))
#define NGB_ENTRY_OVERFLOW(n) (ngb_reg_entries > UINT64_MAX - (n))
#else
#define NGB_RECORD_ENTRY(va) ((void)0)
#define NGB_ENTRY_OVERFLOW(n) 0
#endif

#ifdef NGB_DIRECT_FIELDS
/* The gate supplies &g_regs in x28. The register state and the history
 * array are adjacent by construction in game_checkpoint.S. */
#undef RECOMP_REGS
#define RECOMP_REGS (*rx_regs)

#ifndef NGB_FAULT_ONLY
#define ngb_reg_entries    (*(uint64_t *)((uintptr_t)rx_regs - 192))
#endif
#define ngb_guest_polls    (*(uint64_t *)((uintptr_t)rx_regs - 184))
#define ngb_poll_mask      (*(uint32_t *)((uintptr_t)rx_regs - 176))
#define ngb_pending_dpcs   (*(uint32_t *)((uintptr_t)rx_regs - 172))
#ifndef NGB_FAULT_ONLY
#define ngb_reg_current_va (*(uint32_t *)((uintptr_t)rx_regs - 168))
#define ngb_reg_recent     (*(uint32_t (*)[32])((uintptr_t)rx_regs - 128))
#endif
#endif

static inline unsigned char *ordinary(uint32_t va, unsigned size) {
    if ((va & 4095) + size > ngb_fast_page_bytes[va >> 12]) return NULL;
    return rx_ram + (va & 0x7fffffffu);
}
static inline int overlaps(const unsigned char *a, unsigned n, const unsigned char *b, unsigned m) {
    return a < b + m && b < a + n;
}

// Every simulated ticket still counts. Leave delivery of interrupts and
// the first diagnostic entries to the original checkpoint, before any write.
static inline bool can_advance(unsigned count) {
    const unsigned mask = ngb_poll_mask;
#ifndef NGB_FAULT_ONLY
    if (ngb_reg_entries < 48) return false;
#endif
    return rx_ram && !ngb_pending_dpcs &&
#ifdef NGB_DIRECT_FIELDS
           !(mask & (mask + 1u)) && (mask & ~(uint32_t)ngb_guest_polls) >= count;
#else
           !(mask & (mask + 1u)) && mask - (ngb_guest_polls & mask) >= count;
#endif
}
