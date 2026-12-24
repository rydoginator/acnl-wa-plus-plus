.syntax unified
.arm
.text
.align 2
.global FurnitureAppendPocketRow
.type FurnitureAppendPocketRow,%function
@ Only bump the row count if we actually added Display.
FurnitureAppendPocketRow:
    push {r0-r3, r12, lr}
    mov r0, fp
    mov r1, r4
    mov r2, r6
    ldr r3, [sp, #352]  @ saved lock at native sp + 328
    bl OutdoorAppendRow
    add r4, r4, r0
    pop {r0-r3, r12, lr}
    add r6, r4, #1     @ displaced total-row count
    bx lr
.size FurnitureAppendPocketRow, .-FurnitureAppendPocketRow

.global FurniturePocketAction
.type FurniturePocketAction,%function
FurniturePocketAction:
    mov r1, r4
    mov r2, r5
    b OutdoorPocketAction
.size FurniturePocketAction, .-FurniturePocketAction
.global FurnitureContactStage
.type FurnitureContactStage,%function
FurnitureContactStage:
    mov r2, r8          @ contact table passed to native lookup
    mov r3, r6          @ requested layer
    b OutdoorContactStage
.size FurnitureContactStage, .-FurnitureContactStage

.global FurnitureMotionFloor
.type FurnitureMotionFloor,%function
FurnitureMotionFloor:
    mov r2, r6          @ AcFtr is live across the tile loop at 0x5773D0
    b OutdoorMotionFloor
.size FurnitureMotionFloor, .-FurnitureMotionFloor
.global FurnitureMotionGate
.type FurnitureMotionGate,%function
FurnitureMotionGate:
    mov r0, r6          @ live AcFtr
    mov r1, r7          @ translation from native validator
    ldr r2, [sp, #0x224]  @ original angle pointer saved by native validator
    b OutdoorMotionGate
.size FurnitureMotionGate, .-FurnitureMotionGate
.global FurnitureTurnGate
.type FurnitureTurnGate,%function
FurnitureTurnGate:
    mov r0, r8
    mov r1, r4
    b OutdoorTurnGate
.size FurnitureTurnGate, .-FurnitureTurnGate
.global FurnitureTurnSound
.type FurnitureTurnSound,%function
FurnitureTurnSound:
    mov r2, r5          @ native silent-turn flag
    b OutdoorTurnSound
.size FurnitureTurnSound, .-FurnitureTurnSound
.section .note.GNU-stack,"",%progbits

.arm
.text
.align 2
@ The two AcFtrAudio calls keep their actor in different saved registers.
@ Tail-call the original with its stack arguments intact for ordinary actors.
.global FurnitureSpeakerRequest
.type FurnitureSpeakerRequest, %function
FurnitureSpeakerRequest:
    push {r0-r3, ip, lr}
    mov r0, r7
    mov r1, #1
    b .LspeakerCheck
.global FurnitureSpeakerRelease
.type FurnitureSpeakerRelease, %function
FurnitureSpeakerRelease:
    push {r0-r3, ip, lr}
    mov r0, r4
    mov r1, #0
.LspeakerCheck:
    bl OutdoorSpeakerRequest
    str r0, [sp, #16]
    pop {r0-r3, ip, lr}
    cmp ip, #0
    bxeq lr
    bx ip

@ Preserve all seven arguments to the merchandise writer, including stack args.
.global FurnitureShopForeground
.type FurnitureShopForeground, %function
FurnitureShopForeground:
    push {r0-r3, ip, lr}
    mov r0, r6
    bl OutdoorShopWriter
    str r0, [sp, #16]
    pop {r0-r3, ip, lr}
    cmp ip, #0
    bxeq lr
    bx ip
.size FurnitureShopForeground, .-FurnitureShopForeground

.global FurnitureRemovalShop
.type FurnitureRemovalShop, %function
FurnitureRemovalShop:
    mov r2, r4
    b OutdoorRemovalShop
.size FurnitureRemovalShop, .-FurnitureRemovalShop

.global StereoPowerRoom
.type StereoPowerRoom, %function
StereoPowerRoom:
    mov r1, r4
    b OutdoorStereoRoom
.size StereoPowerRoom, .-StereoPowerRoom

.text
.arm
.align 2
.global BlockedRoomCaller
.type BlockedRoomCaller,%function
BlockedRoomCaller:
    mov r1, r0          @ stage globals loaded before displaced push
    mov r0, lr
    b OutdoorBlockedRoom
.size BlockedRoomCaller, .-BlockedRoomCaller

.text
.arm
.align 2
.global GyroidRoomCaller
.type GyroidRoomCaller,%function
GyroidRoomCaller:
    mov r0, lr
    mov r1, r4
    b OutdoorGyroidRoom
.size GyroidRoomCaller, .-GyroidRoomCaller

.text
.arm
.align 2
.global StereoActorItems
.type StereoActorItems, %function
StereoActorItems:
    mov r1, r4          @ live AcFtrAudio in each matched state method
    b OutdoorStereoActorItems
.size StereoActorItems, .-StereoActorItems

.section .text.FurnitureDesignRows,"ax",%progbits
.arm
.align 2
.global FurnitureDesignRows
.type FurnitureDesignRows,%function
FurnitureDesignRows:
    push {r4,lr}
    mov r2,fp
    mov r3,r7
    bl OutdoorDesignRows
    mov r5,r0
    pop {r4,pc}
.size FurnitureDesignRows, .-FurnitureDesignRows

.section .text.FurnitureWriteCell,"ax",%progbits
.arm
.align 2
.global FurnitureWriteCell
.type FurnitureWriteCell,%function
FurnitureWriteCell:
    @ Pass original layer, Field*, acre X and acre Z on the stack.
    push {r4,lr}
    sub sp,sp,#16
    ldr ip,[sp,#24]
    str ip,[sp]
    str r4,[sp,#4]
    str r5,[sp,#8]
    str r6,[sp,#12]
    bl OutdoorWriteCell
    add sp,sp,#16
    pop {r4,pc}
.size FurnitureWriteCell, .-FurnitureWriteCell

.section .text.FurnitureVisitMessage,"ax",%progbits
.arm
.align 2
.global FurnitureVisitMessage
.type FurnitureVisitMessage,%function
@ The same handler runs for stage changes. LR tells us who called it.
FurnitureVisitMessage:
    @ Check the sender too before passing the message along.
    ldr ip,=native_visit_resume
    cmp lr,ip
    bxne lr
    ldr ip,[sp,#4]
    cmp r0,ip
    bxne lr
    b OutdoorVisitMessage
.ltorg
.size FurnitureVisitMessage, .-FurnitureVisitMessage

.section .text.FlowerStick,"ax",%progbits
.arm
.align 2
.global FlowerStick
.type FlowerStick,%function
FlowerStick:
    @ Player input keeps the player in r6. Return the native vector or neutral.
    mov r0,r6
    b ReadFlowerStick
.size FlowerStick, .-FlowerStick
