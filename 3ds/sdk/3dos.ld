/* SPDX-License-Identifier: GPL-3.0-only */
OUTPUT_ARCH(arm)
ENTRY(_start)

/* Two separate link addresses, with no runtime fixups. */
__menu = DEFINED(D3_MENU) ? D3_MENU : 0;
MEMORY {
    FCRAM (rwx) : ORIGIN = __menu ? 0x20000000 : 0x20100000, LENGTH = __menu ? 768K : 127M
}
PHDRS {
    code PT_LOAD FLAGS(5);
    data PT_LOAD FLAGS(6);
}

SECTIONS {
    .text : {
        KEEP(*(.entry))
        *(.text .text.*)
    } > FCRAM :code
    .rodata : { *(.rodata .rodata.*) } > FCRAM :code
    .data : { *(.data .data.*) } > FCRAM :data
    /* An optional tail in the uploaded payload. The host may append up
       to this many bytes without moving the application's BSS. */
    .payload (NOLOAD) : ALIGN(512) {
        __d3_payload = .;
        . += DEFINED(D3_PAYLOAD_BYTES) ? D3_PAYLOAD_BYTES : 0;
        __d3_payload_end = .;
    } > FCRAM :data
    /* The loader clears this one section. No second zero pass in crt0. */
    .bss (NOLOAD) : ALIGN(16384) {
        __d3_l1 = .;
        . += 16384;
        __d3_vectors_l2 = .;
        . += 1024;
        *(.bss.d3_private .bss.d3_private.*)
        __d3_private_end = .;
        *(.bss .bss.* COMMON)
        . = ALIGN(8);
    } > FCRAM :data
    .noinit (NOLOAD) : { *(.noinit .noinit.*) } > FCRAM :data
    __d3_image_start = ORIGIN(FCRAM);
    __d3_static_end = ALIGN(512);
    /* Only one SDK is live. Its two native RGB565 pages share the top of
       common FCRAM, outside either image's BSS and descending stack. */
    __d3_framebuffers = 0x28000000 - 2 * (320 + 800) * 240 * 2;
    __d3_stack = __menu ? ORIGIN(FCRAM) + LENGTH(FCRAM) : __d3_framebuffers;
    ASSERT(__menu == 0 || __menu == 1, "D3_MENU must be 0 or 1")
    ASSERT(_start == ORIGIN(FCRAM), "The entry must be the first ARM instruction")
    ASSERT(__d3_static_end <= __d3_stack - 64K, "Reserve at least 64 KiB for the main stack")
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .eh_frame* .comment) }
}
