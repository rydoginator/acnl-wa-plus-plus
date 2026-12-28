// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from Test 2 hook.s, 2026-12-22
.syntax unified
.arm
.global rawlayout,rawshow
@ Put back the compare we hooked. The next instruction still needs its flags.
rawlayout:
 cmp r2,#0
 b layout_continue
rawshow:
 push {r4,r5,r6,lr}
 b show_continue

.global bone
bone:
 mov r2,#0
 b paletteMatrix

@ procDraw_ binds, clears, draws and transfers each screen. Skip the whole
@ pass on a midpoint for the screen that stays at its native rate.
.global topPass, bottomPass, endPass, displaySlots
topPass:
 ldrb r0,[r4,#0x180]
 tst r0,#1
 bne bottomPass
 ldr r0,[r4,#284]
 b top_continue
bottomPass:
 ldrb r0,[r4,#0x180]
 tst r0,#4
 bne endPass
 ldrb r0,[r4,#0x1e8]
 and r0,r0,#4
 strb r0,[r4,#0x182]
 ldr r0,[r4,#288]
 b bottom_continue
endPass:
 mov r0,#0
 strb r0,[r4,#0x182]
 ldr r0,[r4,#284]
 b draw_exit

@ swapBuffer_ has computed the previous slot in r5. The older slot still
@ contains the last complete image of a skipped screen. Keep both top eyes
@ together. r6 is saved by the native prologue and dead until its epilogue.
displaySlots:
 ldrb r1,[r4,#0x181]
 add r6,r4,r5,lsl #2
 subs r0,r5,#1
 movmi r0,#2
 add r0,r4,r0,lsl #2
 tst r1,#1
 moveq r5,r6
 movne r5,r0
 tst r1,#4
 movne r6,r0
 b display_continue

.global flowerLookup
.type flowerLookup,%function
flowerLookup:
 push {r4,lr}
 mov r1,r5
 bl selectFlower
 mov r5,r1
 pop {r4,pc}

@ Native indices end at 134. Alias keys select the model's own material
@ through the original moveq r3,r5 without changing FgShape.bin.
.global selectMaterial
.type selectMaterial,%function
selectMaterial:
 cmp r5,#135
 ldrsblo r3,[r4,#4]
 movhs r3,#0
 bx lr

@ Vapecord expands FontHeap before the framework creates graphicHeap.
@ Only on the smaller device root, cover the visitor module from graphics
@ headroom so SystemHeap can still serve dialogue and menu allocations.
@ sead::Heap has size at +0x20 and parent at +0x24.
.equ visitBytes, 0x98000
.global createGraphicsHeap
.type createGraphicsHeap,%function
createGraphicsHeap:
 push {r4,lr}
 ldr ip,=0x6af000
 cmp r0,ip
 bne 1f
 cmp r2,#0
 beq 1f
 ldr r4,[r2,#0x20]
 ldr ip,=(0x31b8000 - visitBytes)
 cmp r4,ip
 bne 1f
 ldr ip,=fontHeapSlot
 ldr ip,[ip]
 cmp ip,#0
 beq 1f
 ldr r4,[ip,#0x24]
 cmp r4,r2
 ldreq r4,[ip,#0x20]
 ldreq ip,=0x169000
 cmpeq r4,ip
 subeq r0,r0,#visitBytes
1:
 pop {r4,lr}
 b makeChildHeap
.ltorg

.section .of_flowers,"ax",%progbits
.arm
.global flowerRequestAlloc
.type flowerRequestAlloc,%function
@ r4 tells us which file asked for the memory. Other loads can use the same heap.
flowerRequestAlloc:
 mov r3,r4
 b flowerAllocate
