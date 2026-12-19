@ SPDX-License-Identifier: GPL-3.0-only
.syntax unified
.arm
.cpu arm946e-s
.section .start,"ax",%progbits
.global _start
.type _start,%function
_start:
    msr cpsr_c, #0xd3
    @ Keep the boot-provided ITCM contents. No data cache or MPU.
    ldr r3, =0x42078
    mcr p15, 0, r3, c1, c0, 0
    mov r3, #0
    mcr p15, 0, r3, c7, c5, 0
    mcr p15, 0, r3, c7, c6, 0
    mcr p15, 0, r3, c7, c10, 4
    mcr p15, 0, r3, c7, c5, 4
    ldr sp, =__stack
    ldr r4, =__bss
    ldr r5, =__end
1:  cmp r4, r5
    strlo r3, [r4], #4
    blo 1b
    b boot9
.size _start, .-_start
