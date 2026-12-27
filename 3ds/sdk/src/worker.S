@ SPDX-License-Identifier: GPL-3.0-only
@ CPU1 uses a private vector page. An abort cannot borrow the core 0
@ exception stack, enter the USB monitor or run application cleanup.
.syntax unified
.cpu mpcore
.fpu vfpv2
.arm
.section .text.d3_worker,"ax",%progbits
.balign 4096
.global __d3_mp_vectors
__d3_mp_vectors:
    .rept 6
    ldr pc,.Lfault
    .endr
    ldr pc,.Lirq
    ldr pc,.Lfault
.Lfault: .word .Labort
.Lirq:   .word .Linterrupt

.global __d3_mp_entry
.type __d3_mp_entry,%function
__d3_mp_entry:
    mov r0,#0
    mcr p15,0,r0,c13,c0,0
    mcr p15,0,r0,c13,c0,1
    mcr p15,0,r0,c2,c0,2
    ldr r1,=__d3_mp_l1+2
    mcr p15,0,r1,c2,c0,0
    mov r1,#1
    mcr p15,0,r1,c3,c0,0
    mcr p15,0,r0,c8,c7,0
    mcr p15,0,r0,c7,c7,0
    mcr p15,0,r0,c7,c10,4
    mrc p15,0,r2,c1,c0,1
    orr r1,r2,#0x2f
    mcr p15,0,r1,c1,c0,1
    ldr r1,=0x00c5787d
    mcr p15,0,r1,c1,c0,0
    mov r1,#0xf00000
    mcr p15,0,r1,c1,c0,2
    mcr p15,0,r0,c7,c5,4
    mov r1,#0x40000000
    vmsr fpexc,r1
    mov r1,#0x03000000
    vmsr fpscr,r1
    ldr sp,=.Lstack_top
    push {r2-r6,lr}
    @ Save the dispatcher's registers at a fixed location above the
    @ callback stack. Cancellation can arrive inside any call frame.
    ldr r3,[r6,#40]
    ldr r0,[r6,#44]
    ldr r1,[r6,#48]
    cpsie i
    blx r3
    cpsid i
    mov r0,#1
    b .Lreturn
.Linterrupt:
    mov r0,#1
    mcr p15,0,r0,c3,c0,0
    mcr p15,0,r0,c7,c5,4
    ldr r0,=0x17e00100
    ldr r1,[r0,#12]
    cmp r1,#1020
    strlo r1,[r0,#16]
    b .Lfailed
.global __d3_mp_abort
__d3_mp_abort:
.Labort:
    mov r0,#1
    mcr p15,0,r0,c3,c0,0
    mcr p15,0,r0,c7,c5,4
.Lfailed:
    cpsid aif,#0x13
    mov r0,#0
.Lreturn:
    ldr sp,=.Lstack_top-24
    pop {r2-r6,lr}
    mov r1,#0
    mcr p15,0,r1,c7,c10,0
    mcr p15,0,r1,c7,c10,4
    ldr r3,=0x00054078
    mcr p15,0,r3,c1,c0,0
    mcr p15,0,r1,c7,c5,4
    mcr p15,0,r1,c7,c7,0
    mcr p15,0,r1,c8,c7,0
    mcr p15,0,r1,c7,c10,4
    mcr p15,0,r2,c1,c0,1
    mcr p15,0,r1,c7,c5,4
    clrex
    bx lr
    .ltorg
.size __d3_mp_entry,.-__d3_mp_entry

.section .bss.d3_private.worker,"aw",%nobits
.balign 16384
.global __d3_mp_l1
__d3_mp_l1:
    .space 16384
.global __d3_mp_l2
__d3_mp_l2:
    .space 1024
    .space 16384+24
.Lstack_top:
