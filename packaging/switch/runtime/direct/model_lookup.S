/* The three ordered model lookups use the same node layout. One guest
 * CPU owns the list until the next due poll. Keep the page check across
 * adjacent nodes, and pass the final load directly to the guest compare.
 * x0/x1 are outputs of the replaced loads. The slow path defines both. */
.macro ngb_lookup_prefix node, key, mask, compare, set_key
    adrp x11, ngb_pending_dpcs
    ldr w11, [x11, :lo12:ngb_pending_dpcs]
    cbnz w11, 9f
    ldr x11, [x2, :lo12:ngb_guest_polls]
    ldr w12, [\mask, :lo12:ngb_poll_mask]
1:
    lsr w14, \node, #12
    ldr w1, [x27, w14, uxtw #2]
    and w14, \node, #0xfffff000
    /* x27 gives the exclusive limit for a four-byte load. Require the
     * complete page, including the last word. Exclude address wrap. */
    sub w15, w1, w14
    /* In a tagged table a full page has a limit in 4090..4092.
     * The retained table uses 4093. No other page may be scanned. */
    sub w15, w15, #4090
    cmp w15, #3
    b.hi 8f
    sub w15, \node, w14
    cmp w15, #4080
    b.hi 8f
    /* Model lists often follow consecutive 84-byte records backwards.
     * For a low-bit mask, mask & ~ticket counts the safe steps before
     * the next poll. x16 and x17 are scratch at all three retained sites. */
    add w16, w12, #1
    tst w16, w12
    b.ne 2f
    bic w16, w12, w11
    cmp w16, #4
    b.lo 2f
    and w17, \node, #0x7fffffff
    add x17, x26, w17, uxtw
4:
    /* Require all four records and their successor on this page. Test
     * the actual key and link of every record, including unordered lists. */
    cmp w15, #(4 * 84)
    b.ls 2f
    .irp offset, 0, 84, 168, 252
        ldur w13, [x17, #(4 - \offset)]
        ldur w0, [x17, #(12 - \offset)]
        add w13, w13, #(84 + \offset)
        cmp w13, \node
        b.ne 2f
        cmp w0, \key
        b.hs .Llookup_hit\@_\offset
    .endr
    sub \node, \node, #(4 * 84)
    sub w15, w15, #(4 * 84)
    add x11, x11, #4
    sub x17, x17, #(4 * 84)
    sub w16, w16, #4
    cmp w16, #4
    b.hs 4b
    b 2f
    /* The matching load is still in w0. Publish the ticket for that
     * record only. A broken link resumes at the uncommitted group head. */
    .irp offset, 0, 84, 168, 252
.Llookup_hit\@_\offset:
.if \offset
        sub \node, \node, #\offset
.endif
        add x13, x11, #((\offset / 84) + 1)
        b 3f
    .endr
2:
    add x13, x11, #1
    tst x13, x12
    b.eq 8f
    and w15, \node, #0x7fffffff
    add x15, x26, w15, uxtw
    ldr w0, [x15, #12]
    ldr w15, [x15, #4]
    cmp w0, \key
    b.hs 3f
    cbz w15, 8f
    mov \node, w15
    mov x11, x13
    sub w15, w15, w14
    cmp w15, #4080
    b.ls 2b
    b 1b
3:
    str x13, [x2, :lo12:ngb_guest_polls]
.if \set_key
    mov w1, \key
.endif
    b \compare
8:
    str x11, [x2, :lo12:ngb_guest_polls]
9:
.endm
