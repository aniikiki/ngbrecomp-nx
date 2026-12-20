#include "game_regs.h"

extern void ngb_reg_sub_002E4470(void);

// The zero-output loop at 002E3B90 pushes the same point for each box.
// A collision or a scheduler handoff must use the single-box path. Keep the
// last stack image, all checkpoint history and the guest SIMD exit state.
static inline bool consecutive_misses(void) {
    if (!can_advance(3) || rx_sp > NGB_VM_END - 20 || rx_sp < NGB_VM_BEGIN + 64 ||
        rx_a < 0x8000 || rx_a > NGB_VM_BEGIN - 12 || NGB_ENTRY_OVERFLOW(32))
        return false;
    uint32_t local = ((rx_sp - 4u) & ~15u) - 32;
    uint8_t *tmp = ordinary(local, rx_sp + 20u - local);
    if (!tmp) return false;
    uint8_t *stack = tmp + (rx_sp - local);
    uint32_t slots[5];
    memcpy(slots, stack, 20);
    if (slots[0] != 0x2e3b9e || slots[1] != rx_si || slots[2] || slots[3] || slots[4])
        return false;
    unsigned left = ngb_poll_mask & ~(unsigned)ngb_guest_polls;
    if (left > 63) left = 63;
    float point[3], size[3];
    memcpy(point, rx_ram + rx_a, 12);
    uint32_t address = rx_si, count = 0, used = 0, axis = 0;
    bool zero = false;
    float32x4_t v = vdupq_n_f32(0), z = v;
    while (address >= 0x8000 && address <= NGB_VM_BEGIN - 0x191) {
        const uint8_t *box = rx_ram + address;
        if (box[0xc0] >= 5) break;
        float center[3], dims[3];
        float32x4_t m[3];
        memcpy(m, box + 0x40, 48);
        memcpy(center, box + 0x80, 12);
        memcpy(dims, box + 0x90, 12);
        float32x4_t x = vmulq_n_f32(m[0], point[0] - center[0]);
        float32x4_t y = vmulq_n_f32(m[1], point[1] - center[1]);
        float32x4_t zz = vmulq_n_f32(m[2], point[2] - center[2]);
        float32x4_t q = vaddq_f32(vaddq_f32(x, y), zz);
        if (!ngb_arm_finite(q)) break;
        unsigned n = 0, cost = count ? 2 : 1;
        bool clear = !(q[0] > dims[0]);
        if (clear && q[0] >= 0) {
            n = 1;
            if (!(q[1] > dims[1]) && q[1] >= 0) {
                n = 2;
                if (!(q[2] > dims[2])) {
                    if (q[2] >= 0 || used + cost == left) break;
                    ++cost;
                }
            }
        }
        zero |= clear;
        memcpy(size, dims, 12);
        v = q; z = zz; axis = n;
        used += cost;
        ++count;
        if (used + 2 > left || box[0x190] == 0xff) break;
        address += 0xd0;
    }
    if (!count) return false;
    uint32_t final = rx_si + (count - 1) * 0xd0;
    uint32_t saved = count == 1 ? g_ebp : rx_sp - 4;
    memcpy(stack - 4, &saved, 4);
    g_seh_ebp = g_ebp = rx_sp - 4;
    memcpy(stack + 4, &final, 4);
    rx_a = (local + 16) & ~255u;
    rx_c = final + 0x40;
    const uint32_t args[] = {local + 16, rx_c, local + 16};
    memcpy(tmp + 4, args, 12);
    memcpy(tmp + 16, &v, 12);
    memcpy(tmp + 28, rx_ram + 0x4148c8, 4);
    g_xmm0 = XMM_SCALAR(size[2]);
    g_xmm1 = XMM_SCALAR(size[0]);
    if (axis) g_xmm2 = XMM_SCALAR(size[1]);
    else {
        memcpy(&g_xmm2, (const uint8_t *)&v + 8, 8);
        g_xmm2.q[1] = g_xmm2.q[0];
    }
    if (axis == 2) g_xmm3 = XMM_SCALAR(v[2]);
    else memcpy(&g_xmm3, &z, 16);
    g_xmm4 = XMM_SCALAR(axis ? v[1] : size[0]);
    g_xmm5 = XMM_SCALAR(v[0]);
    g_xmm6 = XMM_SCALAR(size[1]);
    if (zero) g_xmm7 = XMM_ZERO();
#ifndef NGB_FAULT_ONLY
    const uint64_t start = ngb_reg_entries;
    for (unsigned j = 0; j < count; ++j)
        ngb_reg_recent[(start + j) & 31] = 0x2e4470;
    ngb_reg_current_va = 0x2e4470;
    ngb_reg_entries += count;
#endif
    ngb_guest_polls += used;
    rx_b += count - 1;
    rx_d = rx_si = final;
    rx_sp += 4;
    return true;
}

void ngb_box_strip(void) {
    if (!consecutive_misses()) ngb_reg_sub_002E4470();
}
