@ SPDX-License-Identifier: GPL-3.0-only
.syntax unified
.cpu mpcore
.fpu vfpv2
.arm
.section .entry,"ax",%progbits
.global _start
.type _start,%function
_start:
    b .Lboot
    .rept 5
        b .Ltrap
    .endr
    ldr pc, =.Lservice_irq
    b .Ltrap
#ifdef D3_DEBUG
    .ascii "D3DB"
    .word 2
#endif
.Lboot:
    cpsid aif, #0x13
    mrc p15, 0, r12, c0, c0, 5
    tst r12, #3
    bne .Lpark
    @ A USB reload can inherit an unhandled VFP11 exception. Clear EX
    @ before any FP operation, then select RunFast (DN, FZ, nearest).
    mov r12, #0x40000000
    vmsr fpexc, r12
    mov r12, #0x03000000
    vmsr fpscr, r12
    cps #0x12
    ldr sp, =0x200f0000
    cps #0x13
    ldr sp, =__d3_stack
    mov r0, r4              @ Debug call table, zero outside a debug launch.
    mov r3, r5              @ CRC of the loaded bytes.
    @ Only a menu handoff has a live argument block. Pass the validated
    @ count to the runtime before main can edit its argument strings.
    mov r4, #0
    adr r5, .Lempty
    ldr r12, =0x52413344
    cmp r6, r12
    bne 2f
    ldr r12, =0x200e0020
    cmp r8, r12
    bne 2f
    cmp r7, #32
    movls r4, r7
    movls r5, r8
2:
    push {r4, r5}
    bl __d3_init
    pop {r0, r1}
    bl main
    bl __d3_exit
.Lpark:
    wfi
    b .Lpark

.Ltrap:
    cpsid aif
    mov r0, #1
    mcr p15, 0, r0, c3, c0, 0
    mcr p15, 0, r0, c7, c5, 4
    ldr sp, =0x200e8000
    ldr r0, =__d3_panel_fault
    blx r0
    ldr r1, =0x10103002
    mov r0, #1
    strh r0, [r1]
    ldr r1, =0x10202204
    ldr r0, =0x010000cc
    str r0, [r1]
    str r0, [r1, #0x800]
    mcr p15, 0, r0, c7, c10, 4
    b .Lpark
.Lempty:
    .word 0
    .ltorg
.size _start, .-_start

@ Standalone applications share PPI 30 across background services.
@ A live USB session has its own vectors and shares its timer with the LCD.
.Lservice_irq:
    push {r0-r3, r12, lr}
    mov r0, #1
    mcr p15, 0, r0, c3, c0, 0
    mcr p15, 0, r0, c7, c5, 4
    vmrs r0, fpscr
    push {r0, r1}
    vpush {d0-d7}
    bl __d3_service_irq
    vpop {d0-d7}
    pop {r0, r1}
    vmsr fpscr, r0
    pop {r0-r3, r12, lr}
    subs pc, lr, #4

@ A weak reference keeps the stdio adapter out of games that never use it.
.weak __d3_stdio_flush
.global __d3_flush_output
.type __d3_flush_output,%function
__d3_flush_output:
    ldr ip, =__d3_stdio_flush
    cmp ip, #0
    bxne ip
    mov r0, #0
    bx lr
    .ltorg
.size __d3_flush_output, .-__d3_flush_output

#include "handoff.S"
.section .note.GNU-stack,"",%progbits
