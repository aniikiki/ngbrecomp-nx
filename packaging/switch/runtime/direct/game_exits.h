/* Installed in the register ABI header, before the ordinary scalar helpers.
 * game_checkpoint.S defines the counters and the register file together. */
register RecompRegs *reg_run asm("x28");
#undef RECOMP_REGS
#define RECOMP_REGS (*reg_run)
#define ngb_guest_polls (*(uint64_t *)((uintptr_t)reg_run - 184))
#define ngb_poll_mask (*(unsigned *)((uintptr_t)reg_run - 176))
#define ngb_pending_dpcs (*(unsigned *)((uintptr_t)reg_run - 172))

#define GUEST_INOUT "+r"(gp_eax), "+r"(gp_ecx), "+r"(gp_edx), "+r"(gp_esp), \
                    "+r"(gp_ebx), "+r"(gp_esi), "+r"(gp_edi)
static inline __attribute__((always_inline)) uintptr_t scalar_exit(uint32_t address, size_t bytes)
{
    register uintptr_t a asm("x0") = address;
    register uintptr_t b asm("x1") = bytes;
    __asm__ volatile("bl ngb_preserve_scalar" : "+r"(a), "+r"(b), GUEST_INOUT
                     : : "x16", "x17", "x30", "cc", "memory");
    return a;
}

static inline __attribute__((always_inline)) void poll_exit(uint64_t tick)
{
    register uintptr_t a asm("x0") = tick;
    __asm__ volatile("bl ngb_preserve_poll" : "+r"(a), GUEST_INOUT
                     : : "x1", "x16", "x17", "x30", "cc", "memory");
}
#undef GUEST_INOUT

/* The register table gives full pages an exclusive scalar end from
 * page + 4090 through page + 4093. The last eight-byte group starts at
 * 4088, before every valid end. A crossing reaches at least 4096.
 * Compute in 64 bits to keep the last guest page from wrapping to zero.
 * A zero tag rejects every address, including the null page. */
static inline __attribute__((always_inline)) int ngb_reg_span(const uint32_t *ends, uint32_t address, unsigned bytes)
{
    const uint64_t last = (uint64_t)address + bytes - 1u;
    return (last & ~UINT64_C(7)) < ends[address >> 12];
}
