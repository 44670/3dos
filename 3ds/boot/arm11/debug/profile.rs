// SPDX-License-Identifier: GPL-3.0-only
//! Core 0 interrupt samples for a registered USB debug SDK.
use super::Frame;
use crate::{
    debug_abi::{Init, PROFILE_STALL_US, PROFILE_VERSION, Progress},
    hw,
};
use core::sync::atomic::Ordering::Relaxed;

const COUNT: usize = 128;
const EXIT_HOLD_US: u32 = 2_000_000;
const EXIT_KEYS: u16 = 0x30c; // L + R + START + SELECT, active low.
const UNKNOWN: u32 = u32::MAX;
type Row = [u32; 8];
pub const REPORT_BYTES: usize = 40;

// Each stream has a recording bank and an immutable USB snapshot. Keep the
// 16 KiB in the monitor's reserved memory and off both stacks. Only the
// active session, with IRQs masked, can access these rows. A new session
// publishes no rows until it has written them itself.
static mut BANKS: [[Row; COUNT]; 4] = [[[0; 8]; COUNT]; 4];

#[derive(Default)]
struct History {
    bank: usize,
    next: usize,
    used: usize,
    first: usize,
    length: usize,
    serial: u32,
}

impl History {
    fn push(&mut self, row: Row) {
        unsafe { BANKS[self.bank][self.next] = row };
        self.next = (self.next + 1) % COUNT;
        self.used = COUNT.min(self.used + 1);
    }

    // The IRQ only exchanges indices. USB reads at most two samples per
    // packet while the foreground and the other recording bank keep going.
    fn publish(&mut self) {
        self.first = (self.next + COUNT - self.used) % COUNT;
        self.length = self.used;
        self.serial = self.serial.wrapping_add(1);
        self.bank ^= 1;
        self.next = 0;
        self.used = 0;
    }

    fn read(&self, start: usize, data: &mut [u8]) -> bool {
        if !matches!(data.len(), 32 | 64)
            || start >= self.length
            || data.len() / 32 > self.length - start
        {
            return false;
        }
        for (i, out) in data.chunks_exact_mut(32).enumerate() {
            let index = (self.first + start + i) % COUNT;
            let row = unsafe { BANKS[self.bank ^ 1][index] };
            for (dest, word) in out.chunks_exact_mut(4).zip(row) {
                dest.copy_from_slice(&word.to_le_bytes());
            }
        }
        true
    }
}

#[derive(Default)]
pub struct Profile {
    source: *const Progress,
    live: History,
    stall: History,
    ignored: [u32; 3],
    stalled: bool,
    previous: Option<u32>,
    max_tick_us: u32,
    max_input_us: u32,
    held_since: Option<u32>,
    pub exit_requested: bool,
}

impl Profile {
    pub fn bind(&mut self, config: &Init, address: usize, version: usize) -> bool {
        let ptr = address as *const Progress;
        if self.enabled()
            || version != PROFILE_VERSION as usize
            || !ptr.is_aligned()
            || address < config.private_start + 16384 + 1024
            || address
                .checked_add(size_of::<Progress>())
                .is_none_or(|end| end > config.private_end)
        {
            return false;
        }
        self.source = ptr;
        self.stall.bank = 2;
        true
    }

    pub fn enabled(&self) -> bool {
        !self.source.is_null()
    }

    fn progress(&self) -> Option<&Progress> {
        // The debug SDK owns these four atomics until the monitor shuts
        // down. The validated block never leaves the active private range.
        unsafe { self.source.as_ref() }
    }

    fn marks(progress: &Progress) -> [u32; 3] {
        [
            progress.input.load(Relaxed),
            progress.yielded.load(Relaxed),
            progress.network.load(Relaxed),
        ]
    }

    pub fn resume(&mut self) {
        if let Some(progress) = self.progress() {
            // Do not count a deliberate pause as a missed service deadline.
            self.ignored = Self::marks(progress);
            self.previous = None;
            self.stalled = false;
            self.held_since = None;
            self.live.used = 0;
            self.stall.used = 0;
        }
    }

    fn observe_input(&mut self, age: u32) {
        if age != UNKNOWN {
            self.max_input_us = self.max_input_us.max(age);
        }
        let stalled = age != UNKNOWN && age >= PROFILE_STALL_US;
        if stalled && !self.stalled {
            self.stall.publish();
        }
        self.stalled = stalled;
    }

    pub fn end_gap(&mut self, start: u32, end: u32) {
        if self.enabled() && start != 0 && start != self.ignored[0] {
            // Capture even an empty trace if IRQ delivery was blocked. The
            // host can distinguish a missed tick from a responsive client.
            self.observe_input(end.wrapping_sub(start));
            self.stalled = false;
            self.held_since = None;
        }
    }

    pub fn sample(&mut self, frame: &Frame) {
        let Some(progress) = self.progress() else {
            return;
        };
        let now = hw::now();
        let thread = progress.thread.load(Relaxed);
        let marks = Self::marks(progress);
        let [input, yielded, network] = core::array::from_fn(|i| {
            if marks[i] == 0 || marks[i] == self.ignored[i] {
                return UNKNOWN;
            }
            self.ignored[i] = 0;
            (now | 1).wrapping_sub(marks[i])
        });
        if let Some(last) = self.previous.replace(now) {
            let gap = now.wrapping_sub(last);
            self.max_tick_us = self.max_tick_us.max(gap);
            if gap > 5 * hw::SERVICE_PERIOD_US {
                self.held_since = None;
            }
        }
        let row = [
            now, frame.pc, frame.lr, frame.sp, thread, input, yielded, network,
        ];
        self.live.push(row);
        self.stall.push(row);
        self.observe_input(input);

        // A request is only a latch. Never enter the application, newlib,
        // network or SD code from the sampling interrupt.
        if self.stalled && hw::read16(0x1014_6000) & EXIT_KEYS == 0 {
            let since = *self.held_since.get_or_insert(now);
            if now.wrapping_sub(since) >= EXIT_HOLD_US {
                self.exit_requested = true;
            }
        } else {
            self.held_since = None;
        }
    }

    pub fn publish(&mut self) {
        if self.live.used != 0 {
            self.live.publish();
        }
    }

    fn history(&self, stall: bool) -> &History {
        if stall { &self.stall } else { &self.live }
    }

    pub fn report(&self, stall: bool, generation: u32) -> [u8; REPORT_BYTES] {
        let trace = self.history(stall);
        let words = [
            PROFILE_VERSION,
            generation,
            trace.serial,
            trace.length as u32,
            hw::SERVICE_PERIOD_US,
            PROFILE_STALL_US,
            self.max_tick_us,
            self.max_input_us,
            self.stall.serial,
            u32::from(self.exit_requested),
        ];
        let mut data = [0; REPORT_BYTES];
        for (dest, value) in data.chunks_exact_mut(4).zip(words) {
            dest.copy_from_slice(&value.to_le_bytes());
        }
        data
    }

    pub fn read(&self, stall: bool, first: usize, data: &mut [u8]) -> bool {
        self.history(stall).read(first, data)
    }
}
