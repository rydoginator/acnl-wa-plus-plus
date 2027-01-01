.syntax unified
.arm
.text
.global treeCreated
.type treeCreated,%function
treeCreated:
    @ HeapAllocator::CreateExpHeap after ExpHeap::create. r4 = allocator,
    @ r6 = size, r7 = SafeString, r8 = parent. Only CMP is displaced.
#ifdef OF_TRACE_TREE
    cmp r6,#0x1d800
    bne 1f
    ldr r1,[sp,#36]          @ saved caller LR (24 GPR + 8 VFP + 8 local)
    ldr r2,[r7,#4]
    add r3,r1,#0x84          @ ModuleOutdoor +38148 -> +381cc
    cmp r2,r3
    bne 1f
#else
    cmp r0,#0
    bne tree_resume
    ldr r1,[sp,#36]
#endif
    mov r2,r4
    mov r3,r8
    push {r6,r7,ip,lr}      @ arguments five and six, preserve alignment
    bl treeResourceHeap
    pop {r6,r7,ip,lr}
1:  cmp r0,#0
    b tree_resume            @ native STRNE stores the child and returns success

#ifdef OF_TRACE_TREE
@ Only the two embedded nodes of the identified manager are of interest.
@ Save volatile core registers. The observers use integer instructions only.
.macro observe event
    push {r0-r3,ip,lr}
    mov r0,r4
    mov r1,#\event
    mov r2,lr
    bl observeTree
    pop {r0-r3,ip,lr}
.endm
#endif
.global treeSubmit
.type treeSubmit,%function
treeSubmit:
    str r2,[r4,#0xcc]
#ifdef OF_TRACE_TREE
    observe 0
#else
    @ Last 16 submissions. r0, r3 and ip are dead before the following
    @ virtual call. Publish the address last. No pointer is retained for use.
    ldr ip,=treeReport
    ldr r0,[ip]
    add r3,r0,#1
    and r3,r3,#15
    str r3,[ip]
    add r0,r0,r0,lsl #1
    add ip,ip,r0,lsl #2
    str r2,[ip,#8]
    str lr,[ip,#12]
    str r4,[ip,#4]
#endif
    b submit_resume

#ifdef OF_TRACE_TREE
.global treeComplete
.type treeComplete,%function
treeComplete:
    @ The owner may reset the node as soon as STATE_DONE is published.
    observe 2
    strb r0,[r4,#0xe8]
    b complete_resume
#endif

.global treePrepare
.type treePrepare,%function
treePrepare:
#ifdef OF_TRACE_TREE
    observe 1
#endif
    cmp r0,#0
    bne 1f
    @ Copy the inline path and request history before the displaced load.
    add r3,r4,#0x4c
    add ip,r3,#128
2:  ldr r5,[ip,#-4]!
    push {r5}
    cmp ip,r3
    bhi 2b
    ldr r3,=treeReport
    add ip,r3,#256
3:  ldr r5,[ip,#-4]!
    push {r5}
    cmp ip,r3
    bhi 3b
1:  ldr r3,[r0]
    b prepare_resume
