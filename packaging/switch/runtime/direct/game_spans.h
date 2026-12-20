/* Each access inside a checked run has an alternative address calculated
 * from the live guest register. A compiler unable to eliminate the unequal
 * path must reject the object, including cold blocks. */
extern void ngb_address_unproven(void) __attribute__((noreturn, error("unproven guest access")));

/* Use bit zero only for ordinary low RAM. On success, any displacement
 * between -4096 and 4092 is safe for a four-byte stack operand. */
static inline __attribute__((always_inline)) uintptr_t stack_span(uint32_t base, int d, unsigned bytes)
{
    if (__builtin_expect((reg_ends[base >> 12] & 1u) != 0, 1))
        return (uintptr_t)(ngb_fast_ram + base) + d;
    return scalar_exit(base + (uint32_t)d, bytes);
}

#define A_PUSH32(sp, value) do { uint32_t pv = (uint32_t)(value); (sp) -= 4; A_MEM32(sp, 0) = pv; } while (0)
#define A_POP32(sp, dst) do { (dst) = A_MEM32(sp, 0); (sp) += 4; } while (0)
#define ACCESS_TYPE(label, type) typedef struct __attribute__((packed, may_alias)) { type value; } window_##label
ACCESS_TYPE(MEM8, uint8_t);
ACCESS_TYPE(MEM16, uint16_t);
ACCESS_TYPE(MEM32, uint32_t);
ACCESS_TYPE(MEMF, float);
ACCESS_TYPE(SMEM8, int8_t);
ACCESS_TYPE(SMEM16, int16_t);
ACCESS_TYPE(SMEM32, int32_t);
ACCESS_TYPE(XMM_MEM, RecompXmm);
#undef ACCESS_TYPE
#define STACK_FIELD(kind, v, d, size) (((volatile window_##kind *)stack_span((v), (d), (size)))->value)
#define A_MEM8(v, d)   STACK_FIELD(MEM8, v, d, 1)
#define A_MEM16(v, d)  STACK_FIELD(MEM16, v, d, 2)
#define A_MEM32(v, d)  STACK_FIELD(MEM32, v, d, 4)
#define A_MEMF(v, d)   STACK_FIELD(MEMF, v, d, 4)
#define A_SMEM8(v, d)  STACK_FIELD(SMEM8, v, d, 1)
#define A_SMEM16(v, d) STACK_FIELD(SMEM16, v, d, 2)
#define A_SMEM32(v, d) STACK_FIELD(SMEM32, v, d, 4)

/* These lookups traverse a sorted list until the first key >= target.
 * No guest callback or competing guest thread can change the links
 * between two scheduled polls. Leave the final node to the lifted code. */
static inline __attribute__((always_inline))
uint32_t skip_model_nodes(uint32_t node, uint32_t target)
{
    const uint32_t mask = ngb_poll_mask;
    const uint64_t start = ngb_guest_polls;
    uint32_t left = mask & ~(uint32_t)start;
    if (ngb_pending_dpcs || (mask & (mask + 1)) || !left)
        return node;
    uint64_t ticket = start;
    while (node) {
        const uint32_t page = node & ~4095u;
        if (reg_ends[node >> 12] - page - 4090u > 3u || node - page > 4080u)
            break;
        const uint8_t *ram = ngb_fast_ram + (page & 0x7fffffffu);
        // Runs of descending 84-byte records can issue independent loads.
        // Prove every key, successor, page and poll before advancing.
        while (node - page > 336u && left >= 4) {
            const uint8_t *p = ram + (node - page);
            unsigned k = 0;
            #pragma GCC unroll 4
            for (; k < 4; ++k) {
                const uint8_t *item = p - k * 84;
                if (((const volatile window_MEM32 *)(item + 12))->value >= target ||
                    ((const volatile window_MEM32 *)(item + 4))->value != node - (k + 1) * 84)
                    break;
            }
            node -= k * 84;
            ticket += k;
            left -= k;
            if (!left) goto done;
            if (k < 4) break;
        }
        do {
            const uint8_t *p = ram + (node - page);
            if (((const volatile window_MEM32 *)(p + 12))->value >= target)
                goto done;
            const uint32_t next = ((const volatile window_MEM32 *)(p + 4))->value;
            if (!next)
                goto done;
            ++ticket;
            node = next;
            if (!--left)
                goto done;
        } while (node - page <= 4080u);
    }
done:
    ngb_guest_polls = ticket;
    return node;
}

/* Use the same end table as scalar loads. Unaligned values use memcpy.
 * Keep the original static image shortcut and the lane-wise slow path. */
static inline __attribute__((always_inline)) RecompXmm ngb_reg_load_vector(uint32_t addr)
{
    RecompXmm r;
    if ((ngb_static_image_span(addr, 16) && ngb_fast_ram) ||
        __builtin_expect(ngb_reg_span(reg_ends, addr, 16), 1))
        __builtin_memcpy(&r, ngb_fast_ram + (addr & 0x7fffffffu), sizeof(r));
    else
        ngb_vector_read_slow(addr, r.u);
    return r;
}

static inline __attribute__((always_inline)) void ngb_reg_store_vector(uint32_t addr, RecompXmm v)
{
    if ((ngb_static_image_span(addr, 16) && ngb_fast_ram) ||
        __builtin_expect(ngb_reg_span(reg_ends, addr, 16), 1))
        __builtin_memcpy(ngb_fast_ram + (addr & 0x7fffffffu), &v, sizeof(v));
    else
        ngb_vector_write_slow(addr, v.u);
}
#define XMM_MEM ngb_reg_load_vector
#define XMM_STORE ngb_reg_store_vector
