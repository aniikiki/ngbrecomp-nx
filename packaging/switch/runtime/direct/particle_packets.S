/* All model producers share this entry. Ignore fully opaque submissions
 * before crossing an ABI boundary. x26 is RAM and x27 the mapped-page end
 * table of the packaged guest. Only a checked word on its stack is read. */
.text
.p2align 2
.global __wrap_ngb_reg_sub_001CA870
.type __wrap_ngb_reg_sub_001CA870,%function
__wrap_ngb_reg_sub_001CA870:
    tst w22, #3
    b.ne 1f
    add w9, w22, #16
    lsr w10, w9, #12
    ldr w10, [x27, w10, uxtw #2]
    cmp w9, w10
    b.hs 1f
    and w9, w9, #0x7fffffff
    ldr w9, [x26, w9, uxtw]
    cbz w9, 1f
    mov w10, #0x3f800000
    cmp w9, w10
    b.hs 1f
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    bl particle_submit_model
    ldp x29, x30, [sp], #16
    cbnz w0, 2f
1:  b __real_ngb_reg_sub_001CA870
2:  ret
.size __wrap_ngb_reg_sub_001CA870, .-__wrap_ngb_reg_sub_001CA870
.section .note.GNU-stack,"",%progbits
