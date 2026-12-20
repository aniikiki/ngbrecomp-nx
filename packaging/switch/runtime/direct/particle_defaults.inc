/* Particle setup and teardown are indirect guest calls. Their default
 * branches leave the material alone, but update the call history, the low
 * word of EAX and the saved guest stack. Keep these effects in call order. */
static inline void particle_record_call(uint32_t target)
{
#ifndef NGB_FAULT_ONLY
    g_icall_trace[g_icall_trace_idx & (ICALL_TRACE_SIZE - 1)] = target;
    ++g_icall_trace_idx;
    ++g_icall_count;
#endif
    RECOMP_ICALL_OBSERVE_SITE(0x0030C332u, target);
    RECOMP_ICALL_OBSERVE(target, RECOMP_ICALL_SEEN_RESOLVED);
    RECOMP_ENTRY(target);
}

static inline int particle_default_setup(uint32_t target)
{
    // The caller checked both blend overrides, the stage flag and the
    // scheduler after pushing the argument and the indirect call's return.
    if (target != 0x00127290u || !RECOMP_ICALL_IS_CODE(target) ||
        mesh_next_entry_can_yield()) return 0;
    if (esp < NGB_VM_BEGIN + 8 || esp > NGB_VM_END - 8) return 0;
    uint8_t *spill = (uint8_t *)ngb_ram_span(esp - 8, 16);
    if (!spill) return 0;
    uint32_t argument = MEM32(esp + 4);
    particle_record_call(target);
    const uint32_t saved[] = {esi, ecx};
    memcpy(spill, saved, sizeof saved);
    // The guest loads 6 and then 2 into AX, followed by zero into AL.
    if (argument) eax &= 0xffff0000u;
    esp += 4;
    return 1;
}

static inline int particle_disjoint(const void *p, size_t size, const uint8_t *spill)
{
    return p && ((uintptr_t)p + size <= (uintptr_t)spill ||
                 (uintptr_t)p >= (uintptr_t)spill + 28);
}

// Only complete lists of default restorations can retain renderer state.
// Validate the entire list before touching the stack or the poll counters.
// Each command has one loop poll, one decoder entry and one restore entry.
static int particle_default_list(uint32_t ret)
{
    const uint32_t mask = ngb_poll_mask;
    unsigned left = mask & ~(uint32_t)ngb_guest_polls;
    if (ngb_pending_dpcs || (mask & (mask + 1u)) || left < 2 ||
        esp < NGB_VM_BEGIN + 28 || esp > NGB_VM_END) return 0;
    uint8_t *spill = (uint8_t *)ngb_ram_span(esp - 28, 28);
    if (!spill) return 0;
    uint32_t node = eax;
    if (node && (!RECOMP_ICALL_IS_CODE(0x00127370u) ||
                 MEM32(0x30c360) != 0x0030c32eu)) return 0;
    left -= 2;
    unsigned count = 0;
    uint32_t argument = 0, last = 0;
    while (node) {
        if (left < 3 || count >= 64) return 0;
        const uint8_t *cmd = (const uint8_t *)ngb_ram_span(node, 16);
        if (!particle_disjoint(cmd, 16, spill) || !(cmd[0] & 128) || cmd[1] != 10) return 0;
        uint32_t fields[3];
        memcpy(fields, cmd + 4, sizeof fields);
        if (fields[0] != 0x00127370u) return 0;
        argument = fields[1];
        if (argument) {
            const uint8_t *flags = (const uint8_t *)ngb_ram_span(argument + 0x224, 8);
            if (!particle_disjoint(flags, 8, spill) || flags[0] != 2 || flags[1] || flags[7]) return 0;
        }
        last = node;
        node = fields[2];
        left -= 3;
        ++count;
    }

    // No callback or poll can observe intermediate rewrites of the same
    // spill slots. The initial push and saved ESI are present even if empty.
    RECOMP_ENTRY(0x0030C1A0u);
    mesh_poll();
    if (count) {
        for (unsigned i = 0; i < count; ++i) {
            mesh_poll();
            RECOMP_ENTRY(0x0030C2A0u);
            particle_record_call(0x00127370u);
        }
        const uint32_t words[] = {edi, 0x0030c335u, argument, 0x0030c1b5u, edi, esi, ret};
        memcpy(spill, words, sizeof words);
        eax = argument ? (last & 0xffffff00u) : last;
        ecx = argument;
    } else {
        const uint32_t words[] = {esi, ret};
        memcpy(spill + 20, words, sizeof words);
    }
    return 1;
}
