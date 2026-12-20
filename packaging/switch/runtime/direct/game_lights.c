/* 00317DC0 prepares one light in the table used by 00317D10. The
 * descriptor, jump table, scale factors and source angles are all live.
 * Validate a whole entry at a time, including the guest stack below ESP. */
#include "game_regs.h"

extern void __real_ngb_reg_sub_00317DC0(void);
extern double ngb_light_cos(double), ngb_light_sin(double);

static inline uint32_t word(const uint8_t *p) {
    uint32_t value;
    memcpy(&value, p, 4);
    return value;
}

static inline float scalar(const uint8_t *p) {
    float value;
    memcpy(&value, p, 4);
    return value;
}

static inline void put_word(uint8_t *p, uint32_t value) { memcpy(p, &value, 4); }
static inline void put_float(uint8_t *p, float value) { memcpy(p, &value, 4); }

/* Only reached for the bounded colour inputs in prepare_light. The
 * three 0036FDB8 calls use the same scratch frame. The rounded value,
 * the input spill and the two x87 slots are overwritten on each call.
 * The last nonzero rounded channel leaves its residual at scratch[0]. */
static inline void ambient_channels(const uint8_t *src, uint8_t *frame,
                                    uint32_t low, uint32_t bp, unsigned t) {
    const float scale = scalar(rx_ram + 0x414920);
    const unsigned control = g_fp_control_word;
    uint8_t *scratch = frame - 48;
    uint32_t rgb = 0xff;
    unsigned polls = 3;
    for (unsigned i = 1; i <= 3; ++i) {
        const double value = RECOMP_FP_PC((double)scalar(src + i * 4) * scale);
        const int64_t n = recomp_fist(value, control, 64);
        // FCVT also contributes to FPSR for the overwritten spills.
        float stored;
        __asm__ volatile("fcvt %s0, %d1" : "=w"(stored) : "w"(value));
        double top = value;
        int64_t result = n;
        if (n) {
            const double delta = value - (double)n;
            const float residual = (float)delta;
            top = (control & 0x300u) ? delta : (double)residual;
            put_float(scratch, residual);
            ++polls;
            // The CRT branches on the two single-precision sign bits.
            // Either signed zero in the residual leaves n unchanged.
            uint32_t in, rest;
            memcpy(&in, &stored, 4);
            memcpy(&rest, &residual, 4);
            if ((rest ^ (in & 0x80000000u)) > 0x80000000u)
                result += (in >> 31) ? 1 : -1;
        }
        rgb = (rgb << 8) | ((uint32_t)result & 255u);
        if (i == 3) {
            memcpy(scratch + 16, &n, 8);
            put_float(scratch + 24, stored);
            g_fp_stack[(t + 7) & 7] = top;
            g_fp_stack[(t + 6) & 7] = (double)n;
            rx_d = (uint64_t)result >> 32;
            rx_c = rgb & 255u;
        }
    }
    put_word(frame - 4, 0x317e20);
    put_word(frame - 8, bp);
    g_ebp = g_seh_ebp = low - 8;
    for (unsigned i = 0; i < 3; ++i)
        ngb_reg_recent[ngb_reg_entries++ & 31] = 0x36fdb8;
    ngb_reg_current_va = 0x36fdb8;
    ngb_guest_polls += polls;
    put_word(rx_ram + 0x9ac480, rgb);
}

static inline bool prepare_light(void) {
    const uint32_t slot = rx_a, offset = slot * 124;
    const unsigned t = g_fp_top;
    // No internal polls except the three conversions on light zero. Each
    // of those has an entry checkpoint and at most one residual check.
    if (slot >= 8 || t > 7 || !can_advance(slot ? 1 : 7)) return false;
    const uint32_t bp = rx_sp - 4, low = (bp & ~15u) - 32;
    const unsigned size = rx_sp - low;
    const uint8_t *src = ordinary(rx_si, 76);
    uint8_t *out = ordinary(0x9ac0a0 + offset, 124);
    uint8_t *frame = ordinary(low, size);
    // A stack in the static image could overwrite the constants or table.
    if (!src || !frame || !out || frame < rx_ram + NGB_VM_BEGIN ||
        overlaps(src, 76, frame, size) || overlaps(src, 76, out, 124)) return false;
    if (!slot) {
        if (ngb_reg_entries > UINT64_MAX - 4) return false;
        const uint8_t *full = ordinary(low - 48, size + 48);
        if (!full || overlaps(full, size + 48, src, 76) ||
            overlaps(src, 76, rx_ram + 0x9ac480, 4)) return false;
        // Keep every conversion in the finite, small-integer path.
        if ((word(rx_ram + 0x414920) & 0x7fffffff) > 0x43800000u) return false;
        for (int i = 1; i <= 3; ++i)
            if ((word(src + 4*i) & 0x7fffffff) > 0x49800000u) return false;
    }
    unsigned kind = word(src);
    if (kind > 3) return false;
    unsigned target = word(rx_ram + 0x317fe8 + kind * 4);
    if (target != 0x317e3d && target != 0x317e54 && target != 0x317e71 && target != 0x317e8e)
        return false;

    ngb_reg_current_va = ngb_reg_recent[ngb_reg_entries++ & 31] = 0x317dc0;
    ++ngb_guest_polls;
    put_word(frame, rx_di);
    put_word(frame + 4, rx_b);
    put_word(frame + size - 4, g_ebp);
    g_ebp = g_seh_ebp = bp;
    if (!slot) ambient_channels(src, frame, low, bp, t);
    rx_sp = bp + 8;
    if (target == 0x317e3d) {
        rx_a = 0;
        put_word(out, 0);
        put_word(out + 120, 0);
        return true;
    }

    unsigned index = target == 0x317e54 ? 0 : target == 0x317e71 ? 1 : 2;
    put_word(out + 120, 1);
    put_word(out, word(rx_ram + 0x44d3a4 + 4*index));
    if (index == 2) {
        put_word(out + 80, word(rx_ram + 0x4148c8));
        memcpy(out + 96, src + 68, 8);
    }
    float m = scalar(rx_ram + 0x414abc);
    put_float(out + 104, m);
    put_float(out + 108, m);
    put_float(out + 112, m);
    memcpy(out + 4, src + 16, 12);
    float r = scalar(src + 16) * m, g = scalar(src + 20) * m, b = scalar(src + 24) * m;
    put_float(out + 20, r);
    put_float(out + 24, g);
    put_float(out + 28, b);

    // The cosine sees the x87 pitch. The sine reloads the binary32 spill.
    const double scale = scalar(rx_ram + 0x41495c);
    float yaw = (float)RECOMP_FP_PC((double)(int32_t)(word(src + 32) - 0x8000u) * scale);
    double pitch = RECOMP_FP_PC((double)(int32_t)word(src + 28) * scale);
    float saved_pitch = (float)pitch;
    put_float(frame + 12, yaw);
    put_float(frame + 8, saved_pitch);
    double cp = ngb_light_cos(pitch);
    double x = RECOMP_FP_PC(ngb_light_sin(yaw) * cp);
    double y = -ngb_light_sin(saved_pitch);
    double z = RECOMP_FP_PC(ngb_light_cos(yaw) * cp);
    g_fp_stack[(t + 7) & 7] = cp;
    g_fp_stack[(t + 6) & 7] = y;
    g_fp_stack[(t + 5) & 7] = x;
    g_fp_stack[(t + 4) & 7] = z;
    put_float(frame + 24, (float)z);
    put_float(out + 64, (float)x);
    put_float(out + 68, (float)y);
    put_float(out + 72, (float)z);
    memcpy(out + 52, src + 48, 12);
    put_word(out + 76, word(src + 64));
    memcpy(out + 84, src + 36, 12);
    g_xmm0 = XMM_SCALAR(scalar(src + 40));
    g_xmm1 = XMM_SCALAR(scalar(src + 44));
    g_xmm2 = XMM_SCALAR(g);
    g_xmm3 = XMM_SCALAR(r);
    rx_a = offset;
    rx_c = word(src + 36);
    rx_d = word(src + 64);
    return true;
}

void __wrap_ngb_reg_sub_00317DC0(void) {
    if (!prepare_light()) __real_ngb_reg_sub_00317DC0();
}
