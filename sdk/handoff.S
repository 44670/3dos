@ SPDX-License-Identifier: GPL-3.0-only
@ Direct SD launch after the file has been verified, closed and unmounted.
@ The active SDK can finish in place because the target never overlaps it.
.section .text.d3_handoff,"ax",%progbits
.global __d3_handoff
.type __d3_handoff,%function
__d3_handoff:
    cpsid aif, #0x13
    ldr r0, =0x200e0000
    mov r1, #0
    ldr r2, =0x00455078
    mcr p15, 0, r1, c7, c10, 4
    mcr p15, 0, r2, c1, c0, 0
    mcr p15, 0, r1, c7, c5, 4
    mcr p15, 0, r1, c7, c7, 0
    mcr p15, 0, r1, c8, c7, 0
    mcr p15, 0, r1, c7, c10, 4
    mcr p15, 0, r1, c7, c5, 4
    ldr sp, =0x20100000
    ldr r12, [r0, #4]
    ldr r2, [r0, #8]

    @ Zero only the declared BSS, including an unaligned head or tail.
    ldr r1, [r0, #12]
    add r1, r1, r12
    ldr r3, [r0, #16]
    mov r5, #0
3:
    cmp r3, #0
    beq 6f
    tst r1, #3
    strbne r5, [r1], #1
    subne r3, r3, #1
    bne 3b
4:
    cmp r3, #4
    strhs r5, [r1], #4
    subhs r3, r3, #4
    bhs 4b
5:
    cmp r3, #0
    strbne r5, [r1], #1
    subne r3, r3, #1
    bne 5b
6:
    @ The SDK restored the chainloader's BGR8 displays before detaching.
    ldr r10, =0x18300000
    ldr r3, =0x18346500
    mcr p15, 0, r5, c7, c10, 4
    mcr p15, 0, r5, c7, c5, 0
    mcr p15, 0, r5, c7, c5, 6
    mcr p15, 0, r5, c7, c10, 4
    mcr p15, 0, r5, c7, c5, 4
    clrex
    vmsr fpscr, r5
    ldr r6, [r0]
    ldr r7, [r0, #28]
    add r8, r0, #32
    ldr r4, [r0, #24]
    ldr r5, [r0, #20]
    mov r0, r10
    mov r1, #0
    mov lr, #0
    bx r12
    .ltorg
.size __d3_handoff, .-__d3_handoff
