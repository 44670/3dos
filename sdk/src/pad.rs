// SPDX-License-Identifier: MIT OR GPL-3.0-only
//! Current controller and touch state. Applications own all button history.

pub const PAD_COUNT: usize = 4;
pub const TOUCH_COUNT: usize = 4;
pub const FINGER_COUNT: usize = 10;

/// Letters always follow the labels on the device.
pub mod button {
    pub const DPAD_UP: u64 = 1 << 0;
    pub const DPAD_DOWN: u64 = 1 << 1;
    pub const DPAD_LEFT: u64 = 1 << 2;
    pub const DPAD_RIGHT: u64 = 1 << 3;
    pub const START: u64 = 1 << 4;
    pub const BACK: u64 = 1 << 5;
    pub const L3: u64 = 1 << 6;
    pub const R3: u64 = 1 << 7;
    pub const LB: u64 = 1 << 8;
    pub const RB: u64 = 1 << 9;
    pub const A: u64 = 1 << 12;
    pub const B: u64 = 1 << 13;
    pub const X: u64 = 1 << 14;
    pub const Y: u64 = 1 << 15;
    pub const GUIDE: u64 = 1 << 16;
    pub const QUICK_ACCESS: u64 = 1 << 17;
    pub const L4: u64 = 1 << 18;
    pub const R4: u64 = 1 << 19;
    pub const L5: u64 = 1 << 20;
    pub const R5: u64 = 1 << 21;
    pub const LEFT_STICK_TOUCH: u64 = 1 << 22;
    pub const RIGHT_STICK_TOUCH: u64 = 1 << 23;
}

pub mod abxy {
    pub const UNKNOWN: u8 = 0;
    /// A at the bottom, B on the right, X on the left, Y at the top.
    pub const XBOX: u8 = 1;
    /// B at the bottom, A on the right, Y on the left, X at the top.
    pub const NINTENDO: u8 = 2;
}

pub mod capability {
    pub const LEFT_STICK: u64 = 1 << 0;
    pub const RIGHT_STICK: u64 = 1 << 1;
    pub const TRIGGERS: u64 = 1 << 2;
    pub const GYRO: u64 = 1 << 3;
    pub const ACCEL: u64 = 1 << 4;
    pub const STICK_TOUCH: u64 = 1 << 5;
    pub const GRIPS: u64 = 1 << 6;
}

/// Sticks span -32768..=32767 per axis, with zero at center and right/up
/// positive. Games choose their own dead zones. Triggers span 0..=65535.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Gamepad {
    pub connected: bool,
    pub abxy_layout: u8,
    pub reserved: [u8; 6],
    pub capabilities: u64,
    pub buttons: u64,
    pub lx: i16,
    pub ly: i16,
    pub rx: i16,
    pub ry: i16,
    pub lt: u16,
    pub rt: u16,
    /// Angular velocity in radians per second.
    pub gyro: [f32; 3],
    /// Acceleration in meters per second squared.
    pub accel: [f32; 3],
    pub reserved_tail: [u8; 4],
}

/// A contact ID stays stable from the first sample until lift.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Finger {
    pub id: u32,
    pub x: u16,
    pub y: u16,
    pub raw_x: u16,
    pub raw_y: u16,
    /// Normalized pressure in 0..=1, or zero without pressure sensing.
    pub pressure: f32,
}

/// Each surface has its own top-left origin. Only the first count contacts are live.
#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Touch {
    pub connected: bool,
    pub down: bool,
    pub click_down: bool,
    pub fresh: bool,
    pub width: u32,
    pub height: u32,
    pub count: u32,
    pub fingers: [Finger; FINGER_COUNT],
}

/// One owned snapshot. Slot zero is the primary device in each array.
/// Pass by reference within a tick. Unused slots and reserved bytes are zero.
#[repr(C)]
#[derive(Clone, Debug, PartialEq)]
pub struct Input {
    pub timestamp_us: u64,
    pub pad: [Gamepad; PAD_COUNT],
    pub touch: [Touch; TOUCH_COUNT],
    pub reserved: [u8; 520],
}

impl Input {
    /// Construct a single-player snapshot with the remaining slots disconnected.
    #[inline]
    pub fn primary(timestamp_us: u64, pad: Gamepad, touch: Touch) -> Self {
        let off = Gamepad::default();
        let idle = Touch::default();
        Self {
            timestamp_us,
            pad: [pad, off, off, off],
            touch: [touch, idle, idle, idle],
            reserved: [0; 520],
        }
    }
}

impl Default for Input {
    fn default() -> Self {
        Self::primary(0, Gamepad::default(), Touch::default())
    }
}

const _: () = {
    use core::mem::{offset_of, size_of};
    assert!(size_of::<Gamepad>() == 64);
    assert!(offset_of!(Gamepad, buttons) == 16);
    assert!(size_of::<Finger>() == 16);
    assert!(size_of::<Touch>() == 176);
    assert!(offset_of!(Input, pad) == 8);
    assert!(offset_of!(Input, touch) == 264);
    assert!(offset_of!(Input, reserved) == 968);
    assert!(size_of::<Input>() == 1488);
};
