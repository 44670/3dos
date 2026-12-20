// SPDX-License-Identifier: GPL-3.0-only
//! A single outstanding request in the FCRAM boot section. The FIRM image
//! initializes this block, so neither processor can erase the other's reply.
use core::ptr::{read_volatile, write_volatile};

const BASE: usize = 0x200c_0000;
pub const STATE: usize = 0;
pub const TOP_A: usize = 1;
pub const TOP_B: usize = 2;
pub const SD_CONFIG: usize = 3;
pub const CARD_STATUS: usize = 4;
pub const GAME_CODE: usize = 5;
pub const COMMANDS: usize = 6; // three pairs of command words
pub const BOTTOM_A: usize = 12;
pub const BOTTOM_B: usize = 13;
// ARM11 only. MCU initialization and any deferred POWER request survive handoff.
#[allow(dead_code)]
pub const POWER_STATE: usize = 21;
// Optional exclusive AXI WRAM limit. Zero leaves the SDK limit in effect.
#[allow(dead_code)]
pub const AXI_LIMIT: usize = 25;

pub const READY: u32 = 1;
pub const POWER: u32 = 2;
pub const POWERED: u32 = 3;
pub const PREPARE: u32 = 4;
pub const PREPARED: u32 = 5;
pub const PARK: u32 = 6;
pub const PARKED: u32 = 7;
pub const POWER_ERROR: u32 = 8;
pub const TABLE_ERROR: u32 = 9;
pub const PARK_MENU: u32 = 10;

#[inline]
pub fn read(word: usize) -> u32 {
    unsafe { read_volatile((BASE as *const u32).add(word)) }
}

#[inline]
pub fn write(word: usize, value: u32) {
    unsafe { write_volatile((BASE as *mut u32).add(word), value) }
}

pub fn signal(state: u32) {
    // ARM946E-S drain write buffer / ARM11 data synchronization barrier.
    unsafe { core::arch::asm!("mcr p15, 0, {r}, c7, c10, 4", r = in(reg) 0u32, options(nostack)) };
    write(STATE, state);
}
