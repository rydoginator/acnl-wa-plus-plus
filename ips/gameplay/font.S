.syntax unified
.arch armv6k
.arm
.text
.global fontHeapReturn
.type fontHeapReturn,%function
fontHeapReturn:
    @ GetFontHeapSize has saved r4 and the Thumb caller's LR. r0 already
    @ contains the native or plugin-selected size. Replay its epilogue.
    bl sizeMessageFontHeap
    pop {r4,pc}
.size fontHeapReturn,.-fontHeapReturn

@ Both SystemTask callers save LR in their prologue. The new BL leaves
@ their CMP flags intact and puts the optional HUD instruction in LR.
@ Always replay the original BLNE before checking the message font.
.global drawBeforeHud
.type drawBeforeHud,%function
drawBeforeHud:
    push {r4,lr}
    blne nativeTopDraw
    ldr ip,=fontManager
    ldr ip,[ip]
    cmp ip,#0
    beq 1f
    ldrb r4,[ip,#0x1a1]    @ GetFont(0): FontData at +0x10, state at +0x191
    cmp r4,#3
    bne 1f
    @ Load can finish even if SetResource failed. Check ResFont::resource.
    ldr ip,[ip,#0x18c]     @ FontData + 0x178 + 4
    cmp ip,#0
    popne {r4,pc}
1:
    @ Skip only the optional hook slot. Native drawing and cleanup continue.
    pop {r4,lr}
    add pc,lr,#4
.size drawBeforeHud,.-drawBeforeHud
.ltorg

#ifdef OF_USA_FONT_REPORT
.global reportFontLoad
.type reportFontLoad,%function
reportFontLoad:
    @ FontData::Load passes FontData in r4 and the font buffer in r1.
    cmp r1,#0
    bne native_set_font
    ldr r2,[r4,#0xe8]       @ FontData + 0x14 + 0xd4
    ldr r3,[r4,#0xe0]       @ FontData + 0x14 + 0xcc
    ldr ip,[r4,#0x194]      @ FontData::m_pHeap
    cmp ip,#0
    ldrne ip,[ip,#0x20]
    b native_set_font
.size reportFontLoad,.-reportFontLoad
#endif
