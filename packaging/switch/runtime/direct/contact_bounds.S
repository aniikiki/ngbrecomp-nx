/* 00140D33..00140E10 and the reject edge at 00140FC1. The loop owns three mapped spans until the next
 * guest call or poll. Check the record span on each link and preserve
 * the title's original per-field handling of split pages and special RAM. */
.macro ngb_contact_scan accept, done, poll, filter
    cbz x26, 9f
    lsr w0, w22, #12
    lsr w1, w24, #12
    ldr w0, [x27, w0, uxtw #2]
    ldr w1, [x27, w1, uxtw #2]
    adds w3, w22, #56
    ccmp w3, w0, #2, cc
    b.hs 9f
    adds w3, w24, #6
    ccmp w3, w1, #2, cc
    b.hs 9f
    /* x1 = stack, x8 = live record count, x9 = filter state. */
    and w1, w22, #0x7fffffff
    and w8, w3, #0x7fffffff
    add x1, x26, w1, uxtw
    add x8, x26, w8, uxtw
    add x9, x26, #0x7a8, lsl #12
    add x3, x26, #0x414, lsl #12
    adrp x10, ngb_guest_polls
    adrp x11, ngb_poll_mask
    adrp x12, ngb_pending_dpcs
    ldr w11, [x11, :lo12:ngb_poll_mask]
    ldr w12, [x12, :lo12:ngb_pending_dpcs]
1:
    lsr w0, w19, #12
    ldr w0, [x27, w0, uxtw #2]
    adds w7, w19, #56
    ccmp w7, w0, #2, cc
    b.hs 9f
    and w0, w19, #0x7fffffff
    add x0, x26, w0, uxtw
    /* Store both guest spills in order, even on a filtered record. */
    ldr w7, [x0, #16]
    add w7, w7, w24
    str w7, [x1, #24]
    ldr w20, [x9, #100]
    str w19, [x1, #16]
    cbnz w20, \filter
    ldur q0, [x28, #168]
    ldr s1, [x28, #136]
    ldr s6, [x3, #0x9c4]
    /* MOVAPS copies all of XMM3, ADDSS only modifies its low word. */
    stur q0, [x28, #120]
    .irp axis, 0, 4, 8
        ldr s2, [x0, #(32 + \axis)]
        ldr s5, [x1, #(48 + \axis)]
        ldr s4, [x0, #(48 + \axis)]
        fsub s2, s2, s5
.if \axis == 0
        fadd s0, s0, s6
        str s0, [x28, #120]
.endif
        fadd s4, s2, s4
        fadd s4, s4, s0
        fcmpe s4, s1
        b.mi 7f
        fsub s2, s2, s0
        fcmpe s2, s1
        b.gt 7f
    .endr
    /* MOVSS from memory zeros the other three lanes. The guest observes
     * both scalars from the axis that terminated the test. */
    stur q2, [x28, #152]
    stur q4, [x28, #184]
    b \accept
7:
    stur q2, [x28, #152]
    stur q4, [x28, #184]
    ldrh w7, [x8]
    add w23, w23, #1
    str w23, [x1, #20]
    cmp w7, w23, uxth
    b.ls \done
    /* Preserve the ticket in x0 for the original poll gate. The gate
     * resumes at the checked load of the next link on the guest stack. */
    ldr x0, [x10, :lo12:ngb_guest_polls]
    add x0, x0, #1
    str x0, [x10, :lo12:ngb_guest_polls]
    tst x0, x11
    ccmp w12, #0, #0, ne
    b.ne \poll
    ldr w19, [x1, #24]
    b 1b
9:
.endm
