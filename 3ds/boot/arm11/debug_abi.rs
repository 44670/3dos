// SPDX-License-Identifier: GPL-3.0-only
//! Fixed ARM entry points supplied by the debug FIRM in a live USB session.
pub const VECTORS: usize = 0x200c_1000;
pub const GATE: u32 = VECTORS as u32 + 0x20;
// The two branches precede the v4 monitor signature and data bounds.
#[allow(dead_code)]
pub fn monitor_data() -> core::ops::Range<usize> {
    let gate = GATE as usize;
    let start = crate::hw::read32(gate + 12) as usize;
    let end = crate::hw::read32(gate + 16) as usize;
    assert!(
        crate::hw::read32(gate + 8) == u32::from_le_bytes(*b"D3V4")
            && start & 4095 == 0
            && start > VECTORS
            && start <= end
            && end <= 0x200e_0000
    );
    start..end
}

// Mailbox word 20 advertises the call gate only while an SD menu may
// acquire the cartridge. A USB upload leaves it zero.
pub const MENU_GATE: usize = 0x200c_0050;
// INIT takes &Init and an optional in-image SDK function to detach idle
// open streams on USB reset. A client without SD passes zero.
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
    pub readonly_end: usize,
    // Exclude the alignment gap and compact initializers from ROM patches.
    pub patch_end: usize,
}

// New 3DS barrier. Only the owner of PPI 30 may drive the expander.
pub const BARRIER: u32 = 9;
pub const BARRIER_STOP: usize = 0;
pub const BARRIER_START: usize = 1;
pub const BARRIER_STATUS: usize = 2;
pub const BARRIER_SET_POSITION: usize = 3;

// Separate from INIT so either side can predate profiling. Only the USB
// debug SDK registers this block. The monitor reads it on core 0.
pub const PROFILE_BIND: u32 = 10;
pub const PROFILE_INPUT_GAP: u32 = 11;
pub const PROFILE_VERSION: u32 = u32::from_le_bytes(*b"D3P1");
pub const PROFILE_STALL_US: u32 = 500_000;

#[repr(C)]
pub struct Progress {
    pub thread: core::sync::atomic::AtomicU32,
    pub input: core::sync::atomic::AtomicU32,
    pub yielded: core::sync::atomic::AtomicU32,
    pub network: core::sync::atomic::AtomicU32,
}
