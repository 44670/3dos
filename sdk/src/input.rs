//! One coherent input snapshot per poll. All TSC samples are big endian.
use three_dos_core::{Axis, button_edges};

pub const TOUCH: u32 = 1 << 12;
pub const STALE_US: u32 = 100_000;

#[derive(Clone, Copy, Default, Debug, PartialEq, Eq)]
#[repr(C)]
pub struct Input {
    pub held: u32,
    pub pressed: u32,
    pub released: u32,
    pub x: u16,
    pub y: u16,
    pub raw_x: u16,
    pub raw_y: u16,
    pub circle_x: i16,
    pub circle_y: i16,
    pub adc: u32,
}

const _: () = assert!(core::mem::size_of::<Input>() == 28);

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

pub struct InputState {
    pub cal: Calibration,
    last: Input,
    fresh_at: u32,
}

impl InputState {
    pub fn new() -> Self {
        Self {
            cal: Calibration::new(0, 4095, 0, 4095).unwrap(),
            last: Input::default(),
            fresh_at: 0,
        }
    }

    pub fn scan(&mut self, pad: u16, sample: Sample, now: u32) -> Input {
        let mut state = Input::default();
        match sample {
            Sample::Fresh(data) => {
                self.fresh_at = now;
                state.adc = 1;
                let word = |i: usize| u16::from_be_bytes([data[i], data[i + 1]]);
                if word(0) & 0x1000 == 0 {
                    state.held |= TOUCH;
                    state.raw_x = word(0) & 0xfff;
                    state.raw_y = word(10) & 0xfff;
                    state.x = self.cal.x.map(state.raw_x, 319);
                    state.y = self.cal.y.map(state.raw_y, 239);
                }
                state.circle_x = 2048 - (word(36) & 0xfff) as i16;
                state.circle_y = (word(20) & 0xfff) as i16 - 2048;
            }
            Sample::Waiting => {
                // A fast caller can poll more often than the ADC produces data.
                if now.wrapping_sub(self.fresh_at) < STALE_US {
                    state = self.last;
                    state.held &= TOUCH;
                }
                state.adc = 2;
            }
            Sample::Offline => {}
        }
        state.held |= u32::from(!pad & 0xfff);
        (state.pressed, state.released) = button_edges(self.last.held, state.held);
        self.last = state;
        state
    }
}
