/* Stock-header regional Azahar and Luma entry. Only mod-owned pages are allocated.
   Startup is single-threaded and the stock BSS clear has completed. */
.syntax unified
.arch armv6k
.arm
.text
.global bootstrap
.type bootstrap,%function
bootstrap:
    push {r0-r12,lr}
    mrs r6,cpsr
    push {r6,r7}
    mov r0,#0x100000
    ldr r1,[r0,#0x40]
    ldr r2,=stock_end
    cmp r1,r2
    ldreq r1,[r0,#0x44]
    ldreq r2,=stock_limit
    cmpeq r1,r2
    ldreq r1,[r0,#8]
    ldreq r2,=stock_init
    cmpeq r1,r2
    ldreq r0,=native_startup
    ldreq r1,[r0]
    ldreq r2,=0xe59f1044
    cmpeq r1,r2
    bne stop
    @ Refuse to replace an existing mapping, including a plugin mapping.
    ldr r2,=payload_entry
    svc 0x02    @ QueryMemory
    cmp r0,#0
    cmpeq r4,#0
    bne stop
    adds r2,r2,r1
    bcs stop
    ldr r0,=0xbfa000
    cmp r2,r0
    blo stop
    @ Commit one ordinary RW allocation at the upper edge of the normal
    @ application heap. Leave the low end free for ACNL and its CRO buffers.
    @ svcControlMemory(op,addr0,addr1,size,perm) returns the address in r1.
    mov r0,#3
    ldr r1,=heap_base
    mov r2,#0
    ldr r3,=mod_bytes
    mov r4,#3
    svc 0x01    @ ControlMemory
    cmp r0,#0
    bne stop
    ldr r0,=heap_base
    cmp r1,r0
    bne stop
    @ Gather packed bytes in scratch space inside the mod BSS.
    ldr r6,=first_run
    ldr r7,=heap_data
    add r7,r7,#0x3000
    mov r8,r7
    ldr r9,=packed_size
    add r9,r8,r9
next_run:
    ldr r0,=stock_data
    cmp r6,r0
    blo stop
    ldr r0,=stock_last
    cmp r6,r0
    bhi stop
    ldrb r0,[r6]
    add r4,r6,#1
    cmp r0,#255
    ldrbeq r0,[r4],#1
    ldrbeq r1,[r4],#1
    orreq r0,r0,r1,lsl #8
    @ Links 240..252 carry two payload bytes, stride 4..16. Unsigned
    @ subtraction keeps the terminal link (0) on the ordinary path.
    sub r1,r0,#240
    cmp r1,#12
    addls r0,r1,#4
    movls r2,#2
    ldrbhi r2,[r4],#1
    tst r2,#128
    moveq r3,#0
    ldrbne r3,[r4],#1
    bic r2,r2,#128
    add r5,r4,r2
    ldr r1,=stock_end
    cmp r5,r1
    bhi stop
    add r1,r8,r2
    cmp r1,r9
    bhi stop
    mov r1,r6
    add r6,r6,r0
1:  cmp r4,r5
    ldrblo r2,[r4],#1
    strblo r2,[r8],#1
    blo 1b
2:  strb r3,[r1],#1
    cmp r1,r5
    blo 2b
    cmp r0,#0
    beq gathered
    cmp r6,r5
    blo stop
    b next_run
gathered:
    cmp r8,r9
    bne stop
    ldr r10,=heap_base
    mov r8,r10
    ldr r11,=image_size
    add r11,r8,r11
decode:
    cmp r7,r9
    beq ready
    bhi stop
    ldrb r0,[r7],#1
    cmp r0,#128
    blo literal
    cmp r7,r9
    bhs stop
    ldrb r1,[r7],#1
    cmp r0,#192
    bhs long_match
    and r2,r0,#7
    orr r1,r1,r2,lsl #8
    add r1,r1,#1
    sub r0,r0,#128
    lsr r0,r0,#3
    b match
long_match:
    cmp r7,r9
    bhs stop
    ldrb r2,[r7],#1
    orr r1,r1,r2,lsl #8
    sub r0,r0,#192
@ A match can overlap what we're writing, but it has to start in bytes we've already unpacked.
match:
    cmp r1,#0
    beq stop
    sub r1,r8,r1
    cmp r1,r10
    blo stop
    add r0,r0,#3
    b copy
literal:
    add r0,r0,#1
    mov r1,r7
    add r7,r7,r0
    cmp r7,r9
    bhi stop
copy:
    add r2,r8,r0
    cmp r2,r11
    bhi stop
3:  ldrb r3,[r1],#1
    strb r3,[r8],#1
    cmp r8,r2
    blo 3b
    b decode
ready:
    cmp r8,r11
    bne stop
    @ Check the complete reconstructed mod image before executing any of it.
    mov r0,r10
    mov r1,#0
5:  ldrb r2,[r0],#1
    eor r1,r2,r1,ror #27
    cmp r0,r11
    blo 5b
    ldr r2,=image_check
    cmp r1,r2
    bne stop
    ldr r0,=heap_chair
    ldr r1,chair_option
    str r1,[r0]
    ldr r0,=heap_data
    ldr r1,=rw_bytes
    add r1,r0,r1
    mov r2,#0
4:  cmp r8,r1
    strblo r2,[r8],#1
    blo 4b
    @ Publish the writable heap before creating the executable alias.
    svc 0x92    @ FlushEntireDataCache
    @ CTRPF's MapProcessMemoryEx calling convention. Both handles refer
    @ to this process. The alias is within branch range of the game.
    mvn r0,#13
    ldr r1,=payload_entry
    ldr r2,=0xffff8001
    ldr r3,=heap_base
    ldr r4,=mod_bytes
    mov r5,#0
    mov r6,r2
    svc 0xa0    @ MapProcessMemoryEx
    cmp r0,#0
    bne stop
    @ The mapped pages must cover the complete unpacked image and BSS.
    ldr r2,=payload_entry
    svc 0x02    @ QueryMemory
    cmp r0,#0
    bne stop
    and r4,r3,#3
    cmp r4,#3
    bne stop
    ldr r0,=payload_entry
    cmp r1,r0
    bne stop
    ldr r0,=mod_bytes
    cmp r2,r0
    blo stop
    @ Azahar's MapProcessMemoryEx already grants execute permission.
    @ Do not change permissions across the rest of the process there.
    tst r3,#4
    bne publish
    @ Luma applies this execution setting to the current process's MMU,
    @ while QueryMemory continues to describe the alias as RW.
    ldr r0,=0xffff8001
    mov r1,#1
    mov r2,#0
    mov r3,#0
    svc 0xb3
    cmp r0,#0
    bne stop
publish:
    @ Publish the unpacked image without passing alias addresses to
    @ range-based cache maintenance.
    svc 0x92    @ FlushEntireDataCache
    svc 0x94    @ InvalidateEntireInstructionCache
    bl payload_entry
    pop {r6,r7}
    msr cpsr_f,r6
    pop {r0-r12,lr}
    b native_startup
stop:
    @ Never enter the game with unrestored data or unmapped branches.
    svc 0x03    @ ExitProcess
    b stop
chair_option: .word 0x4f464300
.ltorg
.size bootstrap, .-bootstrap
