/* Pass the same two private register pointers as a generated guest. */
.text
.global try_scalar
.type try_scalar,%function
try_scalar:
    stp x26,x27,[sp,-32]!
    str x30,[sp,16]
    mov x26,x2
    mov x27,x3
    bl ngb_preserve_scalar
    ldr x30,[sp,16]
    ldp x26,x27,[sp],32
    ret
.size try_scalar,.-try_scalar

.global ngb_gate_ngb_guest_scalar_fallback
ngb_gate_ngb_guest_scalar_fallback:
    mov x0,0
    ret
.global ngb_gate_ngb_poll_due
ngb_gate_ngb_poll_due:
    brk #1
.section .note.GNU-stack,"",%progbits
