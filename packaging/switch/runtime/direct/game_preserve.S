/* The generated blocks keep live integer and vector temporaries across
 * rare exits. Only x0, x1, x16, x17, LR, flags and the guest registers
 * can change. The regular gates publish and reload the guest registers. */
.text
.macro preserve handler
    sub sp,sp,#656
    .cfi_def_cfa_offset 656
    stp x29,x30,[sp]
    .cfi_offset 29,-656
    .cfi_offset 30,-648
    stp x2,x3,[sp,#16]
    stp x4,x5,[sp,#32]
    stp x6,x7,[sp,#48]
    stp x8,x9,[sp,#64]
    stp x10,x11,[sp,#80]
    stp x12,x13,[sp,#96]
    stp x14,x15,[sp,#112]
    str x18,[sp,#128]
    stp q0,q1,[sp,#144]
    stp q2,q3,[sp,#176]
    stp q4,q5,[sp,#208]
    stp q6,q7,[sp,#240]
    stp q8,q9,[sp,#272]
    stp q10,q11,[sp,#304]
    stp q12,q13,[sp,#336]
    stp q14,q15,[sp,#368]
    stp q16,q17,[sp,#400]
    stp q18,q19,[sp,#432]
    stp q20,q21,[sp,#464]
    stp q22,q23,[sp,#496]
    stp q24,q25,[sp,#528]
    stp q26,q27,[sp,#560]
    stp q28,q29,[sp,#592]
    stp q30,q31,[sp,#624]
    bl \handler
    ldp q30,q31,[sp,#624]
    ldp q28,q29,[sp,#592]
    ldp q26,q27,[sp,#560]
    ldp q24,q25,[sp,#528]
    ldp q22,q23,[sp,#496]
    ldp q20,q21,[sp,#464]
    ldp q18,q19,[sp,#432]
    ldp q16,q17,[sp,#400]
    ldp q14,q15,[sp,#368]
    ldp q12,q13,[sp,#336]
    ldp q10,q11,[sp,#304]
    ldp q8,q9,[sp,#272]
    ldp q6,q7,[sp,#240]
    ldp q4,q5,[sp,#208]
    ldp q2,q3,[sp,#176]
    ldp q0,q1,[sp,#144]
    ldr x18,[sp,#128]
    ldp x14,x15,[sp,#112]
    ldp x12,x13,[sp,#96]
    ldp x10,x11,[sp,#80]
    ldp x8,x9,[sp,#64]
    ldp x6,x7,[sp,#48]
    ldp x4,x5,[sp,#32]
    ldp x2,x3,[sp,#16]
    ldp x29,x30,[sp]
    add sp,sp,#656
    .cfi_def_cfa_offset 0
    .cfi_restore 29
    .cfi_restore 30
    ret
.endm

.p2align 4
.global ngb_preserve_scalar
.hidden ngb_preserve_scalar
.type ngb_preserve_scalar, %function
ngb_preserve_scalar:
.cfi_startproc
    cmp w1,4
    b.hi 1f
    lsr w16,w0,12
    ldr w16,[x27,x16,lsl 2]
    cmp w0,w16
    b.hs 2f
3:
    and w0,w0,0x7fffffff
    add x0,x26,x0
    ret
2:
    /* The tagged limit reserves the last bytes even on an ordinary
     * page. Test the actual operand width before spilling 656 bytes.
     * A zero entry is always a slow mapping. */
    cbz w16,1f
    lsr w17,w0,12
    sub w16,w16,w17,lsl 12
    sub w16,w16,4090
    cmp w16,3
    b.hi 1f
    and w17,w0,4095
    add w17,w17,w1
    cmp w17,4096
    b.ls 3b
1:
    preserve ngb_gate_ngb_guest_scalar_fallback
.cfi_endproc
.size ngb_preserve_scalar,.-ngb_preserve_scalar

.global ngb_preserve_poll
.hidden ngb_preserve_poll
.type ngb_preserve_poll, %function
ngb_preserve_poll:
.cfi_startproc
    preserve ngb_gate_ngb_poll_due
.cfi_endproc
.size ngb_preserve_poll,.-ngb_preserve_poll
.section .note.GNU-stack,"",%progbits
