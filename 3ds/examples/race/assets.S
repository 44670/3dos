@ SPDX-License-Identifier: GPL-3.0-only
.section .rodata,"a",%progbits
.balign 32
.global shader_start,shader_end
shader_start: .incbin "build/wake.shbin"
shader_end:
.balign 32
.global sky_start,sky_end
sky_start: .incbin "build/sky.z"
sky_end:
.balign 32
.global world_start,world_end
world_start: .incbin "build/world.z"
world_end:
.section .note.GNU-stack,"",%progbits
