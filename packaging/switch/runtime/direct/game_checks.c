/* Early exits from two common gameplay tests. Keep the guest register file,
 * stack stores and both entry/poll histories, including on negative results. */
#include "game_regs.h"

extern void ngb_original_rule(void);
extern void ngb_original_box(void);

static inline uint16_t halfword(const uint8_t *p) {
    uint16_t value;
    memcpy(&value, p, 2);
    return value;
}

static inline uint32_t word(const uint8_t *p) {
    uint32_t value;
    memcpy(&value, p, 4);
    return value;
}

// 03B420 calls 03AE90 with mode zero. The jump table is live guest data.
// On a proven mismatch *c and *d are the surviving ECX and EDX values.
static inline bool mismatch(const uint8_t *actor, uint32_t record, uint32_t value,
                            uint32_t *c, uint32_t *d) {
    if (*d <= 18) {
        uint32_t target = word(rx_ram + 0x3b12c + *d * 4), actual;
        switch (target) {
        case 0x3af44: actual = *c = actor[0x25]; break;
        case 0x3af52: actual = *d = actor[0x28]; break;
        case 0x3af60: actual = halfword(actor + 8); break;
        case 0x3af6c: actual = *c = rx_ram[record + 4]; break;
        case 0x3b0c7: actual = halfword(actor); break;
        default: return false;
        }
        if (actual == value) return false;
    }
    return true;
}

static inline bool reject_rule(void) {
    if (!can_advance(2) || rx_sp < NGB_VM_BEGIN + 44 || rx_sp > NGB_VM_END) return false;
    uint8_t *saved = ordinary(rx_sp - 44, 44);
    const uint8_t *rule = ordinary(rx_d + 2, 4);
    const uint8_t *actor = ordinary(rx_c + 0x2774, 0x7d);
    if (!saved || !rule || !actor ||
        overlaps(rule, 4, saved, 44) || overlaps(actor, 0x7d, saved, 44)) return false;

    const uint32_t record = 0x4968b0 + (uint32_t)actor[0x7c] * 0xdd0;
    const uint32_t type = halfword(rule), value = halfword(rule + 2);
    uint32_t c = rx_c, d = (uint8_t)type;
    if (!mismatch(actor, record, value, &c, &d)) return false;
    const uint32_t spills[] = {rx_a, rx_d, g_seh_ebp, record, 0x3b44e, type, value,
                               rx_di, rx_si, g_seh_ebp, rx_b};
    memcpy(saved, spills, sizeof spills);
    uint64_t n = ngb_reg_entries;
    ngb_reg_recent[n & 31] = 0x3b420;
    ngb_reg_recent[(n + 1) & 31] = ngb_reg_current_va = 0x3ae90;
    ngb_reg_entries = n + 2;
    ngb_guest_polls += 2;
    rx_a = 0;
    rx_c = c;
    rx_d = d;
    rx_sp += 4;
    return true;
}

__attribute__((noinline)) void ngb_reg_sub_0003B420(void) {
    if (!reject_rule()) ngb_original_rule();
}

// At 03B265 and 1932EE a failed rule advances ESI by 32 and repeats
// the same call. Consume only consecutive failures on one ordinary page.
// Stop *before* a different path, a possible match or a due poll. The
// retained caller handles the last failed rule's loop edge in all cases.
static inline __attribute__((always_inline)) bool reject_run(bool group_ten) {
    const uint32_t sp = rx_sp, actor = rx_di;
    uint32_t address = rx_si;
    if (!can_advance(2) || sp < NGB_VM_BEGIN + 44 || sp > NGB_VM_END - 32 ||
        actor < 0x8000 || actor > NGB_VM_BEGIN - 0x2800 || address < 0x84000000u ||
        actor != rx_c || address != rx_d || rx_a != (group_ten ? 0 : rx_b)) return false;

    // The static actor, the physical records beyond the VM and the stack
    // are disjoint. Check the full local frame and the record page first.
    uint8_t *saved = ordinary(sp - 44, 44 + 32);
    if (!saved || (group_ten && word(saved + 44 + 4))) return false;
    if (ngb_fast_page_bytes[address >> 12] != 4096 || (address & 4095) > 4096 - 6) return false;
    const uint8_t *fields = rx_ram + actor + 0x2774;
    const uint32_t record = 0x4968b0 + (uint32_t)fields[0x7c] * 0xdd0;
    const uint32_t group = group_ten ? 10 : word(saved + 44 + 0x1c);
    const uint32_t last = group_ten ? rx_b : word(saved + 44 + 0x14);
    unsigned left = ngb_poll_mask & ~(uint32_t)ngb_guest_polls;
    unsigned count = 0;
    uint32_t out_c = 0, out_d = 0, type = 0, value = 0;
    for (;;) {
        const uint8_t *item = rx_ram + (address & 0x7fffffffu);
        if (count && (!item[0] || item[0] != group || (group_ten && (item[3] & 0x80)))) break;
        uint32_t code = halfword(item + 2), expected = halfword(item + 4);
        uint32_t c = actor, d = (uint8_t)code;
        if (!mismatch(fields, record, expected, &c, &d)) break;
        out_c = c;
        out_d = d;
        type = code;
        value = expected;
        ++count;
        // Two entries for this rule, then a loop poll and two more entries.
        if (address == last || (address & 4095) > 4096 - 6 - 32 || left < 5) break;
        left -= 3;
        address += 32;
    }
    if (!count || ngb_reg_entries > UINT64_MAX - count * 2) return false;

    // Return address and argument stay identical. Each callee rewrites
    // the same eleven spill slots and two entries in the 32-slot history.
    uint32_t tail = rx_si + (count - 1) * 32;
    const uint32_t spills[] = {rx_a, tail, g_seh_ebp, record, 0x3b44e, type, value,
                               actor, tail, g_seh_ebp, rx_b};
    memcpy(saved, spills, sizeof spills);
    uint64_t n = ngb_reg_entries + 2 * count;
    for (unsigned i = 0; i < count && i < 16; ++i) {
        ngb_reg_recent[(n - 2 - 2 * i) & 31] = 0x3b420;
        ngb_reg_recent[(n - 1 - 2 * i) & 31] = 0x3ae90;
    }
    ngb_reg_entries = n;
    ngb_reg_current_va = 0x3ae90;
    ngb_guest_polls += 3 * count - 1;
    rx_si = tail;
    rx_a = 0;
    rx_c = out_c;
    rx_d = out_d;
    rx_sp += 4;
    return true;
}

void ngb_actor_rules(void) {
    if (!reject_run(false)) ngb_reg_sub_0003B420();
}

void ngb_ten_rules(void) {
    if (!reject_run(true)) ngb_reg_sub_0003B420();
}

// Transform the point to local coordinates in the guest's SSE order. The
// first failed axis determines which SIMD registers survive the return.
// Leave every potential hit and its optional outputs to the original code.
static inline bool outside_box(void) {
    if (!can_advance(1) || rx_sp >= NGB_VM_END) return false;
    const uint32_t local = ((rx_sp - 4u) & ~15u) - 32;
    if (local < NGB_VM_BEGIN) return false;
    uint8_t *tmp = ordinary(local, rx_sp + 8 - local);
    if (!tmp) return false;
    uint8_t *stack = tmp + (rx_sp - local);
    uint32_t address;
    memcpy(&address, stack + 4, 4);
    if (address < 0x8000 || address > NGB_VM_BEGIN - 0xc1) return false;
    const uint8_t *box = rx_ram + address;
    if (box[0xc0] >= 5) {
        rx_a &= ~255u;
    } else {
        const uint8_t *point = ordinary(rx_a, 12);
        if (!point || overlaps(point, 12, tmp, rx_sp - local)) return false;
        float p[3], origin[3], size[3];
        memcpy(p, point, 12);
        memcpy(origin, box + 0x80, 12);
        memcpy(size, box + 0x90, 12);
        float32x4_t m[3];
        memcpy(m, box + 0x40, 48);
        float32x4_t x = vmulq_n_f32(m[0], p[0] - origin[0]);
        float32x4_t y = vmulq_n_f32(m[1], p[1] - origin[1]);
        float32x4_t z = vmulq_n_f32(m[2], p[2] - origin[2]);
        float32x4_t v = vaddq_f32(vaddq_f32(x, y), z);
        if (!ngb_arm_finite(v)) return false;
        unsigned axis = 0;
        if (!(v[0] > size[0]) && v[0] >= 0) {
            axis = 1;
            if (!(v[1] > size[1]) && v[1] >= 0) {
                axis = 2;
                if (!(v[2] > size[2])) {
                    if (v[2] >= 0 || !can_advance(2)) return false;
                    ++ngb_guest_polls;
                }
            }
        }
        rx_a = (local + 16) & ~255u;
        rx_c = address + 0x40;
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
        if (!(v[0] > size[0])) g_xmm7 = XMM_ZERO();
    }
    memcpy(stack - 4, &g_ebp, 4);
    g_seh_ebp = g_ebp = rx_sp - 4;
    ngb_reg_current_va = ngb_reg_recent[ngb_reg_entries++ & 31] = 0x2e4470;
    ++ngb_guest_polls;
    rx_d = address;
    rx_sp += 4;
    return true;
}

void ngb_reg_sub_002E4470(void) {
    if (!outside_box()) ngb_original_box();
}

// Fast exits from common actor operations. Schedule a whole operation only
// if none of its guest polls can yield, before touching any observable state.
static inline void actor_done(uint32_t va, unsigned tickets) {
    ngb_reg_current_va = ngb_reg_recent[ngb_reg_entries++ & 31] = va;
    ngb_guest_polls += tickets;
    rx_sp += 4;
}

static inline void actor_store(uint8_t *p, uint32_t value) {
    memcpy(p, &value, sizeof value);
}

static inline const uint8_t *actor_data(uint32_t va, unsigned n, const uint8_t *frame) {
    const uint8_t *p = ordinary(va, n);
    return p && !overlaps(p, n, frame, 8) ? p : NULL;
}

static inline bool actor_slot(void) {
    if (!can_advance(2) || rx_di < 0x8000 || rx_di > NGB_VM_BEGIN - 0x27f1 ||
        rx_sp < NGB_VM_BEGIN + 8 || rx_sp > NGB_VM_END - 5) return false;
    uint8_t *actor = rx_ram + rx_di;
    uint32_t c = (rx_c & 0xffffff00u) | actor[0x278e];
    if ((uint8_t)c || actor[0x27f0] >= 32) {
        rx_c = c;
        rx_a = 0;
        actor_done(0x0003c3d0, 2);
        return true;
    }
    uint8_t *frame = ordinary(rx_sp - 8, 13);
    if (!frame) return false;
    if (frame[12] >= 17) {
        actor_store(frame + 4, rx_b);
        rx_c = c;
        rx_a = 0;
        actor_done(0x0003c3d0, 2);
        return true;
    }
    // The guest searches the live, sentinel-terminated table before
    // falling back to the actor. Retain a bounded prefix and its exact
    // poll count. Do not cache a table or resource across a callback.
    uint32_t d = 0x421cf8, result = 0;
    const unsigned slot = 4u * frame[12];
    const unsigned limit = ngb_poll_mask & ~(uint32_t)ngb_guest_polls;
    unsigned tickets = 2;
    for (;;) {
        unsigned tag = halfword(rx_ram + d);
        if (tag == 0xffffu) break;
        if (++tickets > limit || tickets > 34) return false;
        if (tag == halfword(actor + 0x2774)) {
            c = word(rx_ram + d + 4);
            const uint8_t *entry = actor_data(c + slot, 4, frame);
            if (!entry) return false;
            result = word(entry);
            break;
        }
        d += 8;
    }
    if (!result) {
        c = word(actor + 0x26d8);
        if (c) {
            const uint8_t *record = actor_data(c + 24, 4, frame);
            if (!record) return false;
            d = word(record);
            const uint8_t *pointer = actor_data(c + d + 16, 4, frame);
            if (!pointer) return false;
            uint32_t first = word(pointer);
            if (first) {
                const uint8_t *slots = actor_data(first, slot + 4, frame);
                if (!slots || first > word(slots)) return false;
                result = word(slots + slot);
            }
        }
    }
    actor_store(frame, rx_si);
    actor_store(frame + 4, rx_b);
    rx_a = result;
    rx_c = c;
    rx_d = d;
    actor_done(0x0003c3d0, tickets);
    return true;
}

// Reset eight 16-bit and eight 8-bit entries. The two lists are adjacent.
static inline bool reset_actor_state(void) {
    if (!can_advance(9) || rx_sp < NGB_VM_BEGIN + 4 || rx_sp >= NGB_VM_END) return false;
    uint8_t *frame = ordinary(rx_sp - 4, 4);
    if (!frame) return false;
    actor_store(frame, rx_b);
    actor_store(rx_ram + 0x47a558, 0);
    actor_store(rx_ram + 0x47a56c, 0);
    actor_store(rx_ram + 0x47a564, 0);
    actor_store(rx_ram + 0x47a560, 0);
    actor_store(rx_ram + 0xdb9c8c, 0);
    actor_store(rx_ram + 0xdba5e0, 0);
    actor_store(rx_ram + 0xdb9c74, 0);
    actor_store(rx_ram + 0xdba5dc, 0);
    rx_ram[0xdb9e80] = 0;
    memset(rx_ram + 0xdb9e82, 0xff, 24);
    const uint32_t params[] = {0xff, 0x40, 0, 0x243};
    memcpy(rx_ram + 0xdb9cd0, params, sizeof params);
    actor_store(rx_ram + 0xdb9c7c, 0xffff);
    actor_store(rx_ram + 0xdba5f4, 0x40);
    rx_a = 0x40;
    rx_c = 0xff;
    rx_d = 0xffff;
    actor_done(0x00015f10, 9);
    return true;
}

// A matching entry may release an ordered effect. Leave the whole traversal
// to the guest when this happens or when a scheduler barrier is in range.
static inline bool empty_effect_slot(void) {
    if (!can_advance(6) || rx_sp < NGB_VM_BEGIN + 20 || rx_sp > NGB_VM_END - 5) return false;
    uint8_t *frame = ordinary(rx_sp - 20, 25);
    if (!frame) return false;
    uint8_t owner = frame[24];
    unsigned tickets = 6;
    for (unsigned j = 0; j < 5; ++j) {
        const uint8_t *group = rx_ram + 0x554e50 + j * 0x6030;
        if (!group[0x601e]) continue;
        unsigned n = halfword(group + 0x601a);
        if (n > 256 || !can_advance(tickets += n)) return false;
        for (unsigned i = 0; i < n; ++i) {
            const uint8_t *item = group + 96 * i;
            if (item[0x5a] && item[0x5d] == owner) return false;
        }
    }
    const uint32_t saved[] = {rx_di, rx_si, g_seh_ebp, rx_b, 0};
    memcpy(frame, saved, sizeof saved);
    rx_a = rx_c = 0;
    rx_d = 0x2f0 * owner;
    rx_ram[0x92eee6 + rx_d] = 0xff;
    actor_done(0x002e5820, tickets);
    return true;
}

#define ACTOR_OP(id, op) \
    extern void ngb_original_##id(void); \
    void ngb_reg_sub_##id(void) { if (!op()) ngb_original_##id(); }
ACTOR_OP(0003C3D0, actor_slot)
ACTOR_OP(00015F10, reset_actor_state)
ACTOR_OP(002E5820, empty_effect_slot)
#undef ACTOR_OP
