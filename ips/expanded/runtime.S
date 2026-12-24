/* Minimal ARM EABI memory helpers, independent of game and plugin runtimes. */
.syntax unified
.arch armv6k
.arm
.section .text,"ax",%progbits
.global __aeabi_memcpy
.global __aeabi_memcpy4
.global __aeabi_memcpy8
.type __aeabi_memcpy,%function
.type __aeabi_memcpy4,%function
.type __aeabi_memcpy8,%function
@ The 4 and 8 suffixes describe alignment. r2 still counts bytes.
__aeabi_memcpy:
__aeabi_memcpy4:
__aeabi_memcpy8:
    cmp r2,#0
    bxeq lr
1:  ldrb r3,[r1],#1
    strb r3,[r0],#1
    subs r2,r2,#1
    bne 1b
    bx lr
.size __aeabi_memcpy, .-__aeabi_memcpy
