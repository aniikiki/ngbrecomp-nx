/* Test the private entry and the lookup prefix with a real x28 register file. */
.text
.global test_entry
test_entry:
    stp x28, x30, [sp, #-16]!
    adrp x28, g_regs
    add x28, x28, :lo12:g_regs
    stp x19, x20, [sp, #-16]!
    stp x21, x22, [sp, #-16]!
    stp x23, x24, [sp, #-16]!
    stp x25, x26, [sp, #-16]!
    bl ngb_reg_checkpoint
    ldp x25, x26, [sp], #16
    ldp x23, x24, [sp], #16
    ldp x21, x22, [sp], #16
    ldp x19, x20, [sp], #16
    ldp x28, x30, [sp], #16
    ret

#include "model_lookup.S"
.global test_lookup
test_lookup:
    stp x26, x27, [sp, #-16]!
    mov x26, x0
    mov x27, x1
    mov w5, w2
    cbnz w4, .Lkey_in_register
    adrp x2, ngb_guest_polls
    adrp x4, ngb_poll_mask
    ngb_lookup_prefix w5, w3, x4, .Lcompare, 1
    b .Lslow
.Lkey_in_register:
    adrp x2, ngb_guest_polls
    adrp x4, ngb_poll_mask
    ngb_lookup_prefix w5, w3, x4, .Lpage_end, 0
.Lslow:
    mov w0, w5
    b .Ldone
.Lpage_end:
    lsr w6, w5, #12
    ldr w6, [x27, w6, uxtw #2]
    cmp w1, w6
    b.ne .Lbad_key
    b .Lvalue
.Lcompare:
    cmp w1, w3
    b.ne .Lbad_key
.Lvalue:
    orr x0, x5, x0, lsl #32
    orr x0, x0, #1
    b .Ldone
.Lbad_key:
    brk #0
.Ldone:
    ldp x26, x27, [sp], #16
    ret
.section .note.GNU-stack,"",%progbits
