/* A draw item is three guest words followed by two links in the title's
 * fixed pool. Insert the producer's descriptor in place, so even callbacks
 * which inspect or relink the live tree see the original nodes and order. */
#ifndef NGB_FAULT_ONLY
extern __attribute__((visibility("hidden"))) uint64_t ngb_reg_entries;
extern __attribute__((visibility("hidden"))) uint32_t ngb_reg_recent[32], ngb_reg_current_va;
#endif

int ngb_direct_order_insert(void)
{
    enum { pool = 0x950a78, stride = 20, capacity = 768, max_depth = 32 };
    if (!ngb_fast_ram || ngb_pending_dpcs || (ngb_poll_mask & (ngb_poll_mask + 1u)) ||
        (esp & 3) || esp < NGB_VM_BEGIN + 24 * max_depth + 8 || esp > NGB_RAM_BYTES - 16) return 0;
#ifndef NGB_FAULT_ONLY
    if (ngb_reg_entries < 48 || ngb_reg_entries > UINT64_MAX - (max_depth + 1)) return 0;
#endif
    const uint32_t *args = (const uint32_t *)ngb_ram_span(esp, 16);
    if (!args) return 0;
    uint32_t root = args[1], input = args[2], mode = args[3];
    // The producer normally passes a descriptor above our stack frame.
    if (mode > 4 || (input & 3) || input < NGB_VM_BEGIN || input > NGB_RAM_BYTES - 12) return 0;
    const uint32_t *item = (const uint32_t *)ngb_ram_span(input, 12);
    if (!item) return 0;
    uint32_t next = MEM32(0x954724);
    if (next - pool >= capacity * stride || (next - pool) % stride) return 0;
    uint32_t order = MEM32(0x308cc4 + 4 * mode);
    if (order != 0x308c6d && order != 0x308cb9 && order != 0x308c8e) return 0;

    uint32_t key = item[2], path[max_depth];
    unsigned depth = 0, polls = 1;
    unsigned available = ngb_poll_mask - (ngb_guest_polls & ngb_poll_mask);
    uint32_t node = root, parent_key = 0;
    while (node) {
        // A pending scheduler poll can change the tree during descent or return.
        polls += order == 0x308c8e ? 2u : 3u;
        if (polls > available || depth == max_depth || node - pool >= next - pool ||
            (node - pool) % stride) return 0;
        const uint32_t *words = (const uint32_t *)(ngb_fast_ram + node);
        parent_key = words[2];
        int left;
        if (order == 0x308c8e) left = (int32_t)parent_key > (int32_t)key;
        else {
            float parent, value;
            memcpy(&parent, &parent_key, 4);
            memcpy(&value, &key, 4);
            left = order == 0x308c6d ? parent > value : value > parent;
        }
        path[depth++] = node | (uint32_t)left;
        node = words[left ? 3 : 4];
    }
    unsigned bytes = 24 * depth + 8;
    uint32_t bottom = esp - bytes;
    uint32_t *spills = (uint32_t *)ngb_ram_span(bottom, bytes);
    if (!spills || !available || (input < esp && input + 12 > bottom)) return 0;

    // No guest code can run until this insertion has returned. Preserve the
    // spills, checkpoint history and registers without recursive ABI calls.
    uint32_t *frame = spills + bytes / 4;
    uint32_t saved_si = esi, saved_di = edi;
    for (unsigned i = 0; i < depth; ++i) {
        uint32_t current = path[i] & ~1u;
        int left = path[i] & 1u;
        frame[-1] = saved_si;
        frame[-2] = saved_di;
        frame[-3] = mode;
        frame[-4] = input;
        frame[-5] = i + 1 < depth ? path[i + 1] & ~1u : 0;
        frame[-6] = left ? 0x00308cae : 0x00308c83;
        frame -= 6;
        saved_si = current;
        if (order == 0x308c8e) saved_di = key;
    }
    frame[-1] = saved_si;
    frame[-2] = saved_di;
    uint32_t *leaf = (uint32_t *)(ngb_fast_ram + next);
    memcpy(leaf, item, 12);
    leaf[3] = leaf[4] = 0;
    MEM32(0x954724) = next + stride;
    if (depth) {
        uint32_t last = path[depth - 1];
        uint32_t *parent = (uint32_t *)(ngb_fast_ram + (last & ~1u));
        parent[(last & 1u) ? 3 : 4] = next;
        if (order != 0x308c8e) {
            uint32_t bits = order == 0x308c6d ? parent_key : key;
            float value;
            memcpy(&value, &bits, 4);
            xmm0 = XMM_SCALAR(value);
        }
    }
    eax = root ? root : next;
    ecx = key;
    edx = next;
    esp += 4;
#ifndef NGB_FAULT_ONLY
    for (unsigned i = 0; i <= depth; ++i) ngb_reg_recent[(ngb_reg_entries + i) & 31] = 0x00308bf0;
    ngb_reg_current_va = 0x00308bf0;
    ngb_reg_entries += depth + 1;
#endif
    ngb_guest_polls += polls;
    return 1;
}
