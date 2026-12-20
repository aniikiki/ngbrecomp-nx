#pragma once
/* No shared registers, manual calls, traces or kernel thunks with default.xbe.
 * Only the emulated machine runs here, entirely on the paused guest worker. */
#define RECOMP_GENERATED_CODE
#define RECOMP_TLS
#define g_regs arcade_regs
#define g_xbox_mem_offset arcade_offset
#define xbox_PortIn arcade_in
#define xbox_PortOut arcade_out
#include "arcade_names.h"
#include "recomp_regs.h"
#undef RECOMP_TLS
#include "recomp_funcs.h"
#include <math.h>

_Noreturn void arcade_fault(void);
void arcade_call(uint32_t address);
#undef RECOMP_ENTRY
#undef RECOMP_ICALL_SAFE_AT
#undef RECOMP_ITAIL
#undef RECOMP_SPIN
#undef RECOMP_UNIMPL
#define RECOMP_ENTRY(va) ((void)0)
#define RECOMP_ICALL_SAFE_AT(va, saved, site) arcade_call(va)
#define RECOMP_ITAIL(va) arcade_call(va)
#define RECOMP_SPIN(va) ((void)0)
#define RECOMP_UNIMPL(text, va) arcade_fault()

enum { ARCADE_RAM = 8 * 1024 * 1024 };
static inline uintptr_t arcade_pointer(uint32_t address)
{
    if (address >= ARCADE_RAM) arcade_fault();
    return (uintptr_t)arcade_offset + address;
}
#undef XBOX_PTR
#define XBOX_PTR(a) arcade_pointer((uint32_t)(a))
