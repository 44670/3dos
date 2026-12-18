@ SPDX-License-Identifier: GPL-3.0-only
@ A debug client with no 3DOS SDK, runtime, USB code or foreground polls.
@ The loader enters in ARM SVC mode with IRQs masked and the BSS zeroed.
.syntax unified
.cpu mpcore
.arm
.section .text.start, "ax"
.global _start
.type _start,%function
_start:
    b start
    .space 28
    .ascii "D3DB"
    .word 2
start:
    cmp r4, #0
    beq spin
    cps #0x12
    ldr sp, =0x200f0000
    cps #0x13
    ldr sp, =0x27ef9800
    ldr r1, =config
    str r2, [r1, #4]             @ Verified image length
    str r5, [r1, #8]             @ CRC from the loader

    @ Identity-map the FIRM and app slots as normal noncached memory.
    @ MMIO and VRAM use their own memory attributes.
    ldr r0, =table
    ldr r2, =0x20011402
    add r3, r0, #0x800
1:  str r2, [r3], #4
    add r2, r2, #0x100000
    cmp r2, #0x28000000
    blo 1b
    ldr r2, =0x18011412
    add r3, r0, #0x600
    ldr ip, =0x18600000
2:  str r2, [r3], #4
    add r2, r2, #0x100000
    cmp r2, ip
    blo 2b
    ldr r2, =0x10110416
    add r3, r0, #0x400
    ldr ip, =0x10500000
3:  str r2, [r3, #4]!
    add r2, r2, #0x100000
    cmp r2, ip
    blo 3b
    ldr r2, =0x17e10416
    str r2, [r0, #0x5f8]
    add r3, r0, #0x4000
    orr r2, r3, #1
    str r2, [r3, #-4]
    ldr r2, =0x200c1652          @ Read-only high alias of the FIRM vectors
    str r2, [r3, #0x3c0]
    mov r2, #0
    mcr p15, 0, r2, c7, c10, 4
    mcr p15, 0, r2, c2, c0, 2
    mcr p15, 0, r0, c2, c0, 0
    mov r3, #1
    mcr p15, 0, r3, c3, c0, 0
    mcr p15, 0, r2, c8, c7, 0
    mrc p15, 0, r0, c1, c0, 0
    orr r0, r0, #0x800000
    orr r0, r0, #0x2000
    orr r0, r0, #1
    mcr p15, 0, r0, c1, c0, 0
    mcr p15, 0, r2, c7, c5, 4
    mov r0, #1                   @ INIT, r1 = &config, r2 = no SD cleanup
    blx r4
.global spin
spin:
    b spin
    .ltorg
.size _start, .-_start

.section .data, "aw"
config:
    .word _start, 0, 0, table, end_private, sd_busy
.section .bss, "aw", %nobits
.balign 16384
table:
    .space 16384 + 1024
sd_busy:
    .space 4
end_private:
