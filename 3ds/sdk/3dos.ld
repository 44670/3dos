/* SPDX-License-Identifier: GPL-3.0-only */
OUTPUT_ARCH(arm)
ENTRY(_start)

/* Two separate link addresses, with no runtime fixups. */
__menu = DEFINED(D3_MENU) ? D3_MENU : 0;
__d3_small_pages = DEFINED(D3_SMALL_PAGES) ? D3_SMALL_PAGES : 0;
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
    .rodata : {
        *(.rodata .rodata.*)
        __d3_rom_end = .;
        . = ALIGN(4);
        __d3_data_load = .;
    } > FCRAM :code
    /* Keep application mappings in whole sections by default. The menu
       and applications opting into small pages can use a tighter boundary.
       Initializers stay next to the constants in the file in both modes. */
    __d3_ro_end = __d3_small_pages ? ALIGN(__d3_data_load, 4096)
                                   : ALIGN(__d3_data_load, __menu ? 4096 : 1M);
    .data __d3_ro_end : AT(__d3_data_load) {
        *(.data .data.*)
        . = ALIGN(4);
        __d3_data_end = .;
    } > FCRAM :data
    /* The USB transfer helper appends an RW segment in the next file
       sector. Its RAM address follows the linked data, not the file. */
    __d3_payload_offset = ALIGN(__d3_data_load - ORIGIN(FCRAM), 512) + ALIGN(SIZEOF(.data), 512);
    .noinit.payload ALIGN(__d3_data_end, 512) (NOLOAD) : {
        __d3_payload = .;
        . += DEFINED(D3_PAYLOAD_BYTES) ? D3_PAYLOAD_BYTES : 0;
        __d3_payload_end = .;
    } > FCRAM :data
    /* The loader clears this one section. No second zero pass in crt0. */
    .bss ALIGN(__d3_payload_end, 16384) (NOLOAD) : ALIGN(16384) {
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
    ASSERT(__d3_small_pages == 0 || __d3_small_pages == 1, "D3_SMALL_PAGES must be 0 or 1")
    ASSERT(_start == ORIGIN(FCRAM), "The entry must be the first ARM instruction")
    ASSERT(__d3_static_end <= __d3_stack - 64K, "Reserve at least 64 KiB for the main stack")
    /DISCARD/ : { *(.ARM.exidx* .ARM.extab* .eh_frame* .comment) }
}
