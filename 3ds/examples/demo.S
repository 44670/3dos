@ SPDX-License-Identifier: GPL-3.0-only
.syntax unified
.cpu mpcore
.arm
.section .text.start, "ax"
.global _start
.type _start,%function
_start:
    @ Draw an animated scan line over a color ramp on the lower display.
    @ Keep the loader's diagnostic text on the upper display.
    ldr sp, =0x27fffff8
    cmp r3, #0
    beq idle
    @ A nonzero initial position indicates a broken BSS handoff.
    ldr r4, =position
    ldr r4, [r4]
    cmp r4, #0
    bne idle
    mov r11, r3
    mov r10, r1
frame:
    mov r3, r11
    mov r5, #0
column:
    mov r6, #0
    sub r9, r5, r4
pixel:
    @ SD is green. USB is blue.
    add r7, r6, r5
    lsr r7, r7, #1
    mov r8, #20
    cmp r9, #6
    movlo r7, #255
    movlo r8, #255
    cmp r10, #0
    strbeq r8, [r3], #1
    strbne r7, [r3], #1
    strbeq r7, [r3], #1
    strbne r8, [r3], #1
    strb r8, [r3], #1
    add r6, r6, #1
    cmp r6, #240
    blo pixel
    add r5, r5, #1
    cmp r5, #320
    blo column
    add r4, r4, #3
    cmp r4, #320
    movhs r4, #0
    b frame
idle:
    wfi
    b idle
.size _start,.-_start

.section .bss, "aw", %nobits
.balign 64
position:
    .space 4
