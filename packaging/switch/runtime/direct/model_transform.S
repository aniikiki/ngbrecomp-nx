    // Both predecessors have validated the source and destination matrix
    // pages and the ordinary stack span. Leave the original code for null RAM.
    cbz x26, .Lpost_scalar
    and w4, w0, 0x7fffffff
    add x3, x26, w10, uxtw
    add x4, x26, x4
    add x5, x26, w14, uxtw
    ldp q0, q1, [x4]
    ldp q2, q3, [x4, 32]
    stp q0, q1, [x5]
    stp q2, q3, [x5, 32]
    // Each multiply and addition has the operand order of its ARM64
    // counterpart, including which NaN propagates. Scalar results zero
    // the high 96 bits. All three stack loads precede the first update.
    ldr s0, [x3, 72]
    ldr s1, [x3, 68]
    ldr s2, [x3, 64]
    ldr s3, [x5, 32]
    ldr s4, [x5, 16]
    ldr s5, [x5]
    ldr s6, [x5, 48]
    fmul s3, s0, s3
    fmul s4, s1, s4
    fmul s5, s2, s5
    ldp s16, s17, [x5, 36]
    ldp s18, s19, [x5, 20]
    fadd s3, s3, s4
    ldp s21, s22, [x5, 4]
    fmul s16, s16, s0
    fmul s17, s17, s0
    fadd s3, s5, s3
    fmul s18, s18, s1
    fmul s19, s19, s1
    fmul s21, s21, s2
    fmul s22, s2, s22
    fadd s3, s6, s3
    fadd s16, s16, s18
    fadd s17, s19, s17
    ldp s4, s5, [x5, 52]
    str s3, [x5, 48]
    fadd s16, s21, s16
    fadd s17, s17, s22
    add x6, x28, 120
    mov w19, w0
    mov w20, w14
    fadd s16, s4, s16
    fadd s20, s5, s17
    mov w22, w10
    stp q20, q19, [x6]
    stp q22, q16, [x6, 32]
    str q21, [x6, 64]
    b .Lpost_fields
.Lpost_scalar:
