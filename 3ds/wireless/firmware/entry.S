/* SPDX-License-Identifier: GPL-3.0-only */
/* The BMI entry and the send callback have fixed instruction aliases.
 * A jump preserves the caller's register window. */
.section .text.entry,"ax",@progbits
.balign 4
.global start
start:
    j boot
.balign 4
.global send_entry
send_entry:
    j transmit
