// SPDX-License-Identifier: GPL-3.0-only
//! Bounded polled transfers. A transaction has one owner on each bus.
use crate::hw::*;
use core::sync::atomic::{AtomicBool, Ordering};

#[path = "i2c_policy.rs"]
mod policy;
use policy::Action;
pub use policy::Key;

pub const I2C1: usize = 0x1016_1000;
pub const I2C2: usize = 0x1014_4000;
pub const GUARDED_BASE: usize = 0xf000_0000;
const MCU: Device = Device(I2C2, 0x4a);
const BARRIER: Device = Device(I2C1, 0x40);
const EXTHID: Device = Device(0x1014_8000, 0x54);
struct Device(usize, u8);

// FIRM runs with the MMU off at boot and borrows the client's mappings
// during USB debugging. Each image owns its own copy of this flag.
#[unsafe(link_section = ".bss.d3_private")]
static GUARDED: AtomicBool = AtomicBool::new(false);

pub fn set_guarded(enabled: bool) {
    GUARDED.store(enabled, Ordering::Relaxed);
}

const START: u8 = 2;
const STOP: u8 = 1;
const ERROR: u8 = 4;
const ACK: u8 = 0x10;
const RECEIVE: u8 = 0x20;
const BUSY: u8 = 0x80;

pub fn read<const N: usize>(key: Key, register: u8) -> Option<[u8; N]> {
    const { assert!(N > 0) };
    let mut out = [0; N];
    transfer(key, register, &mut out, &[])?;
    Some(out)
}

pub fn write(key: Key, register: u8, bytes: &[u8]) -> bool {
    !bytes.is_empty() && transfer(key, register, &mut [], bytes).is_some()
}

pub fn unmask_power(key: Key) -> bool {
    transfer(key, 0x18, &mut [], &[]).is_some()
}

// One checked entry point for all protected operations. Keep the caller's
// key and lengths live across the call even in optimized images.
#[inline(never)]
fn transfer(key: Key, reg: u8, read: &mut [u8], write: &[u8]) -> Option<()> {
    if core_id() != 0 {
        return None;
    }
    let action = policy::check(key, reg, read.len(), write)?;
    let mut bus = match action {
        Action::ReadMcu | Action::UnmaskPower | Action::Shutdown => MCU,
        Action::ReadBarrier | Action::WriteBarrier(_) => BARRIER,
    };
    with_interrupts_masked(|| {
        let since = raw_ticks();
        let guarded = GUARDED.load(Ordering::Relaxed);
        if guarded {
            bus.0 = GUARDED_BASE | (bus.0 & 0xfffff);
            unsafe {
                core::arch::asm!(
                    "mcr p15, 0, {v}, c3, c0, 0",
                    "mcr p15, 0, {v}, c7, c5, 4",
                    v = in(reg) 5u32, options(nostack, preserves_flags)
                );
            }
        }
        let result = bus.run(action, reg, read, since);
        if guarded {
            dsb();
            domain_zero_only();
        }
        result
    })
}

impl Device {
    // Output bytes come from the checked action, never a second load from
    // the caller's buffer while the domain is open.
    fn run(&self, action: Action, reg: u8, read: &mut [u8], since: u32) -> Option<()> {
        self.select(reg, since)?;
        match action {
            Action::ReadMcu | Action::ReadBarrier => self.receive(read, since),
            Action::UnmaskPower => {
                let mut mask = [0];
                self.receive(&mut mask, since)?;
                if mask[0] & 1 != 0 {
                    self.select(reg, since)?;
                    self.send(mask[0] & !1, STOP, since)?;
                }
                Some(())
            }
            Action::Shutdown => self.send(1, STOP, since),
            Action::WriteBarrier([lo, hi]) => {
                self.send(lo, 0, since)?;
                self.send(hi, STOP, since)
            }
        }
    }

    fn idle(&self, since: u32) -> Option<u8> {
        // All phases, including STOP, share the same deadline.
        let limit = ticks_for_us(if self.1 == BARRIER.1 {
            1_000
        } else if self.1 == EXTHID.1 {
            3_000
        } else {
            5_000
        });
        loop {
            let state = read8(self.0 + 1);
            if state & BUSY == 0 {
                return Some(state);
            }
            if raw_ticks().wrapping_sub(since) >= limit {
                return None;
            }
        }
    }

    fn send(&self, byte: u8, flags: u8, since: u32) -> Option<()> {
        write8(self.0, byte);
        write8(self.0 + 1, BUSY | flags);
        if self.idle(since)? & (ERROR | ACK) != ACK {
            write8(self.0 + 1, BUSY | ERROR | STOP);
            self.idle(since)?;
            return None;
        }
        Some(())
    }

    fn prepare(&self, since: u32) -> Option<()> {
        self.idle(since)?;
        write16(self.0 + 2, 2); // Clock stretching
        write16(self.0 + 4, 5 << 8);
        Some(())
    }

    fn select(&self, register: u8, since: u32) -> Option<()> {
        self.prepare(since)?;
        self.send(self.1, START, since)?;
        self.send(register, 0, since)
    }

    fn receive(&self, bytes: &mut [u8], since: u32) -> Option<()> {
        self.send(self.1 | 1, START, since)?;
        let n = bytes.len();
        for (i, byte) in bytes.iter_mut().enumerate() {
            write8(
                self.0 + 1,
                BUSY | RECEIVE | if i + 1 == n { STOP } else { ACK },
            );
            self.idle(since)?;
            *byte = read8(self.0);
        }
        Some(())
    }
}

/// New models only. The chip streams a report without a register index.
#[allow(dead_code)]
pub fn read_exthid() -> Option<[u8; 7]> {
    let since = raw_ticks();
    EXTHID.prepare(since)?;
    let mut out = [0; 7];
    EXTHID.receive(&mut out, since)?;
    Some(out)
}
