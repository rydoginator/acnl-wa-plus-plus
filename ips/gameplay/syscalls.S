.syntax unified
.arch armv6k
.arm
.text
.global svcQueryMemory
.type svcQueryMemory,%function
@ Save both output pointers first. The kernel hands the results back in registers.
svcQueryMemory:
    push {r4-r6,lr}
    push {r0,r1}
    svc 0x02    @ QueryMemory
    pop {r6,r12}
    stmia r6,{r1-r4}
    str r5,[r12]
    pop {r4-r6,pc}
.global svcControlMemory
.type svcControlMemory,%function
svcControlMemory:
    push {r4-r6,lr}
    mov r6,r0
    ldr r0,[sp,#16]
    ldr r4,[sp,#20]
    svc 0x01    @ ControlMemory
    str r1,[r6]
    pop {r4-r6,pc}
.global __aeabi_uidiv
.global __aeabi_uidivmod
.type __aeabi_uidiv,%function
.type __aeabi_uidivmod,%function
__aeabi_uidiv:
__aeabi_uidivmod:
    push {r4,lr}
    sub sp,sp,#8
    mov r2,sp
    bl of_div
    ldr r1,[sp]
    add sp,sp,#8
    pop {r4,pc}
.global __aeabi_idiv
.global __aeabi_idivmod
.type __aeabi_idiv,%function
.type __aeabi_idivmod,%function
__aeabi_idiv:
__aeabi_idivmod:
    push {r4-r6,lr}
    mov r4,r0
    eor r5,r0,r1
    cmp r0,#0
    rsbmi r0,r0,#0
    cmp r1,#0
    rsbmi r1,r1,#0
    bl __aeabi_uidivmod
    cmp r5,#0
    rsbmi r0,r0,#0
    cmp r4,#0
    rsbmi r1,r1,#0
    pop {r4-r6,pc}

// Clang may lower packed 32-bit accesses to these ARM EABI helpers.
.global __aeabi_uread4
.type __aeabi_uread4,%function
__aeabi_uread4:
    ldrb r1,[r0,#1]
    ldrb r2,[r0,#2]
    ldrb r3,[r0,#3]
    ldrb r0,[r0]
    orr r0,r0,r1,lsl #8
    orr r0,r0,r2,lsl #16
    orr r0,r0,r3,lsl #24
    bx lr

.global __aeabi_uwrite4
.type __aeabi_uwrite4,%function
__aeabi_uwrite4:
    strb r0,[r1]
    lsr r2,r0,#8
    strb r2,[r1,#1]
    lsr r2,r0,#16
    strb r2,[r1,#2]
    lsr r2,r0,#24
    strb r2,[r1,#3]
    bx lr

.global __aeabi_uwrite8
.type __aeabi_uwrite8,%function
__aeabi_uwrite8:
    push {r0-r2,lr}
    mov r1,r2
    bl __aeabi_uwrite4
    ldr r0,[sp,#4]
    ldr r1,[sp,#8]
    add r1,r1,#4
    bl __aeabi_uwrite4
    pop {r0-r2,pc}

@ Called only from expanded RX code. No execution from the gateway page
@ while it is writable. r0 = real process handle, r1 = permission.
.global ofProtectGates
.type ofProtectGates,%function
ofProtectGates:
    push {r4,r5}
    mov r5,r1
    ldr r1,=0x839000
    mov r2,r1
    mov r3,#0x1000
    mov r4,#6
    svc 0x70    @ ControlProcessMemory
    pop {r4,r5}
    bx lr

.global ofSyncCode
.type ofSyncCode,%function
ofSyncCode:
    @ CTRPF svcFlushEntireDataCache / svcInvalidateEntireInstructionCache
    svc 0x92    @ FlushEntireDataCache
    svc 0x94    @ InvalidateEntireInstructionCache
    bx lr
.ltorg

@ Luma 13.5 GetSystemInfo type 0x10000, parameter 0x201.
@ Return false on any error or an unexpected 64-bit response.
.global ofNew3DS
.type ofNew3DS,%function
ofNew3DS:
    mov r0,#0
    mov r1,#0x10000
    mov r2,#0x200
    add r2,r2,#1
    svc 0x2a    @ GetSystemInfo
    cmp r0,#0
    cmpeq r1,#1
    cmpeq r2,#0
    moveq r0,#1
    movne r0,#0
    bx lr
.size ofNew3DS,.-ofNew3DS
