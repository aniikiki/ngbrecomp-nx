/* Run a contact test and its two private helpers with a local register
 * file. The build pins the three bodies by hash. Their memory operations
 * and branch order come directly from the generated guest. */
#include "game_regs.h"
#include <math.h>

extern void ngb_original_triangle(void);

typedef struct {
    uint32_t veax, vecx, vedx, vesp, vebx, vesi, vedi;
    RecompXmm vxmm0, vxmm1, vxmm2, vxmm3, vxmm4, vxmm5, vxmm6, vxmm7;
} ContactRegs;

static inline void contact_entry(uint32_t address) {
    uint64_t n = ngb_reg_entries++;
    ngb_reg_recent[n & 31] = ngb_reg_current_va = address;
    ++ngb_guest_polls;
}

/* Only ordinary RAM reaches this code. Keep possible overlaps between
 * the inputs and the guest's scratch values, including physical aliases. */
typedef float ContactFloat __attribute__((aligned(1), may_alias));
typedef uint32_t ContactWord __attribute__((aligned(1), may_alias));

static inline uint8_t *contact_ptr(uint32_t address) {
    return rx_ram + (address & 0x7fffffffu);
}

static inline RecompXmm contact_vector(uint32_t address) {
    RecompXmm value;
    memcpy(&value, contact_ptr(address), sizeof value);
    return value;
}

#undef MEM32
#undef MEMF
#undef XMM_MEM
#define MEM32(address) (*(ContactWord *)contact_ptr(address))
#define MEMF(address) (*(ContactFloat *)contact_ptr(address))
#define XMM_MEM(address) contact_vector(address)
#include "triangle_steps.inc"

static inline bool contact_ready(void) {
    /* At most four block polls and three entries. Each of the three
     * aligned frames consumes at most 4 + 15 + 32 bytes, plus 8 and 4
     * bytes for the nested calls. Include the incoming argument at +4. */
    const unsigned below = 176;
    if (!can_advance(7) || rx_sp < NGB_VM_BEGIN + below || rx_sp > NGB_VM_END - 8 ||
        !ordinary(rx_sp - below, below + 8) || !ordinary(rx_di, 16))
        return false;

    /* The three vertex pointers are read more than once. Their table
     * must be outside the fixed image scratch slots and all stack writes.
     * Only the pointers need to stay constant. Vertex data is read live. */
    uint32_t face = rx_c & 0x7fffffffu;
    if (face < NGB_VM_BEGIN || !ordinary(rx_c, 12) ||
        (face < rx_sp && face + 12 > rx_sp - below))
        return false;
    return ordinary(MEM32(rx_sp + 4), 16) && ordinary(MEM32(rx_c), 12) &&
           ordinary(MEM32(rx_c + 4), 12) && ordinary(MEM32(rx_c + 8), 12);
}

void ngb_reg_sub_00142910(void) {
    if (!contact_ready()) {
        ngb_original_triangle();
        return;
    }
    ContactRegs r = {
        rx_a, rx_c, rx_d, rx_sp, rx_b, rx_si, rx_di,
        g_xmm0, g_xmm1, g_xmm2, g_xmm3, g_xmm4, g_xmm5, g_xmm6, g_xmm7
    };
    contact_00142910(&r);
    rx_a = r.veax;
    rx_c = r.vecx;
    rx_d = r.vedx;
    rx_sp = r.vesp;
    rx_b = r.vebx;
    rx_si = r.vesi;
    rx_di = r.vedi;
    g_xmm0 = r.vxmm0;
    g_xmm1 = r.vxmm1;
    g_xmm2 = r.vxmm2;
    g_xmm3 = r.vxmm3;
    g_xmm4 = r.vxmm4;
    g_xmm5 = r.vxmm5;
    g_xmm6 = r.vxmm6;
    g_xmm7 = r.vxmm7;
}
