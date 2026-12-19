// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted 2026-12-18 from libn3ds hw_cal.c and lcd.c.
// Copyright (C) 2023 derrek and profi200. See 3ds/sdk/NOTICE.md.
//! Perceptual brightness and the three LCD backlight transfer curves.
//! Only foreground setters use floating point. An IRQ can restore mono or
//! dim a USB session with integer operations alone.
use crate::{
    hw::{dsb, read32, write32},
    mail,
};

const TOP: usize = 0x1020_2240;
const BOTTOM: usize = 0x1020_2a40;
const BARRIER: usize = 0x1020_2000;
const PERIOD: u32 = 575;

// ARM11-only mailbox words survive menu/app handoffs. Zero is the loader's
// dim state. The top channel has different on-times for the same luminance.
const LEVEL: usize = 22;
const TOP_MONO: usize = 23;
const TOP_STEREO: usize = 24;

// Public libn3ds defaults. Each row gives the PWM polynomial aL² + bL + c.
const BOTTOM_CURVE: [f32; 3] = [0.00111639, 1.41412, 0.07178809];
const MONO_CURVE: [f32; 3] = [0.000418169, 0.66567, 0.06098654];
const STEREO_CURVE: [f32; 3] = [0.00208543, 1.55639, 0.0385939];

fn luminance(level: u32) -> f32 {
    // Interpolate CIE L* from 20 to 172 cd/m². Both ends use the cube-root branch.
    const LOW: f32 = 0.488_090_7; // (20 / 172)^(1/3)
    let x = LOW + (1.0 - LOW) * (level as f32 / 100.0);
    172.0 * x * x * x
}

fn duty([a, b, c]: [f32; 3], lum: f32, ticks: u32) -> u32 {
    let y = ((a * lum + b) * lum + c).max(13.0);
    let raw = (y * ticks as f32 / 512.0 + 0.5) as u32;
    raw.min(ticks * 7 / 10).max(1)
}

fn period(reg: usize) -> Option<u32> {
    let config = read32(reg + 4);
    (config & (1 << 16) != 0).then_some((config & 0x3ff) + 1)
}

#[allow(dead_code)]
pub fn dim_usb() {
    const USB_DIM: u32 = 13;
    mail::write(LEVEL, 0);
    for reg in [TOP, BOTTOM] {
        if let Some(ticks) = period(reg) {
            let duty = (USB_DIM * ticks / PERIOD).max(1);
            if read32(reg) > duty {
                write32(reg, duty);
            }
        }
    }
    dsb();
}

/// Apply the saved level only after the barrier has started successfully.
/// A failed IRQ can disable the barrier at any time during this operation.
pub fn refresh_top() {
    if mail::read(LEVEL) == 0 || period(TOP).is_none() {
        return;
    }
    if read32(BARRIER) & 1 != 0 {
        write32(TOP, mail::read(TOP_STEREO));
    }
    if read32(BARRIER) & 1 == 0 {
        write32(TOP, mail::read(TOP_MONO));
    }
    dsb();
}

pub fn disable_barrier() {
    write32(BARRIER, 0);
    refresh_top();
}

#[allow(dead_code)]
pub fn set_brightness(percent: u32) -> bool {
    if percent > 100 {
        return false;
    }
    let lum = luminance(percent);
    let top = period(TOP).unwrap_or(PERIOD);
    mail::write(TOP_MONO, duty(MONO_CURVE, lum, top));
    mail::write(TOP_STEREO, duty(STEREO_CURVE, lum, top));
    mail::write(LEVEL, percent + 1);
    if let Some(bottom) = period(BOTTOM) {
        write32(BOTTOM, duty(BOTTOM_CURVE, lum, bottom));
    }
    refresh_top();
    dsb();
    true
}

#[allow(dead_code)]
pub fn brightness() -> u32 {
    if period(TOP).is_none() && period(BOTTOM).is_none() {
        return 0;
    }
    mail::read(LEVEL).saturating_sub(1).min(100)
}
