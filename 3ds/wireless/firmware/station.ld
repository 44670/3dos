/* SPDX-License-Identifier: GPL-3.0-only */
ENTRY(start)
/* AR6014, BMI version 0x2300006f. The chip exposes service installers
 * in instruction ROM. The image contains only calls to these entry points. */
install_8e35a0 = 0x8e35a0;
install_8e3ae8 = 0x8e3ae8;
install_8ebfd0 = 0x8ebfd0;
install_8f09f0 = 0x8f09f0;
install_8edc34 = 0x8edc34;
install_8ecccc = 0x8ecccc;
install_8eb9bc = 0x8eb9bc;
install_8eb0ac = 0x8eb0ac;
install_8ece3c = 0x8ece3c;
install_909a24 = 0x909a24;
install_8ee1b4 = 0x8ee1b4;
install_8ed130 = 0x8ed130;
install_8ee518 = 0x8ee518;
install_8eec38 = 0x8eec38;
rom_attach = 0x8e3c34;
rom_mac_attach = 0x8f0bdc;
SECTIONS {
    .image 0x927000 : {
        KEEP(*(.text.entry))
        *(.text .text.*)
        . = ALIGN(4);
    }
    .unexpected : { *(.literal* .rodata* .data* .bss* COMMON) }
    ASSERT(start == 0x927000 && send_entry == start + 4, "unexpected entry points")
    ASSERT(SIZEOF(.unexpected) == 0, "use immediate constants and reserved RAM only")
    ASSERT(SIZEOF(.image) <= 0x2d00, "firmware overlaps mailbox")
}
