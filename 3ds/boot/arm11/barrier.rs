// SPDX-License-Identifier: GPL-3.0-only
//! New 3DS viewing positions. One owner on core 0, with IRQs masked for I2C.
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
static PHASE: AtomicU32 = AtomicU32::new(OFF);
static NEXT_MASK: AtomicU32 = AtomicU32::new(0);
static LAST: AtomicU32 = AtomicU32::new(0);

fn output(bits: u32) -> bool {
    i2c::write(Key::BARRIER, OUTPUT, &(bits as u16).to_le_bytes())
}

fn fail() {
    // Do not retry a stalled bus in IRQ context. A partial two-byte
    // transfer can leave an arbitrary pattern, so reset the expander.
    PHASE.store(FAILED, Relaxed);
    backlight::disable_barrier();
    write16(GPIO3, read16(GPIO3) & !ENABLE);
    dsb();
}

pub fn start() -> bool {
    write16(GPIO3 + 2, read16(GPIO3 + 2) | ENABLE);
    write16(GPIO3, read16(GPIO3) | ENABLE);
    dsb();
    // Preload equal potentials before making any line an output.
    if !output(0)
        || !i2c::write(Key::BARRIER, DIRECTION, &[0, 0])
        || i2c::read::<2>(Key::BARRIER, DIRECTION) != Some([0, 0])
    {
        fail();
        PHASE.store(OFF, Relaxed);
        return false;
    }
    // Only a real timer interrupt can produce the first nonzero mask.
    NEXT_MASK.store(FIXED_MASK, Relaxed);
    PHASE.store(ARMED, Relaxed);
    true
}

pub fn owned() -> bool {
    PHASE.load(Relaxed) != OFF
}

pub fn status() -> i32 {
    match PHASE.load(Relaxed) {
        OFF | FAILED => -1,
        ARMED => 0,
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
    let time = raw_ticks();
    // Both timer owners program the same 10 ms period. A missed
    // reversal must never be replayed as a burst of short pulses.
    if phase != ARMED
        && time.wrapping_sub(LAST.load(Relaxed)) >= ticks_for_us(2 * SERVICE_PERIOD_US)
    {
        fail();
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
        PHASE.store(bits, Relaxed);
        LAST.store(time, Relaxed);
    } else {
        fail();
    }
}

/// A debugger pause can last indefinitely with IRQs disabled. Equalize
/// both ports until the first timer interrupt following resume.
pub fn suspend() {
    if status() == 1 {
        if output(0) {
            PHASE.store(ARMED, Relaxed);
        } else {
            fail();
        }
    }
}

pub fn stop() {
    if owned() {
        backlight::disable_barrier();
        suspend();
        PHASE.store(OFF, Relaxed);
        dsb();
    }
}
