/* Exercise the retained callers starting at the 03B420 BL, including
 * the next poll and their real epilogues. Recreate the live host slots. */
#ifdef RULE_TRAPS
.section .text.traps,"ax"
.global ngb_reg_sub_0003B420, ngb_reg_sub_0003B620, ngb_reg_sub_0003C3D0
ngb_reg_sub_0003B420:
    b ngb_original_rule
ngb_reg_sub_0003B620:
ngb_reg_sub_0003C3D0:
    brk #0
#else
.text
.macro enter_loop mode
.global run_actor_\mode
run_actor_\mode:
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    adrp x2, ngb_guest_polls
    str x2, [sp, #16]
    adrp x0, ngb_poll_mask
    str x0, [sp, #24]
    add x0, x26, w22, uxtw
    ldr w0, [x0, #4]
    str w0, [sp, #36]
    b start_actor_\mode

.global run_ten_\mode
run_ten_\mode:
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    b start_ten_\mode
.endm
enter_loop base
enter_loop fast
#endif
