// SPDX-License-Identifier: GPL-3.0-only
//! Bounded polled transfers. A transaction has one owner on each bus.
use crate::hw::*;

pub const MCU: Device = Device(0x1014_4000, 0x4a);
pub const BARRIER: Device = Device(0x1016_1000, 0x40);
const EXTHID: Device = Device(0x1014_8000, 0x54);
pub struct Device(usize, u8);

const START: u8 = 2;
const STOP: u8 = 1;
const ERROR: u8 = 4;
const ACK: u8 = 0x10;
const RECEIVE: u8 = 0x20;
const BUSY: u8 = 0x80;

impl Device {
    fn idle(&self, since: Option<u32>) -> Option<u8> {
        let state = read8(self.0 + 1);
        if state & BUSY == 0 {
            return Some(state);
        }
        // An IRQ must not update the foreground's extended timestamp.
        let start = since.unwrap_or_else(raw_ticks);
        let limit = ticks_for_us(if self.0 == EXTHID.0 {
            3_000
        } else if since.is_some() {
            1_000
        } else {
            5_000
        });
        loop {
            let state = read8(self.0 + 1);
            if state & BUSY == 0 {
                return Some(state);
            }
            if raw_ticks().wrapping_sub(start) >= limit {
                return None;
            }
        }
    }

    fn send(&self, byte: u8, flags: u8, since: Option<u32>) -> Option<()> {
        write8(self.0, byte);
        write8(self.0 + 1, BUSY | flags);
        if self.idle(since)? & (ERROR | ACK) != ACK {
            write8(self.0 + 1, BUSY | ERROR | STOP);
            self.idle(since)?;
            return None;
        }
        Some(())
    }

    fn prepare(&self, since: Option<u32>) -> Option<()> {
        self.idle(since)?;
        write16(self.0 + 2, 2); // Clock stretching
        write16(self.0 + 4, 5 << 8);
        Some(())
    }

    fn select(&self, register: u8, since: Option<u32>) -> Option<()> {
        self.prepare(since)?;
        self.send(self.1, START, since)?;
        self.send(register, 0, since)
    }

    pub fn read<const N: usize>(&self, register: u8) -> Option<[u8; N]> {
        const { assert!(N > 0) };
        let since = (self.0 == BARRIER.0).then(raw_ticks);
        self.select(register, since)?;
        self.receive(since)
    }

    fn receive<const N: usize>(&self, since: Option<u32>) -> Option<[u8; N]> {
        self.send(self.1 | 1, START, since)?;
        let mut bytes = [0; N];
        for (i, byte) in bytes.iter_mut().enumerate() {
            write8(
                self.0 + 1,
                BUSY | RECEIVE | if i + 1 == N { STOP } else { ACK },
            );
            self.idle(since)?;
            *byte = read8(self.0);
        }
        Some(bytes)
    }

    pub fn write(&self, register: u8, bytes: &[u8]) -> bool {
        let Some((last, rest)) = bytes.split_last() else {
            return false;
        };
        // All bytes of a barrier update share one budget, including STOP.
        let since = (self.0 == BARRIER.0).then(raw_ticks);
        self.select(register, since).is_some()
            && rest.iter().all(|&byte| self.send(byte, 0, since).is_some())
            && self.send(*last, STOP, since).is_some()
    }
}

/// New models only. The chip streams a report without a register index.
#[allow(dead_code)]
pub fn read_exthid() -> Option<[u8; 7]> {
    let since = Some(raw_ticks());
    EXTHID.prepare(since)?;
    EXTHID.receive(since)
}
