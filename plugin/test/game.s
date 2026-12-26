// a very small game. three parts of whole pages: code, constants and data
.section .game, "ax"
.balign 4096
.global game_code
game_code:
.global game_damage
game_damage:                    // x0 player, w1 damage
    ldr w8, [x0, #0x3C]
    subs w8, w8, w1
    csel w8, w8, wzr, gt
    str w8, [x0, #0x3C]
    ret
    nop
.global game_ammo
game_ammo:                      // shoots once, unless there is none
    ldr w8, [x0, #0x44]
    cbz w8, 1f
    sub w8, w8, #1
    str w8, [x0, #0x44]
1:  ret
.global game_heal
game_heal:                      // s0 of energy
    ldr s1, [x0, #0x40]
    fadd s1, s1, s0
    str s1, [x0, #0x40]
    ret
.global game_player
game_player:                    // the player, through a global
    adrp x8, game_data
    ldr x8, [x8, #0x100]
    ldr x0, [x8, #0x18]
    ret
.global game_update
game_update:
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    str x19, [sp, #16]
    bl game_player
    mov x19, x0
    mov w1, #1
    bl game_damage
    mov x0, x19
    bl game_ammo
    mov x0, x19
    fmov s0, #0.5
    bl game_heal
    bl game_steps
    adr x9, game_player
    blr x9
    adrp x0, game_text
    add x0, x0, :lo12:game_text
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
.global game_exclusive
game_exclusive:
1:  ldxr w8, [x0]
    add w8, w8, #1
    stxr w9, w8, [x0]
    cbnz w9, 1b
    ret
// fills all registers, goes through a place for a hook, and then checks them. returns 0 if nothing changed
.global game_registers
game_registers:
    stp x29, x30, [sp, #-176]!
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    stp x23, x24, [sp, #48]
    stp x25, x26, [sp, #64]
    stp x27, x28, [sp, #80]
    stp d8, d9, [sp, #96]
    stp d10, d11, [sp, #112]
    stp d12, d13, [sp, #128]
    stp d14, d15, [sp, #144]
    .irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,19,20,21,22,23,24,25,26,27,28,29,30
    mov x\n, #(0x1000 + \n)
    .endr
    .irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    movi v\n\().16b, #(\n + 1)
    .endr
    cmp x0, x1
.global game_registers_hook
game_registers_hook:
    str x5, [sp, #160]
    b.hs 9f                     // flags: 0x1000 is below 0x1001
    .irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,19,20,21,22,23,24,25,26,27,28,29,30
    sub x\n, x\n, #0x1000
    cmp x\n, #\n
    b.ne 9f
    .endr
    .irp n,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30
    movi v31.16b, #(\n + 1)
    cmeq v31.16b, v31.16b, v\n\().16b
    uminv b31, v31.16b
    umov w0, v31.b[0]
    cbz w0, 9f
    .endr
    mov x0, #0
    b 8f
9:  mov x0, #1
8:  ldp x19, x20, [sp, #16]
    ldp x21, x22, [sp, #32]
    ldp x23, x24, [sp, #48]
    ldp x25, x26, [sp, #64]
    ldp x27, x28, [sp, #80]
    ldp d8, d9, [sp, #96]
    ldp d10, d11, [sp, #112]
    ldp d12, d13, [sp, #128]
    ldp d14, d15, [sp, #144]
    ldp x29, x30, [sp], #176
    ret
.balign 8
.global game_accesses
game_accesses:
    str w4,[x1]
    ret
    str x4,[x1,#8]
    ret
    strb w4,[x1,#3]
    ret
    strh w4,[x1,#6]
    ret
    str xzr,[x1,#16]
    ret
    stur w4,[x1,#-4]
    ret
    stur x4,[x1,#-9]
    ret
    str w4,[x1],#4
    ret
    str x4,[x1,#-8]!
    ret
    strb w4,[x1,#1]!
    ret
    str w4,[x1,x2]
    ret
    str w4,[x1,w2,sxtw]
    ret
    str w4,[x1,x3,lsl #2]
    ret
    str x4,[x1,w3,uxtw #3]
    ret
    stp w4,w5,[x1]
    ret
    stp x4,x5,[x1,#16]
    ret
    stp x4,xzr,[x1,#-16]!
    ret
    stp w4,w5,[x1],#8
    ret
    stnp x4,x5,[x1]
    ret
    str b1,[x1]
    ret
    str h1,[x1,#2]
    ret
    str s1,[x1,#4]
    ret
    str d1,[x1,#8]
    ret
    str q1,[x1,#16]
    ret
    stur q1,[x1,#-3]
    ret
    str q1,[x1,#-16]!
    ret
    str s1,[x1],#4
    ret
    str d1,[x1,x3,lsl #3]
    ret
    stp s1,s2,[x1]
    ret
    stp d1,d2,[x1,#16]
    ret
    stp q1,q2,[x1,#-32]!
    ret
    stlr w4,[x1]
    ret
    stlrb w4,[x1]
    ret
    ldadd w3,w5,[x1]
    ret
    swp x4,x5,[x1]
    ret
    cas w4,w5,[x1]
    ret
    st1 {v1.4s},[x1]
    ret
    ldr w4,[x1]
    ret
    ldr x4,[x1,#8]
    ret
    ldrb w4,[x1,#3]
    ret
    ldrh w4,[x1,#6]
    ret
    ldrsb w4,[x1,#200]
    ret
    ldrsb x4,[x1,#200]
    ret
    ldrsh w4,[x1,#198]
    ret
    ldrsh x4,[x1,#198]
    ret
    ldrsw x4,[x1,#200]
    ret
    ldr w4,[x1],#4
    ret
    ldr x4,[x1,#-8]!
    ret
    ldr x4,[x1,x2]
    ret
    ldp w4,w5,[x1]
    ret
    ldp x4,x5,[x1],#16
    ret
    ldpsw x4,x5,[x1,#200]
    ret
    ldr b1,[x1]
    ret
    ldr s1,[x1,#4]
    ret
    ldr d1,[x1,#8]
    ret
    ldr q1,[x1,#16]
    ret
    ldr q1,[x1],#16
    ret
    ldp s1,s2,[x1]
    ret
    ldp d1,d2,[x1]
    ret
    ldp q1,q2,[x1,#32]
    ret
    ldar x4,[x1]
    ret
    ld1 {v1.4s},[x1]
    ret
.global game_accesses_end
game_accesses_end:
// for the steps
.global game_steps
game_steps:
    adr x8, game_steps
    ldr w9, 1f
    cmp w9, #5
    b.eq 2f
    nop
1:  .word 5
2:  tbnz w9, #0, 3f
    nop
3:  ret
.balign 4096
.global game_constants
game_constants:
    .word 4, 20, 3
    .asciz "GNU"
    .byte 0xDE,0xAD,0xBE,0xEF,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16
.balign 16
game_text:
    .asciz "Player_Update"
    .asciz "Not enough money"
.balign 16
.global game_vtable
game_vtable:
    .quad 0, 0, 0, 0
.balign 4096
.global game_data
game_data:
    .zero 4096
.global game_end
game_end:
