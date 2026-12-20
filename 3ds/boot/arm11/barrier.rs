// SPDX-License-Identifier: GPL-3.0-only
//! New 3DS viewing positions. Only core 0 PPI 30 touches I2C1.
//! The SDK owns it on SD. The USB monitor owns it in a debug session.
use crate::{
    hw::*,
    i2c::{self, Key},
};
use core::sync::atomic::{AtomicU32, Ordering::Relaxed};

const GPIO3: usize = 0x1014_7020;
const ENABLE: u16 = 1 << 11;
const OUTPUT: u8 = 2;
const DIRECTION: u8 = 6;
pub const FIXED_POSITION: u32 = 13;
const FIXED_MASK: u32 = 0x0e0f;
const POLARITY: u32 = 1 << 12;
const INVERT: u32 = 0x1fff;
const OFF: u32 = 0;
const ARMED: u32 = 1;
const FAILED: u32 = 2;
const SUSPENDED: u32 = 3;
static PHASE: AtomicU32 = AtomicU32::new(OFF);
static NEXT_MASK: AtomicU32 = AtomicU32::new(0);
static LAST: AtomicU32 = AtomicU32::new(0);

#[inline(always)]
fn port(reg: u8, value: Option<u16>) -> Option<u16> {
    // Keep the key in the caller even when the compiler sees every call.
    i2c::barrier_irq(core::hint::black_box(Key::BARRIER), reg, value)
}

fn output(bits: u32) -> bool {
    port(OUTPUT, Some(bits as u16)).is_some()
}

// This path must work from SVC, a fault, or a paused USB session, even
// when no further IRQ can arrive. Cut the drive and hold the expander reset.
fn disable(state: u32) {
    PHASE.store(state, Relaxed);
    backlight::disable_barrier();
    write16(GPIO3, read16(GPIO3) & !ENABLE);
    dsb();
}

fn arm() {
    write16(GPIO3 + 2, read16(GPIO3 + 2) | ENABLE);
    write16(GPIO3, read16(GPIO3) | ENABLE);
    dsb();
    PHASE.store(ARMED, Relaxed);
}

pub fn start() {
    NEXT_MASK.store(FIXED_MASK, Relaxed);
    arm();
}

pub fn owned() -> bool {
    PHASE.load(Relaxed) != OFF
}

pub fn status() -> i32 {
    match PHASE.load(Relaxed) {
        OFF | FAILED => -1,
        ARMED | SUSPENDED => 0,
        _ => 1,
    }
}

/// QTM position order on the output pins. Positions 0..11 have a six-unit
/// slit. The fixed position has a five-unit slit. Position 12 is for 2D.
pub fn set_position(position: u32) -> bool {
    let mask = match position {
        0..=11 => ((0x03f0 << position) | (0x03f0 >> (12 - position))) & 0x0fff,
        FIXED_POSITION => FIXED_MASK,
        _ => return false,
    };
    if status() < 0 {
        return false;
    }
    NEXT_MASK.store(mask, Relaxed);
    true
}

pub fn tick() {
    let phase = PHASE.load(Relaxed);
    if phase == OFF || phase == FAILED {
        return;
    }
    if phase == SUSPENDED {
        // Leave a timer period between releasing reset and the first write.
        arm();
        return;
    }
    if phase == ARMED {
        // Preload equal potentials before making any line an output.
        if !output(0) || port(DIRECTION, Some(0)).is_none() || port(DIRECTION, None) != Some(0) {
            disable(FAILED);
            return;
        }
    }
    let time = raw_ticks();
    // Both timer owners program the same 10 ms period. A missed
    // reversal must never be replayed as a burst of short pulses.
    if phase != ARMED
        && time.wrapping_sub(LAST.load(Relaxed)) >= ticks_for_us(2 * SERVICE_PERIOD_US)
    {
        disable(FAILED);
        return;
    }
    // Finish the exact inverse of the last write before moving the slit.
    // Dragging a slider can update the pending position many times per pair.
    let bits = if phase == ARMED || phase & POLARITY != 0 {
        NEXT_MASK.load(Relaxed)
    } else {
        phase ^ INVERT
    };
    if output(bits) {
        if phase == ARMED {
            write32(0x1020_2000, 0x0001_0001);
            backlight::refresh_top();
        }
        PHASE.store(bits, Relaxed);
        LAST.store(time, Relaxed);
    } else {
        disable(FAILED);
    }
}

#[allow(dead_code)]
pub fn suspend() {
    if status() >= 0 {
        disable(SUSPENDED);
    }
}

pub fn stop() {
    if owned() {
        disable(OFF);
    }
}

// A debug capture requests four consecutive samples. A missing ACK
// reads as 0xffff, outside the valid thirteen-bit mask.
#[allow(dead_code)]
pub fn sample_irq() -> Option<[u32; 3]> {
    if status() != 1 {
        return None;
    }
    let time = now();
    let latch = port(OUTPUT, None).unwrap_or(u16::MAX);
    let pins = port(0, None).unwrap_or(u16::MAX);
    Some([
        time,
        PHASE.load(Relaxed),
        u32::from(latch) | (u32::from(pins) << 16),
    ])
}

#[allow(dead_code)]
pub fn report() -> [u32; 3] {
    let state = match PHASE.load(Relaxed) {
        OFF => 0,
        ARMED => 1,
        FAILED => 2,
        SUSPENDED => 3,
        _ => 4,
    };
    [
        state,
        read32(0x1020_2000),
        u32::from(read16(GPIO3) & ENABLE != 0),
    ]
}
