@ SPDX-License-Identifier: GPL-3.0-only
.syntax unified
.cpu mpcore
.fpu vfpv2
.arm
.section .start,"ax",%progbits
.global _start
.type _start,%function
_start:
    cpsid aif, #0x13
    @ Only the boot CPU may touch the shared stack and clear BSS.
    mrc p15, 0, r0, c0, c0, 5
    tst r0, #3
    beq 2f
3:  wfi
    b 3b
2:
    @ Luma hands over with the MMU and caches off. Keep data uncached
    @ across card I/O, the FCRAM mailbox and direct executable loads.
    mov r0, #0
    mcr p15, 0, r0, c7, c7, 0
    mcr p15, 0, r0, c7, c10, 4
    ldr r1, =0x00455078
    mcr p15, 0, r1, c1, c0, 0
    mov r1, #0xf00000
    mcr p15, 0, r1, c1, c0, 2
    mcr p15, 0, r0, c7, c5, 4
    mov r1, #0x40000000
    vmsr fpexc, r1
    vmsr fpscr, r0
    clrex
    ldr sp, =__stack
    ldr r1, =__bss
    ldr r2, =__end
1:  cmp r1, r2
    strlo r0, [r1], #4
    blo 1b
    b boot11
.size _start, .-_start

.global enter_image
.type enter_image,%function
enter_image:
    @ r0 = top, r1 = source, r2 = loaded bytes, r3 = bottom
    @ The validated BSS has already been cleared. Publish writes before
    @ fetching the first application instruction.
    mov r4, #0
    mcr p15, 0, r4, c7, c10, 4
    mcr p15, 0, r4, c7, c5, 0
    mcr p15, 0, r4, c7, c5, 6
    mcr p15, 0, r4, c7, c10, 4
    mcr p15, 0, r4, c7, c5, 4
    ldmia sp, {r4, r5, r12} @ Debug gate, CRC and checked entry address.
    mov r6, #0            @ No argv block on a cold or USB launch.
    mov r7, #0
    mov r8, #0
    ldr sp, =__stack
    mov lr, #0
    bx r12
.size enter_image, .-enter_image

.global return_to_usb
.type return_to_usb,%function
return_to_usb:
    @ Preserve r0 (cold connection or configured link) across teardown.
    cpsid aif, #0x13
    mov r2, r0
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4
    ldr r1, =0x00455078
    mcr p15, 0, r1, c1, c0, 0
    mcr p15, 0, r0, c7, c5, 4
    mcr p15, 0, r0, c7, c7, 0
    mcr p15, 0, r0, c8, c7, 0
    mcr p15, 0, r0, c7, c10, 4
    mcr p15, 0, r0, c7, c5, 4
    clrex
    ldr sp, =__stack
    mov r0, r2
    b boot11_resume
.size return_to_usb, .-return_to_usb
