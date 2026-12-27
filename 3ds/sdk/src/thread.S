@ SPDX-License-Identifier: GPL-3.0-only
@ Cooperative core 0 switches occur at a normal AAPCS call boundary.
.syntax unified
.cpu mpcore
.fpu vfpv2
.arm
.section .text.__d3_thread_switch,"ax",%progbits
.balign 4
.global __d3_thread_switch
.type __d3_thread_switch,%function
__d3_thread_switch:
    push {r4-r11, r12, lr}
    vpush {d8-d15}
    vmrs r2, fpscr
    push {r2, r3}
    str sp, [r0]
    clrex
    mov sp, r1
    pop {r2, r3}
    vmsr fpscr, r2
    vpop {d8-d15}
    pop {r4-r11, r12, pc}
.size __d3_thread_switch,.-__d3_thread_switch

.section .text.__d3_thread_prepare,"ax",%progbits
.balign 4
.global __d3_thread_prepare
.type __d3_thread_prepare,%function
__d3_thread_prepare:
    @ Build the same frame on the caller's storage without changing SP.
    @ Inherit FPSCR, including the VFP11 RunFast mode selected by crt0.
    adr r3, .Lstart
    stmdb r0!, {r3}
    mov r3, #0
    .rept 7
    str r3, [r0, #-4]!
    .endr
    stmdb r0!, {r1, r2}
    vstmdb r0!, {d8-d15}
    vmrs r2, fpscr
    stmdb r0!, {r2, r3}
    bx lr
.Lstart:
    mov r0, r5
    blx r4
    b __d3_thread_finish
.size __d3_thread_prepare,.-__d3_thread_prepare
.section .note.GNU-stack,"",%progbits
