@ SPDX-License-Identifier: GPL-3.0-only
@ Opt-in CPU1 vector page. The high alias must load absolute FCRAM addresses.
.syntax unified
.cpu mpcore
.fpu vfpv2
.arm
.section .text.d3_preempt,"ax",%progbits
.balign 4096
.global __d3_preempt_vectors
__d3_preempt_vectors:
    .rept 6
    ldr pc,.Lbatch_fault_pointer
    .endr
    ldr pc,.Lbatch_irq_pointer
    ldr pc,.Lbatch_fault_pointer
.Lbatch_irq_pointer:   .word .Lpreempt
.Lbatch_fault_pointer: .word .Lbatch_fault

.equ GICC, 0x17e00100
.equ GICD, 0x17e01000
.equ TIMER, 0x17e00600
.equ PPI, 29
.equ CURRENT, 32
.equ DISPATCHER, 36
.equ LOAD, 40
.equ CONTROL, 44

.global __d3_mp_run_batch
.type __d3_mp_run_batch,%function
__d3_mp_run_batch:
    cpsid i
    push {r4-r11,r12,lr}
    vpush {d8-d15}
    vmrs r0,fpscr
    push {r0,r1}
    ldr r4,=__d3_preempt_plan
    str sp,[r4,#DISPATCHER]
    bl .Ldisarm
    @ PPI 29 and the private timer are banked. SGI 2 retains priority.
    ldr r0,=GICD
    mov r1,#0x80
    strb r1,[r0,#0x400+PPI]
    mov r1,#1<<PPI
    str r1,[r0,#0x100]

.Lnext:
    @ A null stack denotes a finished or unused slot. Scan at most eight.
    ldr r0,[r4,#CURRENT]
    mov r1,#8
.Lscan:
    add r0,r0,#1
    and r0,r0,#7
    ldr r2,[r4,r0,lsl #2]
    cmp r2,#0
    bne .Lresume
    subs r1,r1,#1
    bne .Lscan

    bl .Ldisable
    ldr sp,[r4,#DISPATCHER]
    pop {r0,r1}
    vmsr fpscr,r0
    vpop {d8-d15}
    pop {r4-r11,r12,pc}

.Lresume:
    str r0,[r4,#CURRENT]
    mov sp,r2
    ldr r0,=TIMER
    ldr r1,[r4,#LOAD]
    str r1,[r0]
    ldr r1,[r4,#CONTROL]
    str r1,[r0,#8]
    mcr p15,0,r0,c7,c10,4
    clrex
    pop {r0-r3}
    vmsr fpexc,r2
    vmsr fpscr,r1
    vpop {d0-d15}
    mov sp,r0
    pop {r0-r12,lr}
    rfeia sp!
.size __d3_mp_run_batch,.-__d3_mp_run_batch

.global __d3_mp_batch_run
.type __d3_mp_batch_run,%function
__d3_mp_batch_run:
    blx r2
    cpsid i
    bl .Ldisarm
    ldr r4,=__d3_preempt_plan
    ldr r0,[r4,#CURRENT]
    mov r1,#0
    str r1,[r4,r0,lsl #2]
    b .Lnext
.size __d3_mp_batch_run,.-__d3_mp_batch_run

.Lpreempt:
    @ Write IRQ return state directly to the interrupted SVC stack. All
    @ integer registers including LR are live at an arbitrary instruction.
    sub lr,lr,#4
    srsdb sp!,#0x13
    cps #0x13
    push {r0-r12,lr}
    ldr r0,=GICC
    ldr r1,[r0,#12]
    mov r2,r1,lsl #22
    mov r2,r2,lsr #22
    cmp r2,#PPI
    bne .Lcancel
    ldr r2,=TIMER
    mov r3,#0
    str r3,[r2,#8]
    mov r3,#1
    str r3,[r2,#12]
    mcr p15,0,r3,c7,c10,4
    str r1,[r0,#16]
    @ AAPCS only requires word alignment inside the interrupted function.
    mov r0,sp
    bic sp,r0,#7
    vpush {d0-d15}
    vmrs r1,fpscr
    vmrs r2,fpexc
    push {r0-r3}
    ldr r4,=__d3_preempt_plan
    ldr r0,[r4,#CURRENT]
    str sp,[r4,r0,lsl #2]
    b .Lnext

.Lcancel:
    cmp r2,#1020
    blo .Lstop
    @ A withdrawn IRQ has no EOI token and must not fail the batch.
    clrex
    pop {r0-r12,lr}
    rfeia sp!
.Lstop:
    str r1,[r0,#16]
.Lbatch_fault:
    @ All terminal paths run without trusting the task's stack.
    cpsid aif,#0x13
    bl .Ldisable
    b __d3_mp_abort

.Ldisable:
    ldr r0,=GICD
    mov r1,#1<<PPI
    str r1,[r0,#0x180]
.Ldisarm:
    @ The timer may have expired between callback return and CPSID.
    ldr r0,=TIMER
    mov r1,#0
    str r1,[r0,#8]
    mov r1,#1
    str r1,[r0,#12]
    mcr p15,0,r0,c7,c10,4
    ldr r0,=GICD
    mov r1,#1<<PPI
    str r1,[r0,#0x280]
    mcr p15,0,r0,c7,c10,4
    bx lr
    .ltorg
.section .note.GNU-stack,"",%progbits
