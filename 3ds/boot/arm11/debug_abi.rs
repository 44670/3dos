// SPDX-License-Identifier: GPL-3.0-only
//! Fixed ARM entry points supplied by the debug FIRM in a live USB session.
pub const VECTORS: usize = 0x200c_1000;
pub const GATE: u32 = VECTORS as u32 + 0x20;
// The two ARM branches are followed by the monitor's I2C capability.
// Only a live debug session runs the FIRM under application page tables.
pub const INIT_GUARDED: u32 = 10;
#[allow(dead_code)]
pub fn guarded_monitor() -> bool {
    crate::hw::read32(GATE as usize + 8) == u32::from_le_bytes(*b"D3D1")
}
// Mailbox word 20 advertises the call gate only while an SD menu may
// acquire the cartridge. A USB upload or an older FIRM leaves it zero.
pub const MENU_GATE: usize = 0x200c_0050;
// INIT takes &Init and an optional in-image SDK function to detach idle
// open streams on USB reset. Older clients pass zero for the function.
pub const INIT: u32 = 1;
pub type DetachSd = extern "C" fn();
pub const LOG: u32 = 2;
pub const READ_LINE: u32 = 3;
pub const FOREGROUND: u32 = 4;
// A nonzero first argument requests local I/O only, with no monitor handoff.
pub const CAN_SWITCH: u32 = 5;
pub const SHUTDOWN: u32 = 6;
pub const FAULT: u32 = 7;
pub const ENTER_USB: u32 = 8;

#[repr(C)]
#[derive(Clone, Copy)]
pub struct Init {
    pub base: usize,
    pub size: u32,
    pub crc: u32,
    pub private_start: usize,
    pub private_end: usize,
    pub sd_busy: *const core::sync::atomic::AtomicBool,
}

// New 3DS barrier. Only the owner of PPI 30 may drive the expander.
pub const BARRIER: u32 = 9;
pub const BARRIER_STOP: usize = 0;
pub const BARRIER_START: usize = 1;
pub const BARRIER_STATUS: usize = 2;
pub const BARRIER_SET_POSITION: usize = 3;
