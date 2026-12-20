/* D3DX matrix product. Use the original function when its checkpoint can
 * dispatch a callback. In particular a callback may change the arguments
 * on the guest stack, so that case cannot use our preloaded pointers. */
#include "model_matrix.S"
.text
.p2align 5
.global __wrap_ngb_reg_sub_00328232
.type __wrap_ngb_reg_sub_00328232, %function
__wrap_ngb_reg_sub_00328232:
    cbz x26, 9f
#ifdef NGB_FAULT_ONLY
    ldur x8, [x28, #-184]
#else
    ldp x7, x8, [x28, #-192]
#endif
    ldp w9, w13, [x28, #-176]
#ifndef NGB_FAULT_ONLY
    add x14, x7, #1
    cmp x14, #48
    b.ls 9f
#endif
    add x8, x8, #1
    tst x8, x9
    ccmp w13, #0, #0, ne
    b.ne 9f
    adrp x10, ngb_fast_page_bytes
    add x10, x10, :lo12:ngb_fast_page_bytes
    add w0, w22, #4
    ngb_matrix_span w0, 12, x1
    ldp w2, w3, [x1]
    ldr w4, [x1, #8]
    ngb_matrix_span w2, 64, x2
    ngb_matrix_span w3, 64, x3
    ngb_matrix_span w4, 64, x4

    /* Fetch both inputs before any store, including in-place products.
     * Keep all four independent chains in flight without fusing an add. */
    ldp q0, q1, [x3]
    ldp q2, q3, [x3, #32]
    ldp q4, q5, [x4]
    ldp q6, q7, [x4, #32]
.macro product_column row, lane, a, b, c, d
    fmul v\a\().4s, v\row\().4s, v0.s[\lane]
    fmul v\b\().4s, v\row\().4s, v1.s[\lane]
    fmul v\c\().4s, v\row\().4s, v2.s[\lane]
    fmul v\d\().4s, v\row\().4s, v3.s[\lane]
.endm
    product_column 4, 0, 16, 17, 18, 19
    product_column 5, 1, 20, 21, 22, 23
    product_column 6, 2, 24, 25, 26, 27
    product_column 7, 3, 28, 29, 30, 31
.purgem product_column
.macro product_sum a, b, c, d
    fadd v16.4s, v16.4s, v\a\().4s
    fadd v17.4s, v17.4s, v\b\().4s
    fadd v18.4s, v18.4s, v\c\().4s
    fadd v19.4s, v19.4s, v\d\().4s
.endm
    product_sum 20, 21, 22, 23
    product_sum 24, 25, 26, 27
    product_sum 28, 29, 30, 31
.purgem product_sum
    /* Operand order can affect NaN payloads. Retry exceptional results
     * with the retained code before changing any guest-visible state. */
    fabs v0.4s, v16.4s
    fabs v1.4s, v17.4s
    fabs v2.4s, v18.4s
    fabs v3.4s, v19.4s
    umax v0.4s, v0.4s, v1.4s
    umax v2.4s, v2.4s, v3.4s
    umax v0.4s, v0.4s, v2.4s
    umaxv s0, v0.4s
    fmov w0, s0
    mov w9, #0x7f800000
    cmp w0, w9
    b.hs 9f
#ifdef NGB_FAULT_ONLY
    stur x8, [x28, #-184]
#else
    and x7, x7, #31
    mov w0, #0x8232
    movk w0, #0x32, lsl #16
    sub x9, x28, #128
    stp x14, x8, [x28, #-192]
    stur w0, [x28, #-168]
    str w0, [x9, x7, lsl #2]
#endif
    add x0, x28, #120
    stp q27, q31, [x0]
    ldr w20, [x1]
    stp q16, q17, [x0, #32]
    stp q18, q19, [x0, #64]
    stp q16, q17, [x2]
    stp q18, q19, [x2, #32]
    ldr w19, [x1]
    add w22, w22, #16
    ret
9:
    b __real_ngb_reg_sub_00328232
.size __wrap_ngb_reg_sub_00328232, .-__wrap_ngb_reg_sub_00328232
.section .note.GNU-stack,"",%progbits
