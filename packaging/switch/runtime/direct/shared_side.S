/* 00035DAE. Global vertex records start at 0x494be0 and have
 * a 64-byte stride. Each has three ordered XYZ triples at 16-byte
 * intervals. Only the index advances in opposite directions on the
 * two sides. Keep every component comparison in guest order.
 *
 * x4 is the checked stack pointer at .L158. It must not overlap
 * either data region. Page tag bit 0 at offset 0x1250 covers both
 * pages of vertex records. w23 is the current index. Require the
 * saved indices and the pointer to the other record to agree.
 *
 * Stay before the next interrupt or scheduler poll, including the
 * extra poll after a matching triple. No guest writes until either
 * commit point. Unordered comparisons resume in the original loop. */
    cbnz w21, 9f
    cmp w22, #0x500, lsl #12
    b.lo 9f
    cmp w23, #63
    b.hi 9f
    ldp w11, w12, [x28, #-176]
    ldur x0, [x28, #-184]
    ldr w5, [x4, #40]
    ldr w6, [x27, #0x1250]
    cbnz w12, 9f
    add w13, w11, #1
    tst w13, w11
    b.ne 9f
    bic w14, w11, w0
    cmp w14, #12
    b.lo 9f
    tbz w6, #0, 9f
    mov w1, #0x4be0
    movk w1, #0x49, lsl #16
    sub w2, w5, #4
    sub w3, w2, w1
    cmp w3, #0xfc0
    b.hi 9f
    add x6, x26, w2, uxtw
    add x3, x26, w1, uxtw
    uxtw x2, w23
    add x3, x3, x2, lsl #6
    ldr w10, [x4, #20]
    ldr w11, [x4, #44]
    cmp w10, #63
    b.hi 9f
    cmp w23, w11
    b.ne 9f
    add w15, w1, w10,lsl #6
    add w15, w15, #4
    cmp w15, w5
    b.ne 9f
    mov x7, x3
    mov w8, w19
    mov w9, w14
    mov w12, #3
1:
    mov w14, #0
    mov x13, x6
2:
    ldr s23, [x3]
    ldr s25, [x13]
    fcmp s23, s25
    b.vs 9f
    b.ne 5f
    ldr s23, [x3, #4]
    ldr s25, [x13, #4]
    fcmp s23, s25
    b.vs 9f
    b.ne 5f
    ldr s23, [x3, #8]
    ldr s25, [x13, #8]
    fcmp s23, s25
    b.vs 9f
    b.ne 5f
    /* Each match adds a poll before inspecting the adjacent vertex.
     * Keep enough tickets for all remaining primary comparisons. */
    cmp w9, #13
    b.lo 9f
    sub w9, w9, #1
    add x0, x0, #1
    cmp w12, #1
    add x15, x3, #16
    csel x15, x7, x15,eq
    sub x16, x13, #16
    add x17, x6, #32
    cmp w14, #0
    csel x16, x17, x16,eq
    lsl w8, w10, #2
    ldr s23, [x15]
    ldr s25, [x16]
    fcmp s23, s25
    b.vs 9f
    b.ne 5f
    ldr s23, [x15, #4]
    ldr s25, [x16, #4]
    fcmp s23, s25
    b.vs 9f
    b.ne 5f
    ldr s23, [x15, #8]
    ldr s25, [x16, #8]
    fcmp s23, s25
    b.vs 9f
    b.eq 6f
5:
    add w14, w14, #1
    add x13, x13, #16
    eor w11, w14, #3
    cbnz w11, 2b
    sub w12, w12, #1
    add x3, x3, #16
    cbnz w12, 1b
    /* No shared edge. Keep the flags and scalar loaded by the
     * last comparison, both exhausted loop counters and all polls. */
    cset w11,mi
    orr w11, w11, #2
    bfi w8, w11, #8, #8
    mov w19, w8
    stur q23, [x28, #120]
    add w20, w5, #48
    mov w21, #3
    mov w24, #3
    mov w25, #5
    stp w21, w24, [x4, #28]
    add x0, x0, #12
    stur x0, [x28, #-184]
    b .L161
6:
    /* Both triples match. Restore the live point offsets and spill
     * slots before the original code updates both edge masks. */
    mov w11, #3
    sub w11, w11, w12
    stp w11, w14, [x4, #28]
    stur q23, [x28, #120]
    add w25, w14, #2
    add w20, w5, w14,lsl #4
    add w17, w25, w11,lsl #2
    add x0, x0, x17
    stur x0, [x28, #-184]
    fmov s19, s23
    fmov s21, s25
    sub x2, x7, x23,lsl #6
    sub w21, w16, w2
    sub w24, w15, w2
    mov w23, #3
    mov w11, w8
    b .L216
9:
