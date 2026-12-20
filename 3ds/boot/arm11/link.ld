/* SPDX-License-Identifier: GPL-3.0-only */
OUTPUT_ARCH(arm)
ENTRY(_start)
MEMORY {
    BOOT (rwx) : ORIGIN = 0x200C0000, LENGTH = 128K
}
SECTIONS {
    /* Keep the writable mailbox on a separate page from all code. */
    .mail : { LONG(0) . = ORIGIN(BOOT) + 0x1000; } >BOOT
    .vectors 0x200C1000 : { KEEP(*(.vectors)) } >BOOT
    .entry 0x200C1400 : { KEEP(*(.start)) } >BOOT
    .text : { *(.text .text.*) } >BOOT
    .rodata : {
        *(.rodata .rodata.*)
        . = ALIGN(4096);
        __firm_ro_end = .;
    } >BOOT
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
    ASSERT(SIZEOF(.vectors) <= 1024, "Debug vectors overlap the boot entry")
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .eh_frame* .comment) }
}
