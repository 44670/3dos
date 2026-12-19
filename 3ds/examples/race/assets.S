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
.balign 32
.global emission_start,emission_end
emission_start: .incbin "build/emission.z"
emission_end:
.balign 32
.global glass_start,glass_end
glass_start: .incbin "build/glass.z"
glass_end:
.balign 32
.global spray_start,spray_end
spray_start: .incbin "build/spray.z"
spray_end:
.balign 32
.global crystal_start,crystal_end
crystal_start: .incbin "build/crystal.z"
crystal_end:
.section .note.GNU-stack,"",%progbits
