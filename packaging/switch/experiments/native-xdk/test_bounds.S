/* Enter either implementation using the retained ARM register ABI. */
.text
.global call_bounds
call_bounds:
    stp x29, x30, [sp, -96]!
    stp x19, x20, [sp, 16]
    stp x21, x22, [sp, 32]
    stp x23, x24, [sp, 48]
    stp x25, x26, [sp, 64]
    stp x27, x28, [sp, 80]
    adrp x28, g_regs
    add x28, x28, :lo12:g_regs
    mov x26, x1
    mov x27, x2
    ldp w19, w20, [x28]
    ldp w21, w22, [x28, 8]
    ldp w23, w24, [x28, 16]
    ldr w25, [x28, 24]
    blr x0
    stp w19, w20, [x28]
    stp w21, w22, [x28, 8]
    stp w23, w24, [x28, 16]
    str w25, [x28, 24]
    ldp x27, x28, [sp, 80]
    ldp x25, x26, [sp, 64]
    ldp x23, x24, [sp, 48]
    ldp x21, x22, [sp, 32]
    ldp x19, x20, [sp, 16]
    ldp x29, x30, [sp], 96
    ret

.global ngb_reg_checkpoint, ngb_gate_ngb_poll_due
ngb_reg_checkpoint:
ngb_gate_ngb_poll_due:
    ret

/* Crossing a page or using an alias still reads and writes the same test RAM. */
.global ngb_gate_ngb_guest_scalar_fallback
.global ngb_gate_ngb_guest_pointer
ngb_gate_ngb_guest_pointer:
ngb_gate_ngb_guest_scalar_fallback:
    and w0, w0, #0x7fffffff
    add x0, x26, w0, uxtw
    ret

.global ngb_gate_ngb_vector_read_slow
ngb_gate_ngb_vector_read_slow:
    and w0, w0, #0x7fffffff
    ldr q0, [x26, w0, uxtw]
    str q0, [x1]
    ret

.global ngb_gate_ngb_vector_write_slow
ngb_gate_ngb_vector_write_slow:
    and w0, w0, #0x7fffffff
    ldr q0, [x1]
    str q0, [x26, w0, uxtw]
    ret
.section .note.GNU-stack,"",%progbits
