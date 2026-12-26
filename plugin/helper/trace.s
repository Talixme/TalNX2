// saves everything that Trace_Handle may change. x16 is the record, and the game's own x16, x17 and x30 are on the stack
.section .text.Trace_Enter, "ax"
.balign 16
.global Trace_Enter
.hidden Trace_Enter
.hidden Trace_Handle
Trace_Enter:
    sub sp, sp, #752
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x18, x19, [sp, #128]
    stp x20, x21, [sp, #144]
    stp x22, x23, [sp, #160]
    stp x24, x25, [sp, #176]
    stp x26, x27, [sp, #192]
    stp x28, x29, [sp, #208]
    mrs x1, nzcv
    stp x1, x30, [sp, #224]
    stp q0, q1, [sp, #240]
    stp q2, q3, [sp, #272]
    stp q4, q5, [sp, #304]
    stp q6, q7, [sp, #336]
    stp q8, q9, [sp, #368]
    stp q10, q11, [sp, #400]
    stp q12, q13, [sp, #432]
    stp q14, q15, [sp, #464]
    stp q16, q17, [sp, #496]
    stp q18, q19, [sp, #528]
    stp q20, q21, [sp, #560]
    stp q22, q23, [sp, #592]
    stp q24, q25, [sp, #624]
    stp q26, q27, [sp, #656]
    stp q28, q29, [sp, #688]
    stp q30, q31, [sp, #720]
    mov x0, x16
    mov x1, sp
    bl Trace_Handle
    ldp q0, q1, [sp, #240]
    ldp q2, q3, [sp, #272]
    ldp q4, q5, [sp, #304]
    ldp q6, q7, [sp, #336]
    ldp q8, q9, [sp, #368]
    ldp q10, q11, [sp, #400]
    ldp q12, q13, [sp, #432]
    ldp q14, q15, [sp, #464]
    ldp q16, q17, [sp, #496]
    ldp q18, q19, [sp, #528]
    ldp q20, q21, [sp, #560]
    ldp q22, q23, [sp, #592]
    ldp q24, q25, [sp, #624]
    ldp q26, q27, [sp, #656]
    ldp q28, q29, [sp, #688]
    ldp q30, q31, [sp, #720]
    ldp x1, x30, [sp, #224]
    msr nzcv, x1
    ldp x0, x1, [sp, #0]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x9, [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldr x19, [sp, #136]
    ldp x20, x21, [sp, #144]
    ldp x22, x23, [sp, #160]
    ldp x24, x25, [sp, #176]
    ldp x26, x27, [sp, #192]
    ldp x28, x29, [sp, #208]
    add sp, sp, #752
    ret

// the kernel starts the process again at its first instruction when a thread touches memory that it may not. x0 is the kind, x1 has
// x0 to x8, lr, sp, pc and more of the thread. all other registers are still the thread's. only one thread is here at a time
.section .text.Debug_Enter, "ax"
.balign 16
.global Debug_Enter
.hidden Debug_Enter
.hidden Debug_Handle
.hidden g_DebugStackEnd
.hidden g_DebugOriginal
Debug_Enter:
    cbz x0, 2f
    cbz x1, 2f
    mov x3, sp
    adrp x2, g_DebugStackEnd
    add x2, x2, :lo12:g_DebugStackEnd
    mov sp, x2
    sub sp, sp, #720
    stp x0, x1, [sp, #0]
    str x3, [sp, #16]
    str x9, [sp, #24]
    stp x10, x11, [sp, #32]
    stp x12, x13, [sp, #48]
    stp x14, x15, [sp, #64]
    stp x16, x17, [sp, #80]
    stp x18, x19, [sp, #96]
    stp x20, x21, [sp, #112]
    stp x22, x23, [sp, #128]
    stp x24, x25, [sp, #144]
    stp x26, x27, [sp, #160]
    stp x28, x29, [sp, #176]
    str x30, [sp, #192]
    stp q0, q1, [sp, #208]
    stp q2, q3, [sp, #240]
    stp q4, q5, [sp, #272]
    stp q6, q7, [sp, #304]
    stp q8, q9, [sp, #336]
    stp q10, q11, [sp, #368]
    stp q12, q13, [sp, #400]
    stp q14, q15, [sp, #432]
    stp q16, q17, [sp, #464]
    stp q18, q19, [sp, #496]
    stp q20, q21, [sp, #528]
    stp q22, q23, [sp, #560]
    stp q24, q25, [sp, #592]
    stp q26, q27, [sp, #624]
    stp q28, q29, [sp, #656]
    stp q30, q31, [sp, #688]
    mov x2, sp
    bl Debug_Handle
    mov w4, w0
    ldp q0, q1, [sp, #208]
    ldp q2, q3, [sp, #240]
    ldp q4, q5, [sp, #272]
    ldp q6, q7, [sp, #304]
    ldp q8, q9, [sp, #336]
    ldp q10, q11, [sp, #368]
    ldp q12, q13, [sp, #400]
    ldp q14, q15, [sp, #432]
    ldp q16, q17, [sp, #464]
    ldp q18, q19, [sp, #496]
    ldp q20, q21, [sp, #528]
    ldp q22, q23, [sp, #560]
    ldp q24, q25, [sp, #592]
    ldp q26, q27, [sp, #624]
    ldp q28, q29, [sp, #656]
    ldp q30, q31, [sp, #688]
    ldr x9, [sp, #24]
    ldp x10, x11, [sp, #32]
    ldp x12, x13, [sp, #48]
    ldp x14, x15, [sp, #64]
    ldp x16, x17, [sp, #80]
    ldp x18, x19, [sp, #96]
    ldp x20, x21, [sp, #112]
    ldp x22, x23, [sp, #128]
    ldp x24, x25, [sp, #144]
    ldp x26, x27, [sp, #160]
    ldp x28, x29, [sp, #176]
    ldr x30, [sp, #192]
    ldp x0, x1, [sp, #0]
    ldr x3, [sp, #16]
    mov sp, x3
    cbz w4, 2f
    mov w0, #0
.ifdef TAL_HOST
    brk #0x28
.else
    svc #0x28
.endif
    b .
2:  adrp x2, g_DebugOriginal
    ldr x2, [x2, :lo12:g_DebugOriginal]
    br x2
