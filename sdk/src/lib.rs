// SPDX-License-Identifier: MIT OR GPL-3.0-only
//! Allocation-free graphics and input processing for caller-owned buffers.
//! No device access, platform startup or background tasks.
#![no_std]
#![forbid(unsafe_code)]
#![doc = include_str!("../README.md")]

mod draw;
mod input;
mod pad;

pub use pad::{
    FINGER_COUNT, Finger, Gamepad, Input, PAD_COUNT, TOUCH_COUNT, Touch, abxy, button, capability,
};

pub use draw::{Canvas, RotatedCanvas, Surface};
pub use input::{Axis, button_edges};
