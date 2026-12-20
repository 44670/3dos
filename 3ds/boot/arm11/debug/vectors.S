@ SPDX-License-Identifier: GPL-3.0-only
@ High aliases load the absolute address of each handler. The second
@ branch in the call table preserves the caller PC for cooperative polls.
.syntax unified
.cpu mpcore
.fpu vfpv2
.arm
.section .vectors,"ax",%progbits
    b .Lhalt
    ldr pc, =.Lundef
    b .Lhalt
    ldr pc, =.Lprefetch
    ldr pc, =.Ldata
    b .Lhalt
    ldr pc, =.Lirq
    b .Lhalt
.global __d3_debug_gate
__d3_debug_gate:
    b .Ldispatch
    b __d3_save_and_poll
    .ascii "D3V4"
    .word __firm_ro_end
    .word __end
    .ltorg

.macro domain_zero reg
    mov \reg, #1
    mcr p15, 0, \reg, c3, c0, 0
    mcr p15, 0, \reg, c7, c5, 4
.endm

.Lhalt:
    cpsid aif
    domain_zero r0
    b .

@ The FIRM upload loop and foreground monitor never run concurrently.
@ Reuse its 64 KiB stack, leaving the caller's live stack untouched.
.Ldispatch:
    mov r12, sp
    ldr sp, =__stack
    push {r12, lr}
    bl __d3_dispatch
    pop {r12, lr}
    mov sp, r12
    bx lr

.global __d3_save_and_poll
.type __d3_save_and_poll,%function
__d3_save_and_poll:
    @ Borrow two words just long enough to save all original registers.
    push {r0, r1}
    mrs r1, cpsr
    cpsid i
    mov r0, sp
    ldr sp, =__stack
    push {r0-r12, lr}
    mov r3, r1
    ldmia r0, {r1, r2}
    stmia sp, {r1, r2}
    add r1, r0, #8
    mov r0, r3
    mov r2, lr
    mov r3, #0
    push {r0-r3}
    mov r0, sp
    bl __d3_service
    pop {r0-r3}
    mov sp, r1
    mov lr, r2
    msr cpsr_c, r0
    bx lr
.size __d3_save_and_poll, .-__d3_save_and_poll

.Lirq:
    sub lr, lr, #4
    stmdb sp!, {r0-r12, lr}
    domain_zero r0
    mrs r0, spsr
    cps #0x13
    mov r1, sp
    mov r2, lr
    cps #0x12
    mov r3, #0
    push {r0-r3}
    mov r0, sp
    vmrs r4, fpscr
    push {r4,r5}
    vpush {d0-d15}
    bl __d3_irq
    vpop {d0-d15}
    pop {r4,r5}
    vmsr fpscr, r4
    add sp, sp, #16
    ldmia sp!, {r0-r12, pc}^

.macro fault name, reason, delta
\name:
    cpsid aif
    @ The exception SP is banked. Revoke access before using any stack.
    domain_zero sp
    ldr sp, =0x200e8000
    sub lr, lr, #\delta
    stmdb sp!, {r0-r12, lr}
    mrs r0, spsr
    cps #0x13
    mov r1, sp
    mov r2, lr
    mov r3, #\reason
    @ The saved frame starts 56 bytes below the exception stack top.
    ldr sp, =0x200e7fc8
    push {r0-r3}
    mov r0, sp
    b __d3_fault
.endm

fault .Lundef, 1, 4
fault .Lprefetch, 2, 4
fault .Ldata, 3, 8
