// SPDX-License-Identifier: GPL-3.0-only
//! Map the active-low HID register and the codec's big-endian ADC frame.
use crate::sticks::Sticks;
use three_dos_core::{Axis, Finger, Gamepad, Touch, abxy, button, capability};

pub const STALE_US: u64 = 100_000;

#[derive(Clone, Copy)]
pub struct Calibration {
    x: Axis,
    y: Axis,
}

impl Calibration {
    pub fn new(left: u16, right: u16, top: u16, bottom: u16) -> Option<Self> {
        if [left, right, top, bottom].iter().any(|&v| v > 4095) {
            return None;
        }
        Some(Self {
            x: Axis::new(left, right)?,
            y: Axis::new(top, bottom)?,
        })
    }
}

pub enum Sample {
    Offline,
    Fresh([u8; 52]),
    Waiting,
}

pub(crate) fn buttons(pad: u16) -> u64 {
    use button::*;
    const KEYS: [u64; 12] = [
        A, B, BACK, START, DPAD_RIGHT, DPAD_LEFT, DPAD_UP, DPAD_DOWN, RB, LB, X, Y,
    ];
    let mut result = 0;
    for (i, mask) in KEYS.iter().enumerate() {
        if pad & (1 << i) == 0 {
            result |= mask;
        }
    }
    result
}

#[derive(Default)]
struct Reading {
    circle: Option<[i16; 2]>,
    contact: Option<(u16, u16)>,
}

pub struct InputState {
    pub cal: Calibration,
    pub sticks: Sticks,
    time: u64,
    fresh_at: u64,
    reading: Reading,
    contact_id: u32,
}

impl InputState {
    pub fn new() -> Self {
        Self {
            sticks: Sticks::new(),
            cal: Calibration::new(0, 4095, 0, 4095).unwrap(),
            time: 0,
            fresh_at: 0,
            reading: Reading::default(),
            contact_id: 0,
        }
    }

    /// Only ADC readings survive a fast poll.
    pub fn scan(&mut self, keys: u16, sample: Sample, now: u32) -> (u64, Gamepad, Touch) {
        self.time = self
            .time
            .wrapping_add(u64::from(now.wrapping_sub(self.time as u32)));
        let mut pad = Gamepad {
            connected: true,
            abxy_layout: abxy::NINTENDO,
            buttons: buttons(keys),
            ..Gamepad::default()
        };
        let mut touch = Touch::default();
        match sample {
            Sample::Fresh(data) => {
                self.fresh_at = self.time;
                touch.fresh = true;
                let word = |i: usize| u16::from_be_bytes([data[i], data[i + 1]]);
                let contact = (word(0) & 0x1000 == 0).then(|| (word(0) & 0xfff, word(10) & 0xfff));
                if contact.is_some() && self.reading.contact.is_none() {
                    self.contact_id = self.contact_id.wrapping_add(1).max(1);
                }
                self.reading = Reading {
                    circle: Some([
                        2048 - (word(36) & 0xfff) as i16,
                        (word(20) & 0xfff) as i16 - 2048,
                    ]),
                    contact,
                };
            }
            Sample::Waiting => {
                if self.time.wrapping_sub(self.fresh_at) >= STALE_US {
                    self.reading = Reading::default();
                }
            }
            Sample::Offline => {
                self.reading = Reading::default();
                self.sticks.circle(now, None);
                return (self.time, pad, touch);
            }
        }
        pad.capabilities = capability::LEFT_STICK;
        self.sticks.circle(
            now,
            if touch.fresh {
                self.reading.circle
            } else {
                None
            },
        );
        if let Some(raw) = self.reading.circle {
            [pad.lx, pad.ly] = self.sticks.axes[0].map(raw);
        }
        touch.connected = true;
        touch.width = 320;
        touch.height = 240;
        if let Some((raw_x, raw_y)) = self.reading.contact {
            touch.down = true;
            touch.count = 1;
            touch.fingers[0] = Finger {
                id: self.contact_id,
                x: self.cal.x.map(raw_x, 319),
                y: self.cal.y.map(raw_y, 239),
                raw_x,
                raw_y,
                pressure: 0.0,
            };
        }
        (self.time, pad, touch)
    }
}
