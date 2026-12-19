@ SPDX-License-Identifier: GPL-3.0-only
@ SGI 1 brings CPU1 here from boot ROM. Idle and completion run entirely
@ inside FIRM, with no application stack, page table or cache in use.
.syntax unified
.cpu mpcore
.arm
.section .text.park,"ax",%progbits
.global park_cpu1
.type park_cpu1,%function
park_cpu1:
    cpsid aif,#0x13
    ldr r6,=0x200c0080
    ldr r0,[r6,#4]
    ldr r1,=0x1fffffdc
    str r0,[r1]
    ldr r4,=0x17e00100
    ldr r5,=0x17e01000
    mov r0,#0
    str r0,[r4]
    strb r0,[r5,#0x401]
    strb r0,[r5,#0x402]
    mov r1,#6
    str r1,[r5,#0x100]
    mov r1,#0xf0
    str r1,[r4,#4]
    str r0,[r4,#8]
    mov r1,#1
    str r1,[r4]
    mcr p15,0,r0,c7,c10,4
    ldr r1,=0x31574649
    str r1,[r6]
    mcr p15,0,r0,c7,c10,4
1:
    wfi
    ldr r1,[r4,#12]
    cmp r1,#1020
    bhs 1b
    str r1,[r4,#16]
    mcr p15,0,r0,c7,c10,4
    and r1,r1,#255
    cmp r1,#1
    bne 1b
    ldr r3,[r6,#32]
    cmp r3,#0
    beq 1b
    mcr p15,0,r0,c7,c5,0
    mcr p15,0,r0,c7,c10,4
    mcr p15,0,r0,c7,c5,4
    blx r3
    @ Only FIRM can release the image. A new upload may follow immediately.
    str r0,[r6,#36]
    mov r0,#0
    mcr p15,0,r0,c7,c10,4
    str r0,[r6,#32]
    mcr p15,0,r0,c7,c10,4
    b 1b
    .ltorg
.size park_cpu1,.-park_cpu1
