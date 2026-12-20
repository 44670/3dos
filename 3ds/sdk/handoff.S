@ SPDX-License-Identifier: GPL-3.0-only
@ Direct SD launch after the file has been verified, closed and unmounted.
@ The active SDK can finish in place because the target never overlaps it.
.section .text.d3_handoff,"ax",%progbits
.global __d3_handoff
.type __d3_handoff,%function
__d3_handoff:
    cpsid aif, #0x13
    mov r4, r0
    mov r9, r1              @ Validated segment array on the outgoing stack.
    mov r10, r2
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
    @ Publish D3AR only after the MMU is off. Its page stays read-only
    @ throughout normal execution, including failed launches.
    mov r1, r0
    mov r2, #4096
1:  ldmia r4!, {r5-r8}
    stmia r1!, {r5-r8}
    subs r2, r2, #16
    bne 1b
    mcr p15, 0, r2, c7, c10, 4
    ldr sp, =0x20100000
    ldr r12, [r0, #4]
    ldr r2, [r0, #8]

    @ Zero each exact memory tail. Leave alignment gaps and .noinit alone.
    mov r5, #0
.Lsegment:
    ldr r6, [r9, #16]
    ldr r1, [r9, #4]
    ldr r3, [r9, #8]
    ldr r4, [r9, #12]
    add r9, r9, #20
    cmp r6, #6              @ Only plain RW has a zero-filled tail.
    bne 6f
    add r1, r1, r3
    sub r3, r4, r3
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
    subs r10, r10, #1
    bne .Lsegment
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
