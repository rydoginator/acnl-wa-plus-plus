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
