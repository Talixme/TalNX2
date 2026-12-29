@ the game's loader finds the rest of the module with this. a subsdk's start never runs
    .syntax unified
    .arm
    .section .text.start, "ax"
    .hidden g_BssStart
    .hidden g_BssEnd
    .hidden g_ModuleObject
Start:
    b .
    .word Mod0 - Start
Mod0:
    .ascii "MOD0"
    .word _DYNAMIC - Mod0
    .word g_BssStart - Mod0
    .word g_BssEnd - Mod0
    .word 0
    .word 0
    .word g_ModuleObject - Mod0

    .macro FUNCTION name
    .section .text.\name, "ax"
    .global \name
    .hidden \name
    .type \name, %function
\name:
    .endm

@ in 32-bit processes the arguments are in the registers where 64-bit ones have them, 64-bit numbers need two, and what is left goes
@ into the free ones from r0 on
FUNCTION SvcQueryMemory         @ info, -, address
    push {r4-r11, lr}
    svc 0x06
    pop {r4-r11, pc}
FUNCTION SvcCreateThread        @ priority, entry, argument, stack end, core, handle*
    push {r4-r11, lr}
    ldr r4, [sp, #36]
    svc 0x08
    ldr r12, [sp, #40]
    str r1, [r12]
    pop {r4-r11, pc}
FUNCTION SvcStartThread         @ handle
    push {r4-r11, lr}
    svc 0x09
    pop {r4-r11, pc}
FUNCTION SvcSleepThread         @ low, high
    push {r4-r11, lr}
    svc 0x0B
    pop {r4-r11, pc}
FUNCTION SvcSetThreadCoreMask   @ handle, core, low, high
    push {r4-r11, lr}
    svc 0x0F
    pop {r4-r11, pc}
FUNCTION SvcCloseHandle         @ handle
    push {r4-r11, lr}
    svc 0x16
    pop {r4-r11, pc}
FUNCTION SvcGetSystemTick       @ -> low, high
    push {r4-r11, lr}
    svc 0x1E
    pop {r4-r11, pc}
FUNCTION SvcSendSyncRequest     @ session
    push {r4-r11, lr}
    svc 0x21
    pop {r4-r11, pc}
FUNCTION SvcGetInfo             @ sub id low, id, handle, sub id high, out*
    push {r4-r11, lr}
    svc 0x29
    ldr r12, [sp, #36]
    str r1, [r12]
    str r2, [r12, #4]
    pop {r4-r11, pc}
FUNCTION GetTls
    mrc p15, 0, r0, c13, c0, 3
    bx lr
