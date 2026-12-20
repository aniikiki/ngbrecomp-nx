    // Following the blend, require the same stack and pointer proofs as the
    // retained path. A low or aliased stack could overlap the literal pool.
    cbz x26, .Lblend_scalar
    lsr w3, w22, 24
    cbz w3, .Lblend_scalar
    tbnz w22, 31, .Lblend_scalar
    lsr w4, w22, 12
    sub w5, w22, 4
    sub w6, w22, 12
    ldr w7, [x27, x4, lsl 2]
    lsr w5, w5, 12
    lsr w6, w6, 12
    ldr w8, [x27, x5, lsl 2]
    ldr w9, [x27, x6, lsl 2]
    and w7, w7, w8
    and w7, w7, w9
    tbz w7, 0, .Lblend_scalar
    add x3, x26, w22, uxtw
    ldr w4, [x3, 40]
    lsr w5, w4, 12
    ldr w6, [x27, x5, lsl 2]
    tst w4, 3
    b.ne .Lblend_scalar
    tbz w6, 1, .Lblend_scalar
    // Keep inputs and outputs distinct until the guest memory reads finish.
    add x5, x26, 0x414000
    and w4, w4, 0x7fffffff
    add x4, x26, x4
    ldr s0, [x5, 2240]
    ldr s1, [x3, 156]
    ldr s2, [x3, 220]
    ldr s3, [x3, 160]
    ldr s4, [x3, 224]
    ldr s5, [x3, 164]
    ldr s6, [x3, 228]
    fadd s1, s1, s2
    ldp w19, w7, [x4]
    fadd s3, s3, s4
    fadd s5, s5, s6
    ldr s7, [x5, 2248]
    ldr w2, [sp, 32]
    fmul s1, s0, s1
    fmul s3, s0, s3
    fmul s5, s0, s5
    mov w8, 39670
    movk w8, 0x1d, lsl 16
    add w9, w22, 172
    add w20, w22, 76
    add w21, w22, 236
    sub w22, w22, 20
    str s1, [x3, 236]
    str s3, [x3, 240]
    stp s5, s7, [x3, 244]
    stp w24, w7, [x3, -8]
    stp w20, w9, [x3, -16]
    str w8, [x3, -20]
    str w2, [x28, 28]
    str w2, [x28, 36]
    stur q7, [x28, 120]
    stur q5, [x28, 136]
    b .L47271
.Lblend_scalar:
