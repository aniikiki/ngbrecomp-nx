/* Short vector routines used in character updates and model preparation.
 * The return registers (including the upper XMM lanes) and the words
 * below ESP are observable by the next lifted routine. */
#include "game_regs.h"

static inline uint32_t word(const uint8_t *p) {
    uint32_t value;
    memcpy(&value, p, 4);
    return value;
}

static inline float32x4_t vector_at(const void *p) {
    float32x4_t value;
    memcpy(&value, p, 16);
    return value;
}

static inline RecompXmm xmm_value(float32x4_t value) {
    RecompXmm xmm;
    memcpy(&xmm, &value, 16);
    return xmm;
}

static inline uint8_t *outside_frame(uint32_t va, unsigned size, const uint8_t *frame, unsigned n) {
    uint8_t *p = ordinary(va, size);
    return p && !overlaps(p, size, frame, n) ? p : NULL;
}

static inline bool copy_transform(void) {
    uint8_t *frame = ordinary(rx_sp - 8, 8);
    uint8_t *src = ordinary(rx_d, 64), *dst = ordinary(rx_c, 64);
    if (!frame || !src || !dst) return false;
    // The guest spills the arguments before loading all four rows.
    const uint32_t args[] = {rx_d, rx_c};
    memcpy(frame, args, 8);
    float32x4_t rows[4];
    memcpy(rows, src, 64);
    g_xmm0 = xmm_value(rows[0]);
    g_xmm1 = xmm_value(rows[1]);
    g_xmm2 = xmm_value(rows[2]);
    g_xmm3 = xmm_value(rows[3]);
    memcpy(dst, rows, 64);
    rx_a = rx_d;
    return true;
}

static inline bool rotate_basis(void) {
    uint8_t *frame = ordinary(rx_sp - 12, 20);
    if (!frame) return false;
    const uint32_t out = word(frame + 16);
    const uint8_t *a = outside_frame(rx_a, 44, frame, 12);
    const uint8_t *b = outside_frame(rx_c, 44, frame, 12);
    uint8_t *dest = outside_frame(out, 44, frame, 12);
    // The title uses a global temporary for an in-place product. Keep
    // its contents current too, without touching the fourth components.
    const bool in_place = out == rx_a || out == rx_c;
    uint8_t *work = in_place ? rx_ram + 0x9501c0 : dest;
    if (!a || !b || !dest || overlaps(work, 44, a, 44) || overlaps(work, 44, b, 44) ||
        (in_place && overlaps(work, 44, dest, 44))) return false;

    float32x4_t right[3] = {0}, rows[3];
    for (unsigned i = 0; i < 3; ++i) memcpy(&right[i], b + 16 * i, 12);
    float last;
    for (unsigned i = 0; i < 3; ++i) {
        float left[3];
        memcpy(left, a + 16 * i, 12);
        float32x4_t x = vmulq_n_f32(right[0], left[0]);
        float32x4_t y = vmulq_n_f32(right[1], left[1]);
        float32x4_t z = vmulq_n_f32(right[2], left[2]);
        last = x[2];
        // Column zero adds y, x, z. The other two add y, z, x.
        float32x4_t middle = vsetq_lane_f32(x[0], z, 0);
        float32x4_t end = vsetq_lane_f32(z[0], x, 0);
        rows[i] = vaddq_f32(vaddq_f32(y, middle), end);
        if (!ngb_arm_finite(rows[i])) return false;
    }
    const uint32_t save[] = {rx_si, rx_di, rx_b};
    memcpy(frame, save, 12);
    for (unsigned i = 0; i < 3; ++i) memcpy(work + 16 * i, &rows[i], 12);
    if (in_place) {
        for (unsigned i = 0; i < 3; ++i) memcpy(dest + 16 * i, &rows[i], 12);
        rx_a = out + 36;
        rx_c = word(dest + 40);
        rx_d = word(dest + 36);
    } else {
        rx_a += 52;
        rx_d = out + 48;
    }
    g_xmm0 = XMM_SCALAR(rows[2][2]);
    g_xmm1 = XMM_SCALAR(last);
    return true;
}

static inline bool normalize_vector(void) {
    uint8_t *frame = ordinary(rx_sp - 16, 16);
    if (!frame || (unsigned)g_fp_top > 7) return false;
    const uint8_t *src = outside_frame(rx_d, 16, frame, 16);
    uint8_t *dst = ordinary(rx_c, 16);
    if (!src || !dst) return false;
    float32x4_t p = vector_at(src), squares = vmulq_f32(p, p);
    float sum = (squares[0] + squares[1]) + squares[2];
    if (!isfinite(sum) || !ngb_arm_finite(p)) return false;
    double length = RECOMP_FP_PC(sqrt((double)sum)), epsilon;
    memcpy(&epsilon, rx_ram + 0x4149e8, 8);
    // A short vector takes a different path with three ordered copies.
    if (!isfinite(epsilon) || epsilon > length || length == 0) return false;
    float scale;
    memcpy(&scale, rx_ram + 0x4148c8, 4);
    scale /= (float)length;
    float32x4_t factor = vdupq_n_f32(scale);
    factor[3] = 0;
    float32x4_t product = vmulq_f32(p, factor);
    if (!ngb_arm_finite(product)) return false;
    const uint32_t save[] = {rx_b, 0, rx_d, rx_c};
    memcpy(frame, save, 16);
    memcpy(frame + 4, &scale, 4);
    g_fp_stack[(g_fp_top + 7) & 7] = length;
    g_fp_stack[(g_fp_top + 6) & 7] = epsilon;
    g_fp_cmp = RECOMP_FCMP(epsilon, length);
    g_xmm0 = xmm_value(product);
    g_xmm1 = xmm_value(factor);
    memcpy(dst, &product, 16);
    rx_a = rx_d;
    return true;
}

static inline bool transform_point(void) {
    const uint8_t *args = ordinary(rx_sp + 4, 12);
    if (!args) return false;
    uint32_t output = word(args), data = word(args + 4), mat = word(args + 8);
    const uint8_t *p = ordinary(data, 12), *m = ordinary(mat, 64);
    uint8_t *dest = ordinary(output, 16);
    if (!p || !m || !dest) return false;
    float xyz[3];
    memcpy(xyz, p, 12);
    float32x4_t x = vmulq_n_f32(vector_at(m), xyz[0]);
    float32x4_t y = vmulq_n_f32(vector_at(m + 16), xyz[1]);
    float32x4_t z = vmulq_n_f32(vector_at(m + 32), xyz[2]);
    float32x4_t result = vaddq_f32(vaddq_f32(vaddq_f32(x, vector_at(m + 48)), y), z);
    if (!ngb_arm_finite(result)) return false;
    g_xmm1 = xmm_value(y);
    g_xmm2 = xmm_value(result);
    g_xmm3 = xmm_value(z);
    memcpy(dest, &result, 16);
    rx_a = output;
    rx_c = mat;
    return true;
}

static inline bool squared_length(void) {
    uint8_t *frame = ordinary(rx_sp - 8, 16);
    if (!frame) return false;
    const uint8_t *src = outside_frame(word(frame + 12), 16, frame, 8);
    if (!src) return false;
    float32x4_t x = vector_at(src), squares = vmulq_f32(x, x);
    float sum = (squares[0] + squares[1]) + squares[2];
    if (!ngb_arm_finite(squares) || !isfinite(sum)) return false;
    uint32_t b = rx_b;
    memcpy(frame, &b, 4);
    memcpy(frame + 4, &sum, 4);
    rx_c = word(frame + 4);
    g_xmm0 = XMM_SCALAR(sum);
    g_xmm1 = xmm_value(vextq_f32(squares, squares, 2));
    return true;
}

static inline float32x4_t yzx(float32x4_t v) {
    return __builtin_shufflevector(v, v, 1, 2, 0, 3);
}

static inline bool accumulate_normal(void) {
    const uint8_t *args = ordinary(rx_sp + 4, 24);
    if (!args) return false;
    uint32_t x = word(args), y = word(args + 4), z = word(args + 8);
    const uint8_t *a = ordinary(word(args + 12), 16), *b = ordinary(word(args + 16), 16);
    const uint8_t *c = ordinary(word(args + 20), 16);
    uint8_t *i = ordinary(x, 16), *j = ordinary(y, 16), *k = ordinary(z, 16);
    if (!a || !b || !c || !i || !j || !k) return false;
    float32x4_t v = vector_at(b);
    float32x4_t ab = vsubq_f32(v, vector_at(a)), bc = vsubq_f32(vector_at(c), v);
    float32x4_t normal = yzx(vsubq_f32(vmulq_f32(ab, yzx(bc)), vmulq_f32(yzx(ab), bc)));
    float32x4_t squares = vmulq_f32(normal, normal);
    squares[0] = (squares[0] + squares[1]) + squares[2];
    uint32x4_t mask;
    memcpy(&mask, rx_ram + 0x404340, 16);
    squares = vreinterpretq_f32_u32(vandq_u32(mask, vreinterpretq_u32_f32(squares)));
    if (!(squares[0] > 0.f)) return false;
    float32x4_t scale = vdupq_n_f32(1.f / sqrtf(squares[0]));
    scale[3] = squares[1];
    normal = vmulq_f32(normal, scale);
    // Shared vertex indices are legal. Load all three old normals first.
    float32x4_t r = vaddq_f32(vector_at(i), normal);
    float32x4_t s = vaddq_f32(vector_at(j), normal);
    float32x4_t t = vaddq_f32(vector_at(k), normal);
    if (!ngb_arm_finite(r) || !ngb_arm_finite(s) || !ngb_arm_finite(t)) return false;
    g_xmm0 = xmm_value(normal);
    g_xmm1 = xmm_value(scale);
    g_xmm2 = xmm_value(r);
    g_xmm3 = xmm_value(s);
    g_xmm4 = xmm_value(t);
    memcpy(i, &r, 16);
    memcpy(j, &s, 16);
    memcpy(k, &t, 16);
    rx_a = x;
    rx_d = y;
    rx_c = z;
    return true;
}

static inline float scalar_at(const uint8_t *p) {
    float value;
    memcpy(&value, p, 4);
    return value;
}

static inline float32x4_t transform_rows(const uint8_t *m, float32x4_t point) {
    float32x4_t x = vmulq_n_f32(vector_at(m), point[0]);
    float32x4_t y = vmulq_n_f32(vector_at(m + 16), point[1]);
    float32x4_t z = vmulq_n_f32(vector_at(m + 32), point[2]);
    return vaddq_f32(vaddq_f32(vaddq_f32(x, vector_at(m + 48)), y), z);
}

// 001D9D20 scales a direction by the distance to the midpoint of two
// transformed points. The second matrix and both point spills survive.
static inline bool midpoint_vector(void) {
    if (rx_sp < NGB_VM_BEGIN + 100 || rx_sp > NGB_VM_END - 20 || (unsigned)g_fp_top > 7)
        return false;
    const uint32_t bp = rx_sp - 4, start = (bp & ~15u) - 80;
    const unsigned span = rx_sp + 20 - start;
    uint8_t *frame = ordinary(start, span);
    if (!frame) return false;
    uint8_t *args = frame + (bp - start);
    uint32_t output = word(args + 8);
    const uint8_t *axis = outside_frame(0x42d330 + (rx_a << 4), 12, frame, span);
    const uint8_t *first = outside_frame(word(args + 12), 64, frame, span);
    const uint8_t *second = outside_frame(word(args + 16), 64, frame, span);
    const uint8_t *point = outside_frame(rx_d, 12, frame, span);
    uint8_t *dst = outside_frame(output, 16, frame, span);
    uint8_t *scratch = rx_ram + 0x950180;
    // The first matrix is copied to scratch before the second matrix
    // or point is read. Keep the guest order for aliases of those inputs.
    if (!axis || !first || !second || !point || !dst ||
        overlaps(second, 64, scratch, 64) || overlaps(point, 12, scratch, 64)) return false;

    // The two MOVSS/SHUFPS pairs select zero in lane three. Its original
    // multiplicand is the previous stack word, including its sign bit.
    float32x4_t input;
    memcpy(&input, axis, 12);
    input[3] = scalar_at(frame + 28);
    float scale = scalar_at(args + 20), reverse = scalar_at(rx_ram + 0x41494c);
    float32x4_t u = vmulq_f32(input, (float32x4_t){scale, scale, scale, 0});
    float32x4_t v = vmulq_f32(u, (float32x4_t){reverse, reverse, reverse, 0});
    float32x4_t a = transform_rows(first, u), b = transform_rows(second, v);
    if (!ngb_arm_finite(u) || !ngb_arm_finite(v) || !ngb_arm_finite(a) || !ngb_arm_finite(b))
        return false;
    float half = scalar_at(rx_ram + 0x4148c0), center[3];
    float32x4_t diff;
    for (unsigned i = 0; i < 3; ++i) {
        center[i] = (b[i] + a[i]) * half;
        diff[i] = scalar_at(point + 4 * i) - center[i];
    }
    diff[3] = scalar_at(rx_ram + 0x4148c8);
    float32x4_t square = vmulq_f32(diff, diff);
    float sum = (square[0] + square[1]) + square[2];
    if (!ngb_arm_finite(square) || !isfinite(sum)) return false;
    double length = RECOMP_FP_PC(sqrt((double)sum));
    float len = (float)length;
    float32x4_t factor = {len, len, len, 0}, direction = u;
    direction[3] = scalar_at(frame + 76);
    float32x4_t result = vmulq_f32(direction, factor);
    if (!ngb_arm_finite(result)) return false;

    const uint32_t saved_bp = g_ebp, saved_b = rx_b, addr = start + 64;
    memcpy(args, &saved_bp, 4);
    memcpy(frame, &saved_b, 4);
    memcpy(frame + 4, &sum, 4);
    memcpy(frame + 8, &addr, 4);
    memcpy(frame + 12, &len, 4);
    memcpy(frame + 16, &a, 16);
    memcpy(frame + 32, &diff, 16);
    memcpy(frame + 48, &b, 16);
    memcpy(frame + 64, &u, 12);
    memcpy(scratch, second, 64);
    memcpy(dst, &result, 16);
    g_ebp = g_seh_ebp = bp;
    g_fp_stack[(g_fp_top + 7u) & 7u] = length;
    g_xmm0 = xmm_value(result);
    g_xmm1 = xmm_value(factor);
    g_xmm2 = XMM_SCALAR(center[2]);
    g_xmm3 = XMM_SCALAR(diff[0]);
    rx_a = addr;
    rx_c = output;
    rx_d = start + 32;
    return true;
}

// The pool holds 2048 matrices in the fixed image. Preserve the original
// REP MOVSD for reverse copies, overlaps, and physical aliases that may
// require renderer dirty notifications.
static inline bool allocate_matrix(void) {
    uint8_t *frame = ordinary(rx_sp - 8, 8);
    uint32_t slot = word(rx_ram + 0x977108);
    if (!frame || slot >= 2048) return false;
    uint32_t address = 0x957100 + 64 * slot;
    if (rx_a) {
        const uint8_t *src = ordinary(rx_a, 64);
        if (g_df || rx_a >= NGB_RAM_BYTES || !src || overlaps(src, 64, frame, 8) ||
            overlaps(src, 64, rx_ram + address, 64)) return false;
        uint32_t di = rx_di;
        memcpy(frame, &di, 4);
        memcpy(rx_ram + address, src, 64);
        rx_c = 0;
    }
    uint32_t si = rx_si;
    memcpy(frame + 4, &si, 4);
    rx_a = address;
    rx_d = ++slot;
    memcpy(rx_ram + 0x977108, &slot, 4);
    return true;
}

// Rotate three components of two rows, preserving the fourth component
// and the guest's x87 rounding and stack residue. The integer variant
// uses a live angle scale and leaves one additional x87 slot modified.
static inline bool rotate_rows(unsigned first, unsigned second, bool scaled) {
    if ((unsigned)g_fp_top > 7 || rx_sp > NGB_VM_END - 8) return false;
    uint8_t *frame = ordinary(rx_sp - 12, 20);
    if (!frame) return false;
    double angle;
    if (scaled) {
        int32_t ticks;
        memcpy(&ticks, frame + 16, 4);
        angle = RECOMP_FP_PC((double)ticks * scalar_at(rx_ram + 0x41495c));
    } else {
        angle = scalar_at(frame + 16);
    }
    if (!isfinite(angle)) return false;

    uint8_t *left = rx_ram + 0x950180 + first * 16;
    uint8_t *right = rx_ram + 0x950180 + second * 16;
    float32x4_t x = {0}, y = {0};
    memcpy(&x, left, 12);
    memcpy(&y, right, 12);
    double cosine = cos(angle), sine = sin(angle);
    float s = (float)sine, c = (float)cosine;
    float32x4_t u = vmulq_n_f32(x, c), v = vmulq_n_f32(y, c);
    float32x4_t a = vaddq_f32(vmulq_n_f32(y, s), u);
    float32x4_t b = vaddq_f32(vmulq_n_f32(x, 0.f - s), v);
    if (!ngb_arm_finite(a) || !ngb_arm_finite(b)) return false;

    memcpy(frame, &c, 4);
    memcpy(frame + 4, left + 4, 8);
    memcpy(frame + 16, &s, 4);
    memcpy(left, &a, 12);
    memcpy(right, &b, 12);
    if (scaled) g_fp_stack[(g_fp_top + 6) & 7] = cosine;
    g_fp_stack[(g_fp_top + 7) & 7] = sine;
    g_xmm0 = XMM_SCALAR(b[2]);
    g_xmm1 = XMM_SCALAR(c);
    g_xmm2 = XMM_SCALAR(b[1]);
    g_xmm3 = XMM_SCALAR(b[0]);
    g_xmm4 = XMM_SCALAR(v[1]);
    g_xmm5 = XMM_SCALAR(v[2]);
    g_xmm6 = XMM_SCALAR(x[0]);
    g_xmm7 = XMM_SCALAR(u[2]);
    return true;
}

// Save the current transform to the guest stack and optionally load another.
// The saved rows and XMM registers are observable even when "src" is null.
static inline bool save_transform(void) {
    if (rx_sp > NGB_VM_END - 8) return false;
    uint8_t *frame = ordinary(rx_sp - 4, 12);
    uint32_t addr = word(rx_ram + 0xd52688) - 64;
    if (!frame) return false;
    uint8_t *dst = outside_frame(addr, 64, frame, 12);
    if (!dst) return false;
    uint32_t next = word(frame + 8);
    const uint8_t *src = next ? ordinary(next, 64) : NULL;
    if (next && !src) return false;
    memcpy(rx_ram + 0xd52688, &addr, 4);
    memcpy(frame, &addr, 4);
    uint8_t *current = rx_ram + 0x950180;
    float32x4_t rows[4];
    memcpy(rows, current, 64);
    memcpy(dst, rows, 64);
    if (src) {
        memcpy(rows, src, 64);
        memcpy(current, rows, 64);
    }
    g_xmm0 = xmm_value(rows[0]);
    g_xmm1 = xmm_value(rows[1]);
    g_xmm2 = xmm_value(rows[2]);
    g_xmm3 = xmm_value(rows[3]);
    rx_a = next;
    rx_c = addr;
    rx_sp += 4; // Callee also pops one stack argument.
    return true;
}

// Each point contributes x * row0 + row3, then y * row1 and z * row2.
// Preserve exact order, including writes to the last two argument slots.
static inline bool transform_three_points(void) {
    if (rx_a != 3 || rx_sp > NGB_VM_END - 8) return false;
    uint8_t *frame = ordinary(rx_sp - 12, 20);
    if (!frame) return false;
    const uint32_t address = word(frame + 16);
    const uint8_t *src = outside_frame(address, 48, frame, 20);
    uint8_t *dst = outside_frame(rx_d, 48, frame, 20);
    const uint8_t *current = rx_ram + 0x950180;
    if (!src || !dst || overlaps(dst, 48, current, 64)) return false;
    if (src != dst && overlaps(src, 48, dst, 48)) return false;

    float32x4_t basis[4], point[3], result[3], part_y, part_z;
    memcpy(basis, current, sizeof basis);
    memcpy(point, src, sizeof point);
    for (unsigned i = 0; i < 3; ++i) {
        float32x4_t x = vmulq_laneq_f32(basis[0], point[i], 0);
        part_y = vmulq_laneq_f32(basis[1], point[i], 1);
        part_z = vmulq_laneq_f32(basis[2], point[i], 2);
        result[i] = vaddq_f32(vaddq_f32(vaddq_f32(x, basis[3]), part_y), part_z);
    }
    if (!ngb_arm_finite(result[0]) || !ngb_arm_finite(result[1]) || !ngb_arm_finite(result[2]))
        return false;
    memcpy(dst, result, sizeof result);
    const uint32_t saved[] = {rx_di, rx_si, address + 32};
    memcpy(frame, saved, sizeof saved);
    rx_a = rx_d + 32;
    rx_c = address + 32;
    rx_d += 48;
    const uint32_t last = rx_a;
    memcpy(frame + 16, &last, 4);
    g_xmm1 = xmm_value(part_y);
    g_xmm2 = xmm_value(result[2]);
    g_xmm3 = xmm_value(part_z);
    rx_sp += 4; // Callee also pops one stack argument.
    return true;
}

// The basis product has four internal polls, the slot allocator has one.
// On any rejection the guest still owns the untouched entry frame.
#define VECTOR_CALL(address, operation, count, entry, fallback) \
    extern void fallback(void); \
    void entry(void) { \
        if (!can_advance(count) || rx_sp < NGB_VM_BEGIN + 16 || rx_sp >= NGB_VM_END || !(operation)) { \
            fallback(); \
            return; \
        } \
        ngb_reg_current_va = ngb_reg_recent[ngb_reg_entries++ & 31] = 0x##address; \
        ngb_guest_polls += count; \
        rx_sp += 4; \
    }

#define VECTOR_ENTRY(address, operation, count) \
    VECTOR_CALL(address, operation(), count, ngb_reg_sub_##address, ngb_original_##address)
VECTOR_ENTRY(000110D0, squared_length, 1)
VECTOR_ENTRY(00011110, transform_point, 1)
VECTOR_ENTRY(001BB990, accumulate_normal, 1)
VECTOR_ENTRY(00303DA0, copy_transform, 1)
VECTOR_ENTRY(00303F90, rotate_basis, 5)
VECTOR_ENTRY(00304FD0, normalize_vector, 1)
// The two direct calls in 001D9610 use a local branch in the same unit.
VECTOR_CALL(001D9D20, midpoint_vector(), 1, ngb_model_midpoint, ngb_reg_sub_001D9D20)
#undef VECTOR_ENTRY
#define MOTION_ENTRY(address, operation, count) \
    VECTOR_CALL(address, operation, count, __wrap_ngb_reg_sub_##address, __real_ngb_reg_sub_##address)
MOTION_ENTRY(00077270, allocate_matrix(), 2)
MOTION_ENTRY(00305870, save_transform(), 1)
MOTION_ENTRY(00305D60, transform_three_points(), 4)
MOTION_ENTRY(003068E0, rotate_rows(1, 2, false), 1)
MOTION_ENTRY(00306AE0, rotate_rows(2, 0, false), 1)
MOTION_ENTRY(00306CE0, rotate_rows(0, 1, false), 1)
MOTION_ENTRY(003067E0, rotate_rows(1, 2, true), 1)
MOTION_ENTRY(003069E0, rotate_rows(2, 0, true), 1)
MOTION_ENTRY(00306BE0, rotate_rows(0, 1, true), 1)
#undef MOTION_ENTRY
#undef VECTOR_CALL

// 001D9610 passes two adjacent matrices from its own frame to 00304820.
// Only combine the six entries when none of their polls can run guest code.
static inline bool blend_pose(void) {
    if (!can_advance(11) || (rx_sp & 15) || (unsigned)g_fp_top > 7 ||
        rx_sp < NGB_VM_BEGIN + 104 || rx_sp > NGB_VM_END - 320 || rx_si != rx_sp + 112)
        return false;
    uint8_t *bottom = ordinary(rx_sp - 104, 424);
    if (!bottom) return false;
    uint8_t *stack = bottom + 104, *frame = bottom + 40;
    if (word(stack + 4) != rx_sp + 256 || word(stack + 8) != rx_sp + 176) return false;
    uint32_t save = word(rx_ram + 0xd52688) - 64;
    if (save < 0x950240 || save > 0x950480) return false;

    float32x4_t a[4], b[4], ab[4];
    memcpy(a, stack + 176, 64);
    memcpy(b, stack + 112, 64);
    float32x4x2_t xy = vtrnq_f32(a[0], a[1]), zw = vtrnq_f32(a[2], a[3]);
    float32x4_t transpose[] = {
        vcombine_f32(vget_low_f32(xy.val[0]), vget_low_f32(zw.val[0])),
        vcombine_f32(vget_low_f32(xy.val[1]), vget_low_f32(zw.val[1])),
        vcombine_f32(vget_high_f32(xy.val[0]), vget_high_f32(zw.val[0])),
        vcombine_f32(vget_high_f32(xy.val[1]), vget_high_f32(zw.val[1]))
    };
    for (unsigned i = 0; i < 4; ++i) {
        float32x4_t r = vmulq_laneq_f32(transpose[0], b[i], 0);
        r = vaddq_f32(r, vmulq_laneq_f32(transpose[1], b[i], 1));
        r = vaddq_f32(r, vmulq_laneq_f32(transpose[2], b[i], 2));
        ab[i] = vaddq_f32(r, vmulq_laneq_f32(transpose[3], b[i], 3));
        if (!ngb_arm_finite(ab[i])) return false;
    }

    float one = scalar_at(rx_ram + 0x4148c8), half = scalar_at(rx_ram + 0x4148c0);
    float weight = scalar_at(stack + 12);
    double trace = RECOMP_FP_PC((double)ab[0][0] + ab[1][1]);
    trace = RECOMP_FP_PC(trace + ab[2][2]);
    trace = RECOMP_FP_PC(trace - one);
    float cosine = (float)RECOMP_FP_PC(trace * half);
    float32x4_t axis = {ab[1][2] - ab[2][1], ab[2][0] - ab[0][2],
                        ab[0][1] - ab[1][0], scalar_at(frame + 44)};
    float32x4_t square = vmulq_f32(axis, axis);
    float sum = (square[0] + square[1]) + square[2];
    double length = RECOMP_FP_PC(sqrt((double)sum)), epsilon;
    memcpy(&epsilon, rx_ram + 0x4149e8, 8);
    if (!isfinite(epsilon) || !isfinite(sum) || !isfinite(weight) ||
        !isfinite(cosine) || !ngb_arm_finite(axis)) return false;
    if (epsilon <= length) {
        if (length == 0) return false;
        float scale = one / (float)length;
        float32x4_t factor = {scale, scale, scale, 0};
        axis = vmulq_f32(axis, factor);
        if (!ngb_arm_finite(axis)) return false;
    }
    double radians = atan2(RECOMP_FP_PC(length * half), (double)cosine);
    float angle = (float)RECOMP_FP_PC(radians * weight);
    if (!isfinite(angle)) return false;
    double sine = sin((double)angle);
    float sn = (float)sine, cs = (float)cos((double)angle);
    float x = axis[0], y = axis[1], z = axis[2];
    float sx = x * sn, sy = y * sn, sz = z * sn;
    float tx = x * (one - cs), ty = y * (one - cs), tz = z * (one - cs);
    float32x4_t basis[3] = {
        {tx*x + cs, tx*y + sz, tx*z - sy, 0},
        {ty*x - sz, ty*y + cs, ty*z + sx, 0},
        {tz*x + sy, tz*y - sx, tz*z + cs, 0}
    };
    // In 00303F90 the first column adds Y, X, Z and the rest add Y, Z, X.
    float32x4_t right[3], result[4];
    for (unsigned i=0;i<3;++i) right[i] = vsetq_lane_f32(0,a[i],3);
    for (unsigned i=0;i<3;++i) {
        float32x4_t u = vmulq_laneq_f32(right[0], basis[i], 0);
        float32x4_t v = vmulq_laneq_f32(right[1], basis[i], 1);
        float32x4_t w = vmulq_laneq_f32(right[2], basis[i], 2);
        v = vaddq_f32(v, vsetq_lane_f32(u[0], w, 0));
        result[i] = vaddq_f32(v, vsetq_lane_f32(w[0], u, 0));
        result[i][3] = a[i][3];
        if (!ngb_arm_finite(result[i])) return false;
    }
    float32x4_t dst = vmulq_n_f32(vsetq_lane_f32(0, b[3], 3), weight);
    float32x4_t src = vmulq_n_f32(vsetq_lane_f32(0, a[3], 3), one - weight);
    result[3] = vsetq_lane_f32(one, vaddq_f32(src,dst), 3);
    if (!ngb_arm_finite(result[3])) return false;

    // Keep every spill observable by the caller. The matrix stack pointer
    // and current transform have their entry values after 00305950.
    const uint32_t spill[] = {rx_si,rx_sp+176,rx_sp-32,0x0030430a,0x950180};
    memcpy(bottom,spill,sizeof spill);
    memcpy(bottom+20,&sy,4);
    memcpy(bottom+24,&sz,4);
    memcpy(bottom+28,&sx,4);
    const uint32_t restore[] = {save,0x00304a95,rx_di,rx_b};
    memcpy(bottom+32,restore,sizeof restore);
    memcpy(frame+16,&angle,4);
    uint32_t address=rx_sp-32;
    memcpy(frame+20,&address,4);
    memcpy(frame+24,&sum,4);
    memcpy(frame+28,&sn,4);
    memcpy(frame+32,&axis,16);
    memcpy(stack-4,&g_ebp,4);
    memcpy(rx_ram+save,rx_ram+0x950180,64);
    memcpy(rx_ram+0x950200,basis,48);
    for (unsigned i=0;i<3;++i) memcpy(rx_ram+0x9501c0+16*i,&result[i],12);
    memcpy(stack+256,result,64);

    g_ebp=g_seh_ebp=rx_sp-4;
    g_fp_cmp=RECOMP_FCMP(epsilon,length);
    g_fp_stack[(g_fp_top+7)&7]=sine;
    g_fp_stack[(g_fp_top+6)&7]=cosine;
    g_xmm0=xmm_value(vector_at(rx_ram+0x950180));
    g_xmm1=xmm_value(vector_at(rx_ram+0x950190));
    g_xmm2=xmm_value(vector_at(rx_ram+0x9501a0));
    g_xmm3=xmm_value(vector_at(rx_ram+0x9501b0));
    g_xmm4=XMM_SCALAR(dst[1]);
    g_xmm5=XMM_SCALAR(y);
    g_xmm6=XMM_SCALAR(z);
    g_xmm7=XMM_SCALAR(sx);
    rx_a=rx_c=save;
    rx_d=word(stack+256+36);
    rx_sp+=4;
    static const uint32_t sequence[]={0x304820,0x328232,0x304fd0,0x3041d0,0x303f90,0x305950};
    for(unsigned i=0;i<6;i++) ngb_reg_recent[(ngb_reg_entries+i)&31]=sequence[i];
    ngb_reg_current_va=0x305950;
    ngb_reg_entries+=6;
    ngb_guest_polls+=11;
    return true;
}

extern void ngb_reg_sub_00304820(void);
void ngb_model_blend(void) {
    if (!blend_pose()) ngb_reg_sub_00304820();
}
