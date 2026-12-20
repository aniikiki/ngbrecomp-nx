#include "model_walk.S"
.text
.macro check name, key, left, ticket, ptr, value, link
.global \name
\name:
    stp x26, x18, [sp, #-32]!
    str x0, [sp, #16]
    mov x26, x1
    mov x6, x0
    ldr \ticket, [x6]
    ldp w1, \left, [x6, #8]
    ldr \key, [x6, #16]
    ngb_model_walk 1f, 2f, \key, \left, \ticket, \ptr, \value, \link
1:  mov w7, #0
    b 3f
2:  mov w7, #1
3:  ldr x6, [sp, #16]
    str \ticket, [x6]
    stp w1, \left, [x6, #8]
    stp \key, w7, [x6, #16]
    ldp x26, x18, [sp], #32
    ret
.endm
check walk0, w10, w2, x11, 14, w15, w16
check walk1, w10, w2, x11, 5, w14, w15
check walk2, w4, w3, x10, 17, w18, w0
.section .note.GNU-stack,"",%progbits
