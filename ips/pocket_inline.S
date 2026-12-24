.syntax unified
.arch armv6k
.arm
.text
.align 2
.global OF_AppendPocketInline
.type OF_AppendPocketInline,%function
@ We got here through B. The game still needs LR and the flags when we jump back.
OF_AppendPocketInline:
    push {r0-r3,r12,lr}
    mrs r12,cpsr
    push {r12,lr}
    mov r0,fp
    mov r1,r4
    mov r2,r6
    @ We pushed eight words before looking up the pocket lock.
    ldr r3,[sp,#(OF_pocketLockSp + 32)] @ native lock plus saved registers
    bl OutdoorAppendRow
    add r4,r4,r0
    pop {r12,lr}
    msr cpsr_f,r12
    pop {r0-r3,r12,lr}
    add r6,r4,#1
    b native_pocket_resume
.size OF_AppendPocketInline, .-OF_AppendPocketInline
@ Both AutoCamp offset probes pass stage in r1. Their kind is constant.
.global CampShift
.type CampShift,%function
CampShift:
    mov r0,r8
    mov r2,r5
    mov r3,r6
    b OutdoorCampShift
.size CampShift, .-CampShift

@ AcFtr lamp color submission. Preserve the three native arguments.
.global LampColor
.type LampColor,%function
LampColor:
    mov r3,r4
    b OutdoorLampColor
.size LampColor, .-LampColor

@ AcFtr 0x57285C keeps the child in r4 and requests layer zero.
.global TableParent
.type TableParent,%function
TableParent:
    mov r3,r4
    b OutdoorTableParent
.size TableParent, .-TableParent

@ The matching child-list registration keeps the child in r6.
.global TableRegister
.type TableRegister,%function
TableRegister:
    mov r3,r6
    b OutdoorTableParent
.size TableRegister, .-TableRegister

@ Native Drop calls RequestThrow with r4=menu, r6=state table.
@ Only a committed surface debit takes Display's successful +16 state.
.global PocketGround
.type PocketGround,%function
PocketGround:
    push {r4,lr}
    mov r1,r4
    bl OutdoorDrop
    pop {r4,lr}
    cmn r0,#2
    bxne lr
    add r6,r6,#16
    sub pc,lr,#0x70
.size PocketGround, .-PocketGround
.section .note.GNU-stack,"",%progbits
