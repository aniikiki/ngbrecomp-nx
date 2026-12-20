/* Entry gates keep &g_regs in x28. The scheduler and retained helpers
 * share fixed offsets relative to that register in both builds. */
.section .data.ngb_guest_state,"aw",%progbits
.balign 64
.macro field name, bytes
    .global \name
    .hidden \name
    .type \name,%object
    .size \name,\bytes
\name:
.endm
#ifdef NGB_FAULT_ONLY
    /* Retained helpers address the scheduler relative to x28. Keep the ABI
     * offsets as padding, without exporting or writing a history array. */
    .space 8
#else
field ngb_reg_entries, 8
    .quad 0
#endif
field ngb_guest_polls, 8
    .quad 0
field ngb_poll_mask, 4
    .word 3
field ngb_pending_dpcs, 4
    .word 0
#ifdef NGB_FAULT_ONLY
    .space 168
#else
field ngb_reg_current_va, 4
    .word 0
    .balign 64
field ngb_reg_recent, 128
    .space 128
#endif
field g_regs, 512
    .space 512
.purgem field

.text
.p2align 5
.global ngb_reg_checkpoint
.hidden ngb_reg_checkpoint
.type ngb_reg_checkpoint, %function
ngb_reg_checkpoint:
    .cfi_startproc
    /* Polls between entries update the ticket independently. Use the
     * same access width for both counters on each side of those writes.
     * The cold path still receives the original counters in memory. */
#ifndef NGB_FAULT_ONLY
    ldur x1, [x28, #-192]
#endif
    ldur x2, [x28, #-184]
    ldp w3, w4, [x28, #-176]
    add x2, x2, #1
    /* For all event addresses, every set bit in [5,11] also
     * appears ten positions higher. Most aligned game entries fail
     * this test. Compare all 32 bits on the remaining candidates. */
    bic w5, w0, w0, lsr #10
    tst w5, #0xfe0
    b.eq .Lcheck_event
.Lrecord:
#ifndef NGB_FAULT_ONLY
    add x5, x1, #1
    cmp x5, #48
    b.ls .Levent
    and x1, x1, #31
    sub x6, x28, #128
    stur w0, [x28, #-168]
    str w0, [x6, x1, lsl #2]
    stur x5, [x28, #-192]
#endif
    stur x2, [x28, #-184]
    tst x2, x3
    ccmp w4, #0, #0, ne
    b.ne .Ldue
    ret
.Ldue:
    mov x0, x2
    b ngb_gate_ngb_poll_due
.Lcheck_event:
    mov w5, #0xa010
    movk w5, #0x17, lsl #16
    cmp w0, w5
    mov w5, #0xdc50
    movk w5, #0x31, lsl #16
    ccmp w0, w5, #4, ne
#ifndef NGB_FAULT_ONLY
    mov w5, #0xc310
    movk w5, #0x3c, lsl #16
    ccmp w0, w5, #4, ne
#endif
    b.ne .Lrecord
.Levent:
    stp x29, x30, [sp, -16]!
    .cfi_def_cfa_offset 16
    .cfi_offset 29, -16
    .cfi_offset 30, -8
    mov x29, sp
    stp w19, w20, [x28]
    stp w21, w22, [x28, 8]
    stp w23, w24, [x28, 16]
    str w25, [x28, 24]
    bl ngb_checkpoint
    ldp w19, w20, [x28]
    ldp w21, w22, [x28, 8]
    ldp w23, w24, [x28, 16]
    ldr w25, [x28, 24]
    ldp x29, x30, [sp], 16
    .cfi_restore 30
    .cfi_restore 29
    .cfi_def_cfa_offset 0
    ret
    .cfi_endproc
.size ngb_reg_checkpoint, .-ngb_reg_checkpoint
.section .note.GNU-stack,"",%progbits
