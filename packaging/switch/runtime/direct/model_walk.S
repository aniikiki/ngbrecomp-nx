/* The caller has checked the interrupt flag and low-bit poll mask.
 * w1 is the live node, left counts the remaining links before delivery.
 * Use the fixed image only. With the first node in 0x9000..0xfff000,
 * all six records lie between the tick page and the VM arena. Each
 * link and key is still read in guest order. No sortedness is assumed. */
.macro ngb_model_walk page, done, key, left, ticket, ptr, value, link
.Lwalk\@:
    sub w\ptr, w1, #9, lsl #12
    cmp w\ptr, #0xff6, lsl #12
    ccmp \left, #6, #0, ls
    b.lo \page
    add x\ptr, x26, w1, uxtw
    sub x\ptr, x\ptr, #168
    /* Center the base so every 84-byte stride fits the load immediate. */
    .irp row, 0, 1, 2, 3, 4, 5
        ldr \value, [x\ptr, #(180 - 84 * \row)]
        cmp \value, \key
        b.hs .Lhit\@_\row
        ldr \link, [x\ptr, #(172 - 84 * \row)]
        sub \value, w1, #(84 * (\row + 1))
        cmp \link, \value
        b.ne .Lother\@_\row
    .endr
    sub w1, w1, #504
    add \ticket, \ticket, #6
    subs \left, \left, #6
    b.ne .Lwalk\@
    b \done

    /* Keep the last node for the original compare and poll. */
    .irp row, 0, 1, 2, 3, 4, 5
.Lhit\@_\row:
        .if \row
            sub w1, w1, #(84 * \row)
            add \ticket, \ticket, #\row
            sub \left, \left, #\row
        .endif
        b \done
    .endr
    /* A nonconsecutive link is valid. Consume only the confirmed prefix,
     * then check the actual successor again before its first read. */
    .irp row, 0, 1, 2, 3, 4, 5
.Lother\@_\row:
        cbz \link, .Lhit\@_\row
        mov w1, \link
        add \ticket, \ticket, #(\row + 1)
        subs \left, \left, #(\row + 1)
        b.ne .Lwalk\@
        b \done
    .endr
.endm
