/* SPDX-License-Identifier: GPL-3.0-only */
ENTRY(wlan_station)
SECTIONS {
    .station 0 : { *(.text.station_entry) *(.text.station) . = ALIGN(4); }
    .unexpected : { *(.literal* .text* .rodata* .data* .bss* COMMON) }
    ASSERT(wlan_station == 0, "station entry must be first")
    ASSERT(SIZEOF(.unexpected) == 0, "station requires external code or data")
    ASSERT(SIZEOF(.station) <= 4096, "station exceeds its code budget")
}
