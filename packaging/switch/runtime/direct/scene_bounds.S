/* Inserted in the retained 001CB730 after its checkpoint and stack setup.
 * w19 is the sphere, w20 the world matrix and w22 the aligned guest frame.
 * Leave special mappings and overlapping scratch to the original loads. */
    cbz x26, 9f
    adrp x9, ngb_fast_page_bytes
    add x9, x9, :lo12:ngb_fast_page_bytes
    mov w12, #0x7ce0
    movk w12, #0x97, lsl #16
.macro ngb_bound_span addr, bytes
    lsr w10, \addr, #12
    ldrh w10, [x9, w10, uxtw #1]
    and w11, \addr, #4095
    add w11, w11, #\bytes
    cmp w11, w10
    b.hi 9f
.endm
    ngb_bound_span w19, 16
    ngb_bound_span w20, 64
    ngb_bound_span w12, 64
    ngb_bound_span w22, 48
.purgem ngb_bound_span
.macro ngb_bound_disjoint addr
    eor w10, w22, \addr
    tst w10, #0x7ffff000
    b.eq 9f
.endm
    ngb_bound_disjoint w19
    ngb_bound_disjoint w20
    ngb_bound_disjoint w12
.purgem ngb_bound_disjoint
    and w13, w19, #0x7fffffff
    and w14, w20, #0x7fffffff
    add x14, x26, w14, uxtw
    add x15, x26, w12, uxtw
    ldr q0, [x26, w13, uxtw]
    /* Retain the two point transformations and the original rounding after
     * every multiply and add. The intermediate lives in a vector register. */
.macro ngb_bound_transform matrix
    ldp q2, q3, [\matrix]
    ldp q4, q5, [\matrix, #32]
    fmul v2.4s, v2.4s, v0.s[0]
    fmul v3.4s, v3.4s, v0.s[1]
    fmul v4.4s, v4.4s, v0.s[2]
    fadd v2.4s, v2.4s, v5.4s
    fadd v3.4s, v3.4s, v2.4s
    fadd v0.4s, v3.4s, v4.4s
.endm
    ngb_bound_transform x14
    ngb_bound_transform x15
.purgem ngb_bound_transform
    /* NaN propagation depends on operand order. Retain the original path
     * for exceptional inputs before touching any guest-visible value. */
    fabs v5.4s, v0.4s
    umaxv s5, v5.4s
    fmov w10, s5
    mov w11, #0x7f800000
    cmp w10, w11
    b.hs 9f
    add w19, w22, #32
    and w10, w22, #0x7fffffff
    add x10, x26, w10, uxtw
    str w19, [x10, #12]
    add x1, x2, :lo12:g_regs
    str q0, [x1, #152]
    str q4, [x1, #168]
    mov v17.16b, v0.16b
    str q17, [sp, #144]
    mov w0, w19
    mov w20, w12
    adrp x4, ngb_fast_page_bytes
    b .L15508
9:
