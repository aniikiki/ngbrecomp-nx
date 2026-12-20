/* Product used when preparing shader constants. Each four-element dot
 * product has its own x87 rounding and a visible stack. Keep their exact
 * evaluation order and the physical slots left by the last dot product. */
#include "game_regs.h"

extern void __real_ngb_reg_sub_0037A5C5(void);

static inline bool product(void) {
    // Entry, four rows and sixteen dot products all poll. The column
    // path for output == right also polls before selecting that path.
    const uint64_t ticket = ngb_guest_polls;
    unsigned t = g_fp_top;
    if (!can_advance(21) || t > 7) return false;
    unsigned char *frame = ordinary(rx_sp - 80, 96);
    if (!frame) return false;
    uint32_t args[3];
    memcpy(args, frame + 84, sizeof args);
    const uint32_t dest = args[0], left = args[1], right = args[2];
    if (dest == right) return false;
    unsigned char *a = ordinary(left, 64), *b = ordinary(right, 64), *d = ordinary(dest, 64);
    if (!a || !b || !d || (a != d && overlaps(a, 64, d, 64)) || overlaps(b, 64, d, 64) ||
        overlaps(a, 64, frame, 96) || overlaps(b, 64, frame, 96) || overlaps(d, 64, frame, 96))
        return false;
    float32x4_t x[4], y[4], result[4];
    memcpy(x, a, 64);
    memcpy(y, b, 64);
    uint32x4_t valid = vdupq_n_u32(~0u);
    for (unsigned i = 0; i < 4; ++i)
        valid = vandq_u32(valid, vandq_u32(ngb_arm_dot_range(x[i]), ngb_arm_dot_range(y[i])));
    if (!vminvq_u32(valid)) return false;

    double fp[8];
    for (unsigned i = 0; i < 4; ++i) fp[i] = x[3][3-i];
    if (!(g_fp_control_word & 0x300u)) {
        for (unsigned i = 0; i < 4; ++i) {
            float32x4_t p0 = vmulq_laneq_f32(y[0], x[i], 0), p1 = vmulq_laneq_f32(y[1], x[i], 1);
            float32x4_t p2 = vmulq_laneq_f32(y[2], x[i], 2), p3 = vmulq_laneq_f32(y[3], x[i], 3);
            float32x4_t odd = vaddq_f32(p1, p3);
            result[i] = vaddq_f32(vaddq_f32(p2, p0), odd);
            if (i == 3) {
                fp[4] = p0[3]; fp[5] = p3[3]; fp[6] = odd[3]; fp[7] = result[i][3];
            }
        }
    } else {
        for (unsigned j = 0; j < 2; ++j) {
            float64x2_t rows[4];
            for (unsigned i = 0; i < 4; ++i)
                rows[i] = vcvt_f64_f32(j ? vget_high_f32(y[i]) : vget_low_f32(y[i]));
            for (unsigned i = 0; i < 4; ++i) {
                float64x2_t p0 = vmulq_n_f64(rows[0], x[i][0]), p1 = vmulq_n_f64(rows[1], x[i][1]);
                float64x2_t p2 = vmulq_n_f64(rows[2], x[i][2]), p3 = vmulq_n_f64(rows[3], x[i][3]);
                float64x2_t odd = vaddq_f64(p1, p3), sum = vaddq_f64(vaddq_f64(p2, p0), odd);
                float32x2_t pair = vcvt_f32_f64(sum);
                memcpy((uint8_t*)&result[i] + j * 8, &pair, 8);
                if (j && i == 3) {
                    fp[4] = p0[1]; fp[5] = p3[1]; fp[6] = odd[1]; fp[7] = sum[1];
                }
            }
        }
    }
    ngb_reg_current_va = ngb_reg_recent[ngb_reg_entries++ & 31] = 0x0037a5c5;
    ngb_guest_polls = ticket + 21;
    const uint32_t spills[3] = {rx_di, rx_si, rx_b};
    memcpy(frame, spills, sizeof spills);
    memcpy(frame + 76, &g_ebp, 4);
    g_ebp = g_seh_ebp = rx_sp - 4;
    for (unsigned i = 0; i < 8; ++i) g_fp_stack[(t+i)&7] = fp[i];
    memcpy(d, result, 64);
    rx_a = dest;
    rx_c = left + 64;
    rx_d = right;
    rx_sp += 16;
    return true;
}

void __wrap_ngb_reg_sub_0037A5C5(void) {
    if (!product()) __real_ngb_reg_sub_0037A5C5();
}
