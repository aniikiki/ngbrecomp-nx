/* Retained AArch64 guest ABI: EAX/ECX/ESP in w19/w20/w22, RAM in x26.
 * The normal C ABI preserves all guest registers while the board runs. */
.text
.p2align 2
.global ngb_reg_sub_00174B90
.type ngb_reg_sub_00174B90,%function
ngb_reg_sub_00174B90:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    mov x0, x26
    mov w1, w20
    add w2, w22, #4
    ldr w2, [x26, w2, uxtw]
    bl ngb_arcade_options
    ldp x29, x30, [sp], #16
    cbnz w0, 1f
    b ngb_original_00174B90
1:
    mov w19, #0
    add w22, w22, #8
    ret
.size ngb_reg_sub_00174B90,.-ngb_reg_sub_00174B90

.global ngb_reg_sub_0017CC80
.type ngb_reg_sub_0017CC80,%function
ngb_reg_sub_0017CC80:
    cmp w19, #2
    b.ls 1f
    b ngb_original_0017CC80
1:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    mov x0, x26
    bl ngb_arcade_cabinet
    ldp x29, x30, [sp], #16
    mov w19, #-1
    b ngb_original_0017CC80
.size ngb_reg_sub_0017CC80,.-ngb_reg_sub_0017CC80
.section .note.GNU-stack,"",%progbits
