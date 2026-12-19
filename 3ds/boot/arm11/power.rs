// SPDX-License-Identifier: GPL-3.0-only
//! The MCU latches POWER during SD and USB transactions. Only core 0 consumes it.
use crate::{display, hw, i2c::MCU, mail};
use core::sync::atomic::{AtomicU32, Ordering};

const EVENTS: u8 = 0x10;
const MASK: u8 = 0x18;
const PRESS: u8 = 1;
const LCD: u8 = 0x22;
const SYSTEM: u8 = 0x20;
const POLL_US: u32 = 50_000;
const ARMED: u32 = 1;
const DEFERRED: u32 = 2;
static LAST: AtomicU32 = AtomicU32::new(0);

/// Discard the power-on event once, before the first SD or cartridge access.
/// A warm USB reset or a new application must not swallow a later press.
pub fn cold_start() {
    if let Some([mask]) = MCU.read(MASK)
        && (mask & PRESS == 0 || MCU.write(MASK, &[mask & !PRESS]))
        && MCU.read::<1>(EVENTS).is_some()
    {
        mail::write(mail::POWER_STATE, ARMED);
    }
}

pub fn defer() {
    mail::write(mail::POWER_STATE, DEFERRED);
}

pub fn pending() -> bool {
    mail::read(mail::POWER_STATE) == DEFERRED
}

/// Call with IRQs masked. A paused monitor hands the request back to an
/// intact foreground so that callbacks and stdio run on the application stack.
pub fn pressed() -> bool {
    if pending() {
        mail::write(mail::POWER_STATE, ARMED);
        return true;
    }
    let now = hw::now();
    if now.wrapping_sub(LAST.load(Ordering::Relaxed)) < POLL_US {
        return false;
    }
    LAST.store(now, Ordering::Relaxed);
    if mail::read(mail::POWER_STATE) != ARMED {
        // The bus may have been unavailable during cold boot.
        cold_start();
        return false;
    }
    matches!(MCU.read(EVENTS), Some([bits]) if bits != 0xff && bits & PRESS != 0)
}

pub fn shutdown(cleanup: impl FnOnce() -> bool) -> ! {
    unsafe { core::arch::asm!("cpsid aif", options(nostack)) };
    display::power_message(false);
    let mut start = hw::now();
    if !cleanup() {
        display::power_message(true);
        while !pressed() {
            hw::delay(10_000);
        }
        display::power_message(false);
        start = hw::now();
    }
    // Keep the message visible even when nothing was mounted.
    while !hw::elapsed(start, 400_000) {}
    // Power down the panels first. Retry transient bus errors without
    // running teardown a second time or sending a reset command.
    while !MCU.write(LCD, &[1]) {
        hw::delay(100_000);
    }
    hw::finish_caches();
    hw::dsb();
    while !MCU.write(SYSTEM, &[1]) {
        hw::delay(100_000);
    }
    loop {
        unsafe { core::arch::asm!("wfi", options(nostack)) };
    }
}

pub fn poll() {
    if pressed() {
        shutdown(|| true);
    }
}

pub fn wait() -> ! {
    loop {
        poll();
        hw::delay(25_000);
    }
}
