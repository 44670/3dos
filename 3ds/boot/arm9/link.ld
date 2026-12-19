/* SPDX-License-Identifier: GPL-3.0-only */
OUTPUT_ARCH(arm)
ENTRY(_start)
MEMORY {
    RAM (rwx) : ORIGIN = 0x08008000, LENGTH = 0xF8000
}
SECTIONS {
    .text : { KEEP(*(.start)) *(.text .text.*) } >RAM
    .rodata : { *(.rodata .rodata.*) } >RAM
    .data : { *(.data .data.*) } >RAM
    .bss (NOLOAD) : {
        . = ALIGN(8);
        __bss = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(8);
        __end = .;
    } >RAM
    __stack = ORIGIN(RAM) + LENGTH(RAM);
    ASSERT(__end <= __stack - 0x8000, "ARM9 stack collision")
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .eh_frame* .comment) }
}
