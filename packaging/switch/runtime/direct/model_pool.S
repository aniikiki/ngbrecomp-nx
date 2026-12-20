/* At both allocation loops x0 is the current ticket and w1 is its mask.
 * The 2048 model records occupy static image RAM, each with a live byte
 * at offset 16. No other guest worker can run between two due polls.
 * Leave the first possible empty record and the end test to the guest.
 * Its original add/store immediately publishes the next ticket. */
.macro ngb_model_pool_prefix cursor, flag
    adrp x5, ngb_pending_dpcs
    ldr w5, [x5, :lo12:ngb_pending_dpcs]
    cbnz w5, 9f
    add w5, w1, #1
    tst w5, w1
    b.ne 9f
    bic w9, w1, w0
    cmp w9, #4
    b.lo 9f
    cbz x26, 9f
    mov w10, #0x8680
    movk w10, #0xd2, lsl #16
    sub w10, \cursor, w10
    cmp w10, #0x2a, lsl #12
    b.hi 9f
    add x11, x26, \cursor, uxtw
1:
    cmp w10, #(4 * 84)
    b.ls 9f
    sub x11, x11, #(4 * 84)
    ldrb w5, [x11, #(3 * 84 + 16)]
    ldrb w6, [x11, #(2 * 84 + 16)]
    ldrb w7, [x11, #(84 + 16)]
    ldrb w8, [x11, #16]
    cbz w5, 9f
    cbz w6, 9f
    cbz w7, 9f
    cbz w8, 9f
    sub \cursor, \cursor, #(4 * 84)
    sub w10, w10, #(4 * 84)
    bfi \flag, w8, #0, #8
    add x0, x0, #4
    sub w9, w9, #4
    cmp w9, #4
    b.hs 1b
9:
.endm
