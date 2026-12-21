/* The mission result loop has already polled for its next comparison.
 * Each successful step needs another poll. Only combine steps through
 * ordinary RAM before the next possible callback. Leave the terminating
 * comparison, byte-index wrap and any page boundary to the original loop. */
static inline __attribute__((always_inline))
unsigned ngb_mission_prefix(uint32_t table, unsigned index)
{
    const unsigned mask = ngb_poll_mask;
    unsigned room = mask & ~(unsigned)ngb_guest_polls;
    if (ngb_pending_dpcs || (mask & (mask + 1u))) return index;
    if (room > 255u - index) room = 255u - index;
    room &= ~3u;
    if (!room) return index;

    const unsigned char *p = ngb_ram_span(table + 2u * (index + 1u), 2u * room);
    if (!p) return index;
    unsigned steps = 0;
    while (steps < room) {
        uint64_t words;
        __builtin_memcpy(&words, p + 2u * steps, sizeof(words));
        /* All four unsigned 16-bit entries must be below 0x200. */
        if (words & UINT64_C(0xfe00fe00fe00fe00)) break;
        steps += 4;
    }
    ngb_guest_polls += steps;
    return index + steps;
}
