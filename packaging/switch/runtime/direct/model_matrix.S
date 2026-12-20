/* Private ABI, after the original checkpoint. Only access ordinary RAM.
 * No memory or guest registers have changed on the branch to 9f. */
.macro ngb_matrix_span addr, bytes, pointer
    lsr w11, \addr, #12
    ldrh w11, [x10, w11, uxtw #1]
    and w12, \addr, #4095
    add w12, w12, #\bytes
    cmp w12, w11
    b.hi 9f
    and w12, \addr, #0x7fffffff
    add \pointer, x26, w12, uxtw
.endm

.macro ngb_load_matrix pop, done
    cbz x26, 9f
    adrp x10, ngb_fast_page_bytes
    add x10, x10, :lo12:ngb_fast_page_bytes
    sub w0, w22, #4
    ngb_matrix_span w0, 4, x1
    add x2, x26, #0x950, lsl #12
    add x2, x2, #0x180
.if \pop
    /* Loading a saved pose also advances the guest's matrix stack. */
    add x3, x26, #0xd52, lsl #12
    add x3, x3, #0x688
    sub x4, x1, x3
    add x4, x4, #3
    cmp x4, #6
    b.ls 9f
    sub w4, w19, #1
    cmp w4, #0
    csel w4, w4, wzr, gt
    ldr w5, [x3]
    add w5, w5, w4, lsl #6
.else
    mov w5, w20
    ngb_matrix_span w21, 16, x3
.endif
    ngb_matrix_span w5, 64, x6
    str w5, [x1]
.if \pop
    add w4, w5, #64
    str w4, [x3]
.endif
    /* Read all rows before storing, including for an in-place load. */
    ldp q0, q1, [x6]
    ldp q2, q3, [x6, #32]
    stp q0, q1, [x2]
    stp q2, q3, [x2, #32]
.if !\pop
    add x4, x26, #0x414, lsl #12
    ldr w4, [x4, #0x8c8]
    str w4, [x3, #12]
    /* The translation vector can point into the destination. */
    ldr s0, [x3]
    str s0, [x2, #48]
    ldr s0, [x3, #4]
    str s0, [x2, #52]
    ldr s0, [x3, #8]
    str s0, [x2, #56]
.endif
    add x4, x28, #120
    stp q0, q1, [x4]
    stp q2, q3, [x4, #32]
    mov w19, w5
    ldr w20, [x1]
    add w22, w22, #4
    b \done
9:
.endm

.macro ngb_inverse_matrix done
    cbz x26, 9f
    adrp x10, ngb_fast_page_bytes
    add x10, x10, :lo12:ngb_fast_page_bytes
    sub w0, w22, #4
    and w1, w0, #-16
    sub w1, w1, #32
    /* The four-byte EBP save can start at any byte up to w1 + 47. */
    ngb_matrix_span w1, 51, x2
    /* Keep the stack writes independent of the image constants and pose. */
    and w3, w1, #0x7fffffff
    lsr w3, w3, #24
    cbz w3, 9f
    add x3, x26, #0x950, lsl #12
    add x3, x3, #0x180
    ldp q0, q1, [x3]
    ldp q2, q3, [x3, #32]
    /* Transpose only the upper 3x3. The three fourth lanes are live. */
    umov w4, v0.s[1]
    mov v0.s[1], v1.s[0]
    mov v1.s[0], w4
    umov w4, v0.s[2]
    mov v0.s[2], v2.s[0]
    mov v2.s[0], w4
    umov w4, v1.s[2]
    mov v1.s[2], v2.s[1]
    mov v2.s[1], w4
    /* Special inputs use the retained guest's NaN handling. */
    mov v3.s[3], wzr
    fabs v4.4s, v0.4s
    fabs v5.4s, v1.4s
    fabs v6.4s, v2.4s
    fabs v7.4s, v3.4s
    umax v4.4s, v4.4s, v5.4s
    umax v6.4s, v6.4s, v7.4s
    umax v4.4s, v4.4s, v6.4s
    umaxv s4, v4.4s
    fmov w4, s4
    mov w5, #0x7f800000
    cmp w4, w5
    b.hs 9f
    movi v4.4s, #0
    fsub v3.4s, v4.4s, v3.4s
    fmul v4.4s, v0.4s, v3.s[0]
    fmul v5.4s, v1.4s, v3.s[1]
    fmul v6.4s, v2.4s, v3.s[2]
    fadd v4.4s, v4.4s, v5.4s
    fadd v4.4s, v4.4s, v6.4s
    fabs v7.4s, v4.4s
    umaxv s7, v7.4s
    fmov w4, s7
    cmp w4, w5
    b.hs 9f
    /* Reproduce the dead stack words as well as EBP, SEH and XMM state. */
    ldr w4, [x28, #28]
    and w5, w0, #0x7fffffff
    str w4, [x26, w5, uxtw]
    str w0, [x28, #28]
    str w0, [x28, #36]
    mov w20, #0x180
    movk w20, #0x95, lsl #16
    add w19, w20, #48
    add w1, w1, #16
    stp w19, w1, [x2, #8]
    str d3, [x2, #16]
    umov w4, v3.s[2]
    str w4, [x2, #24]
    stp q0, q1, [x3]
    str q2, [x3, #32]
    str d4, [x3, #48]
    mov v4.d[0], v4.d[1]
    str s4, [x3, #56]
    add x4, x26, #0x414, lsl #12
    ldr w4, [x4, #0x8c8]
    str w4, [x3, #60]
    umov w4, v2.s[1]
    fmov s0, w4
    add x4, x28, #120
    stp q0, q5, [x4]
    stp q4, q6, [x4, #32]
    add w22, w22, #4
    b \done
9:
.endm
