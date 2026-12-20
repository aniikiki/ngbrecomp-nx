/* The common x87-to-integer helper first rounds to an integer under the
 * guest control word, then uses the sign of the float residual to adjust
 * the result towards zero. That residual and both x87 stack slots remain
 * observable. Leave large values, unusual mappings and due polls to the
 * original so the scheduler sees exactly the same intermediate state. */
.text
.p2align 5
.global __wrap_ngb_reg_sub_0036FDB8
.type __wrap_ngb_reg_sub_0036FDB8, %function
__wrap_ngb_reg_sub_0036FDB8:
    cbz x26, 9f
#ifdef NGB_FAULT_ONLY
    ldur x2, [x28, #-184]
#else
    ldp x1, x2, [x28, #-192]
#endif
    ldp w3, w4, [x28, #-176]
    ldr w5, [x28, #44]
    ldrh w6, [x28, #52]
#ifndef NGB_FAULT_ONLY
    add x1, x1, #1
    cmp x1, #48
    b.ls 9f
#endif
    cbnz w4, 9f
    cmp w5, #7
    b.hi 9f
    add x7, x28, #56
    ldr d0, [x7, w5, uxtw #3]
    add x2, x2, #1
    tst x2, x3
    b.eq 9f
    /* All intermediate stack words must be in the same ordinary page. */
    sub w8, w22, #4
    and w9, w8, #-16
    sub w9, w9, #32
    eor w10, w9, w8
    cmp w10, #4096
    b.hs 9f
    lsr w10, w8, #12
    ldr w10, [x27, w10, uxtw #2]
    cmp w8, w10
    b.hs 9f
    fabs d1, d0
    mov w10, #0x41d0
    lsl x10, x10, #48
    fmov d2, x10
    fcmp d1, d2
    b.hs 9f
    ubfx w10, w6, #10, #2
    cbnz w10, 3f
    fcvtns x11, d0
1:
    scvtf d1, x11
    fcvt s2, d0
    cbz x11, 2f
    add x2, x2, #1
    tst x2, x3
    b.eq 9f
    fsub d3, d0, d1
    fcvt s4, d3
    tst w6, #0x300
    b.ne 2f
    fcvt d3, s4
2:
#ifdef NGB_FAULT_ONLY
    stur x2, [x28, #-184]
#else
    sub w12, w1, #1
    and w12, w12, #31
    sub x13, x28, #128
    mov w14, #0xfdb8
    movk w14, #0x36, lsl #16
    stp x1, x2, [x28, #-192]
    stur w14, [x28, #-168]
    str w14, [x13, x12, lsl #2]
#endif

    and w10, w8, #0x7fffffff
    and w9, w9, #0x7fffffff
    add x9, x26, w9, uxtw
    ldr w12, [x28, #28]
    str w12, [x26, w10, uxtw]
    str w8, [x28, #28]
    str w8, [x28, #36]
    str x11, [x9, #16]
    str s2, [x9, #24]
    sub w12, w5, #1
    and w12, w12, #7
    str d1, [x7, w12, uxtw #3]
    add w12, w5, #1
    and w12, w12, #7
    str w12, [x28, #44]
    add w22, w22, #4
    cbz x11, 6f
    str d3, [x7, w5, uxtw #3]
    str s4, [x9]
    fmov w12, s2
    fmov w20, s4
    and w12, w12, #0x80000000
    eor w20, w20, w12
    mov w13, #0x7fffffff
    adds w20, w20, w13
    cset x13, cs
    cmp w12, #0
    cneg x13, x13, eq
    add x11, x11, x13
6:
    mov w19, w11
    lsr x21, x11, #32
    ret
3:
    cmp w10, #1
    b.eq 4f
    cmp w10, #2
    b.eq 5f
    fcvtzs x11, d0
    b 1b
4:
    fcvtms x11, d0
    b 1b
5:
    fcvtps x11, d0
    b 1b
9:
    b __real_ngb_reg_sub_0036FDB8
.size __wrap_ngb_reg_sub_0036FDB8, .-__wrap_ngb_reg_sub_0036FDB8
.section .note.GNU-stack,"",%progbits
