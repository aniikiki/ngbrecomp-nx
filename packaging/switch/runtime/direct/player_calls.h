#pragma once
/* The retained generated header records every indirect call, even with
 * feedback disabled. Keep its target checks, lookup order, ABI transition
 * and failure paths. Never touch a history buffer in the player. */
#define RECOMP_GENERATED_CODE
#include "recomp_funcs.h"
#undef RECOMP_ICALL_SAFE_AT
#define RECOMP_ICALL_SAFE_AT(xbox_va, saved_esp, site) do { \
    uint32_t _va = (uint32_t)(xbox_va); \
    if (!RECOMP_ICALL_IS_CODE(_va)) { \
        recomp_icall_not_code_log(_va); \
        g_esp = (saved_esp); eax = 0; break; \
    } \
    recomp_func_t _fn = recomp_lookup_manual(_va); \
    if (!_fn) _fn = recomp_lookup(_va); \
    if (!_fn) _fn = recomp_lookup_kernel(_va); \
    if (_fn) { RECOMP_ABI_CALL(_va, _fn); } \
    else { recomp_icall_fail_log(_va); g_esp = (saved_esp); eax = 0; } \
} while (0)

#undef RECOMP_ICALL_SAFE
#define RECOMP_ICALL_SAFE(va, sp) RECOMP_ICALL_SAFE_AT(va, sp, 0)
