/* w20 is the next guest word. Neither a valid command nor the terminator
   can be consumed here. Keep w21 as the result of the last subtraction. */
.macro ngb_scan_words lo
    /* x2 and x3 already address the poll globals at all three back edges.
     * Never cross the next due poll, or fall through a slow memory access.
     * x27 holds the exclusive limit for starting a four-byte load. */
    adrp x10, ngb_pending_dpcs
    lsr w11, w20, #12
    ldr w10, [x10, :lo12:ngb_pending_dpcs]
    ldr w11, [x27, x11, lsl #2]
    ldr x12, [x2, :lo12:ngb_guest_polls]
    ldr w13, [x3, :lo12:ngb_poll_mask]
    cbnz w10, 9f
    cmp w11, w20
    b.ls 9f
    add w14, w13, #1
    tst w14, w13
    b.ne 9f
    /* Round up the number of permitted start addresses to count words.
     * This works for unaligned addresses and partial pages too. */
    sub w11, w11, w20
    bic w13, w13, w12
    add w11, w11, #3
    lsr w11, w11, #2
    cmp w11, w13
    csel w11, w11, w13, ls
    cbz w11, 9f
    and x14, x20, #0x7fffffff
    add x14, x26, x14
    mov w15, #0x90000000
    add w16, w15, #\lo
    add w15, w15, #13
    mov w10, #0
    /* Each pass accepts four adjacent tags. Stop before the first tag
     * in range or 0x9000000d. Resolve a mixed group in scalar order. */
    cmp w11, #4
    b.lo 2f
    dup v1.4s, w16
    dup v2.4s, w15
    movi v3.4s, #3
1:
    ldr q0, [x14, x10]
    cmeq v4.4s, v0.4s, v2.4s
    sub v0.4s, v0.4s, v1.4s
    cmhs v5.4s, v3.4s, v0.4s
    orr v4.16b, v4.16b, v5.16b
    umaxv s4, v4.4s
    fmov w17, s4
    cbnz w17, 2f
    umov w21, v0.s[3]
    add w10, w10, #16
    sub w11, w11, #4
    cmp w11, #4
    b.hs 1b
    cbz w11, 3f
2:
    ldr w17, [x14, x10]
    sub w0, w17, w16
    cmp w0, #3
    ccmp w17, w15, #4, hi
    b.eq 3f
    mov w21, w0
    add w10, w10, #4
    subs w11, w11, #1
    b.ne 2b
3:
    add w20, w20, w10
    add x12, x12, x10, lsr #2
    str x12, [x2, :lo12:ngb_guest_polls]
9:
.endm
