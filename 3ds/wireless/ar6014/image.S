/* SPDX-License-Identifier: GPL-3.0-only */
.section .rodata.wifi,"a",%progbits
.balign 4
.global wifi_image, wifi_end
wifi_image:
    .incbin WIFI_IMAGE
wifi_end:
.section .note.GNU-stack,"",%progbits
