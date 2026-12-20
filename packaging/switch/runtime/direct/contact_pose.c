/* The inner loop of 0013D330 prepares one bone transform per contact.
 * 00140AF0 immediately transforms the sphere into that local space. Keep
 * the two operations together when all memory and poll checks succeed. */
#include "game_regs.h"

static inline uint32_t word(const void *ptr) {
    uint32_t value;
    memcpy(&value, ptr, 4);
    return value;
}
static inline void put(void *ptr, uint32_t value) {
    memcpy(ptr, &value, 4);
}
static inline RecompXmm guest(float32x4_t v) {
    RecompXmm result;
    memcpy(&result, &v, sizeof result);
    return result;
}

/* The call frame has already been built. A false return continues at
 * the retained CALL with precisely that frame and the two prior entries. */
static inline bool reject_sphere(uint32_t sphere, uint32_t bounds, float32x4_t origin,
                                 float32x4_t first, float32x4_t second, float32x4_t third) {
    if (!can_advance(4) || rx_sp < NGB_VM_BEGIN + 132 ||
        sphere < rx_sp + 36 || sphere > NGB_VM_END - 16 || bounds < 0x80000000u)
        return false;
    const uint32_t base = ((rx_sp - 4) & ~15u) - 64;
    const uint32_t bottom = base - 48;
    const unsigned length = rx_sp + 36 - bottom;
    uint8_t *tmp = ordinary(bottom, length);
    const uint8_t *point = ordinary(sphere, 16);
    const uint8_t *box = ordinary(bounds, 44);
    if (!tmp || !point || !box) return false;
    uint8_t *frame = tmp + 48;
    uint8_t *stack = tmp + (rx_sp - bottom);
    /* The caller verified the 80 bytes of pose at parent ESP + 32. */
    const uint32_t position = rx_sp + 36 + 32;
    uint8_t *pose = stack + 36 + 32;
    if (overlaps(pose, 80, point, 16) || overlaps(box, 44, pose, 80) ||
        overlaps(box, 44, tmp, length) || overlaps(box, 44, rx_ram + 0x950180, 64) ||
        overlaps(box, 44, rx_ram + 0xdb67c0, 4))
        return false;

    float32x4_t rows[4], p, t;
    float low[3], size[3];
    rows[0] = first;
    rows[1] = second;
    rows[2] = third;
    t = origin;
    memcpy(&p, point, 16);
    memcpy(low, box + 16, 12);
    memcpy(size, box + 32, 12);
    // Transpose just the three spatial lanes. The fourth lanes of the
    // input rows survive independently, even for non-finite bit patterns.
    float32x4_t xy = vzip1q_f32(rows[0], rows[1]);
    float32x4_t zw = vzip2q_f32(rows[0], rows[1]);
    float32x4_t tail = vzip1q_f32(rows[2], vextq_f32(zw, zw, 2));
    rows[0] = vcombine_f32(vget_low_f32(xy), vget_low_f32(tail));
    rows[1] = vcombine_f32(vget_high_f32(xy), vget_high_f32(tail));
    rows[2] = vcombine_f32(vget_low_f32(zw), vget_high_f32(rows[2]));
    t[3] = 0;
    t = vsubq_f32(vdupq_n_f32(0), t);
    float32x4_t a = vmulq_laneq_f32(rows[0], t, 0);
    float32x4_t b = vmulq_laneq_f32(rows[1], t, 1);
    float32x4_t c = vmulq_laneq_f32(rows[2], t, 2);
    rows[3] = vaddq_f32(vaddq_f32(a, b), c);
    uint32_t one = word(rx_ram + 0x4148c8);
    memcpy((uint8_t *)&rows[3] + 12, &one, 4);
    a = vaddq_f32(vmulq_laneq_f32(rows[0], p, 0), rows[3]);
    b = vmulq_laneq_f32(rows[1], p, 1);
    c = vmulq_laneq_f32(rows[2], p, 2);
    float32x4_t local = vaddq_f32(vaddq_f32(a, b), c);
    float bias;
    memcpy(&bias, rx_ram + 0x4149c4, 4);
    float radius = p[3] + bias;
    if (!ngb_arm_finite(local) || !isfinite(radius)) return false;

    /* Later axes may contain exceptional values. Preserve the guest's
     * comparison order, including which subtraction leaves XMM2. */
    float distance, upper;
    for (unsigned i = 0; ; ++i) {
        distance = low[i] - local[i];
        upper = (size[i] + distance) + radius;
        if (!isfinite(upper)) return false;
        if (upper < 0) break;
        distance -= radius;
        if (!isfinite(distance)) return false;
        if (distance > 0) break;
        if (i == 2) return false;
    }

    /* Restore all visible spills from 00140AF0, 003059A0 and 003066B0. */
    put(stack - 4, g_ebp);
    put(frame, rx_di);
    put(frame + 4, rx_si);
    put(frame + 8, rx_b);
    put(rx_ram + 0xdb67c0, 0);
    put(frame - 4, 0x140b25);
    put(frame - 8, rx_sp - 4);
    put(tmp + 8, 0x9501b0);
    put(tmp + 12, bottom + 16);
    memcpy(tmp + 16, &t, 12);
    put(pose + 12, one);
    memcpy(rx_ram + 0x950180, rows, 64);
    put(frame + 0x14, base + 0x30);
    memcpy(frame + 0x30, &local, 12);
    memcpy(frame + 0x3c, point + 12, 4);
    g_ebp = g_seh_ebp = base - 8;
    g_xmm0 = XMM_SCALAR(radius);
    g_xmm1 = XMM_ZERO();
    g_xmm2 = XMM_SCALAR(distance);
    g_xmm3 = XMM_SCALAR(p[3]);
    g_xmm4 = XMM_SCALAR(upper);
#ifndef NGB_FAULT_ONLY
    uint64_t n = ngb_reg_entries;
    ngb_reg_recent[n & 31] = 0x140af0;
    ngb_reg_recent[(n + 1) & 31] = 0x3059a0;
    ngb_reg_recent[(n + 2) & 31] = ngb_reg_current_va = 0x3066b0;
    ngb_reg_entries = n + 3;
#endif
    ngb_guest_polls += 4;
    rx_a = 0;
    rx_c = 0x950180;
    rx_d = position;
    rx_sp += 4;
    return true;
}

enum ContactPath { RETAINED, REJECTED, PREPARED };

enum ContactPath ngb_contact_pose(uint32_t bp) {
next_row:
    if (!can_advance(2) || rx_sp < NGB_VM_BEGIN + 36 || rx_sp > NGB_VM_END - 112 ||
        rx_b < 0x7a79c6u || rx_b >= 0x800000u)
        return RETAINED;
    uint8_t *call = ordinary(rx_sp - 36, 148);
    const uint8_t *desc = ordinary(rx_si, 38);
    if (!desc || !call || overlaps(call, 148, desc, 38) || word(call + 36 + 28) != rx_sp + 48)
        return RETAINED;

    uint8_t *sp = call + 36;
    uint8_t *result = rx_ram + 0x950180;
    const uint8_t *row = rx_ram + rx_b;
    const uint32_t actor = 0x4b4e50 + row[0] * 0x2800u;
    uint8_t *root = rx_ram + actor;
    uint8_t *pos = root + 0x8c0;
    uint16_t index;
    memcpy(&index, row - 2, 2);
    /* The largest byte actor and 16-bit bone index still address the
     * fixed image. The position's fourth word is changed by 003059A0. */
    const uint8_t *bone = root + (index + 3u) * 64u;
    if (overlaps(bone, 64, result, 64) || overlaps(bone, 64, pos, 16) ||
        overlaps(desc, 38, result, 64) || overlaps(desc, 38, pos, 16))
        return RETAINED;

    float32x4_t a[4], b[4], v[4], last;
    memcpy(a, bone, 64);
    memcpy(b, root, 64);
    memcpy(&b[3], pos, 12);
    for (unsigned i = 0; i < 4; ++i) {
        float32x4_t x = vmulq_laneq_f32(b[0], a[i], 0);
        float32x4_t y = vmulq_laneq_f32(b[1], a[i], 1);
        float32x4_t z = vmulq_laneq_f32(b[2], a[i], 2);
        last = vmulq_laneq_f32(b[3], a[i], 3);
        v[i] = vaddq_f32(vaddq_f32(vaddq_f32(x, y), z), last);
        if (!ngb_arm_finite(v[i])) return RETAINED;
    }
    const uint32_t one = word(rx_ram + 0x4148c8);
    // The guest writes three lanes over each of the first three rows.
    // Preserve the existing fourth lane and the final row verbatim.
    uint32x4_t saved[4];
    memcpy(saved, rx_ram + 0x950140, sizeof saved);
    for (unsigned i = 0; i < 3; ++i) {
        uint32x4_t row = vreinterpretq_u32_f32(v[i]);
        saved[i] = vsetq_lane_u32(vgetq_lane_u32(saved[i], 3), row, 3);
    }
    memcpy(sp + 48, saved, sizeof saved);
    uint32x4_t origin = vsetq_lane_u32(one, vreinterpretq_u32_f32(v[3]), 3);
    memcpy(sp + 32, &origin, sizeof origin);
    put(pos + 12, one);
    memcpy(result, v, 64);
    const uint32_t args[8] = {
        255, 65535, desc[37], word(desc), rx_sp + 32, rx_sp + 48, word(sp + 20), word(row - 6)
    };
    memcpy(call + 4, args, sizeof args);
#ifndef NGB_FAULT_ONLY
    uint64_t n = ngb_reg_entries;
    ngb_reg_recent[n & 31] = 0x3059a0;
    ngb_reg_recent[(n + 1) & 31] = ngb_reg_current_va = 0x328232;
    ngb_reg_entries = n + 2;
#endif
    ngb_guest_polls += 2;
    g_ebp = g_seh_ebp = bp;
    g_xmm0 = XMM_SCALAR(v[2][2]);
    g_xmm1 = guest(last);
    g_xmm2 = guest(v[0]);
    g_xmm3 = guest(v[1]);
    g_xmm4 = guest(v[2]);
    g_xmm5 = guest(v[3]);
    rx_a = args[3];
    rx_c = args[2];
    rx_d = args[4];
    rx_di = actor;
    rx_sp -= 36;
    put(call, 0x13d550);
    if (!reject_sphere(args[3], args[7], vreinterpretq_f32_u32(origin),
                       vreinterpretq_f32_u32(saved[0]), vreinterpretq_f32_u32(saved[1]),
                       vreinterpretq_f32_u32(saved[2]))) return PREPARED;

    /* At 0013D550 EAX is zero on a rejected contact. Both branches
     * after the descriptor byte load lead to 0013D58E. Stay on the
     * checked page, keeping the final iteration and any due poll in
     * the retained caller. Leave the next row at 0013D410 so that a
     * slow path can resume there with its original register file. */
    if ((rx_si & 4095u) == 4096u - 38u || !can_advance(3)) return REJECTED;
    const uint32_t next = word(sp + 24) + 1u;
    const uint32_t limit = word(rx_ram + 0xbbba28);
    if ((int32_t)next >= (int32_t)limit) return REJECTED;
    (void)*(const volatile uint8_t *)(desc + 38);
    rx_sp += 32;
    rx_a = next;
    rx_c = limit;
    rx_b += 8;
    put(sp + 24, next);
    ++ngb_guest_polls;
    goto next_row;
}
