/* SPDX-License-Identifier: GPL-3.0-only */
OUTPUT_ARCH(arm)
ENTRY(_start)
MEMORY {
    BOOT (rwx) : ORIGIN = 0x200C0000, LENGTH = 128K
}
SECTIONS {
    /* Luma copies the complete mailbox before releasing either CPU. */
    .mail : { LONG(0) . = ORIGIN(BOOT) + 0x200; } >BOOT
    .entry : { KEEP(*(.start)) } >BOOT
    .vectors 0x200C1000 : { KEEP(*(.vectors)) } >BOOT
    .text : { *(.text .text.*) } >BOOT
    .rodata : { *(.rodata .rodata.*) } >BOOT
    .data : { *(.data .data.*) } >BOOT
    .bss (NOLOAD) : {
        . = ALIGN(8);
        __bss = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(8);
        __end = .;
    } >BOOT
    /* 0x200E0000..0x20100000 holds argv, fault, IRQ and FIRM stacks. */
    __stack = 0x20100000;
    ASSERT(__end <= 0x200E0000, "ARM11 monitor overlaps the argument block")
    ASSERT(__d3_debug_gate == 0x200C1020, "Debug call table moved")
    ASSERT(SIZEOF(.vectors) <= 4096, "Debug vectors exceed high alias")
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .eh_frame* .comment) }
}
