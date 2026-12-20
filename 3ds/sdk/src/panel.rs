// SPDX-License-Identifier: GPL-3.0-only
//! Probe lazily for wide output, stereo or the physical depth slider.
use crate::{
    barrier, hw,
    i2c::{self, Key},
    service,
};
#[cfg(feature = "usb-debug")]
use crate::{debug, debug_abi::*};
use core::arch::asm;

#[derive(Clone, Copy, PartialEq)]
pub enum Panel {
    Old,
    New,
    Mono,
}

pub fn probe() -> Option<Panel> {
    // Use the model byte in MCU raw state. The SoC alone cannot distinguish
    // a New 2DS XL from the New 3DS models with an expander.
    let bytes = i2c::read::<19>(Key::PANEL, 0x7f)?;
    match bytes[9] {
        0 | 1 => Some(Panel::Old),
        2 | 4 => Some(Panel::New),
        3 | 5 => Some(Panel::Mono),
        _ => None,
    }
}

pub fn slider() -> Option<u8> {
    // MCU 0x08 is a raw ADC byte. Read it only on request, in the foreground.
    i2c::read::<1>(Key::PANEL, 0x08).map(|v| v[0])
}

fn start() -> bool {
    #[cfg(feature = "usb-debug")]
    if debug::active() {
        return debug::barrier(BARRIER_START) == 1;
    }
    if !service::start_barrier() {
        return false;
    }
    unsafe { asm!("cpsie i", options(nostack, preserves_flags)) };
    true
}

fn status() -> i32 {
    #[cfg(feature = "usb-debug")]
    if debug::active() {
        return debug::barrier(BARRIER_STATUS);
    }
    barrier::status()
}

pub fn enable(panel: Panel) -> bool {
    if panel == Panel::Mono {
        return false;
    }
    // PWM for the top LCD is common to both families.
    hw::write32(0x1020_2004, 0x0a39_0a39);
    hw::write32(0x1020_2000, 0x0001_0001);
    hw::dsb();
    if panel == Panel::Old {
        hw::backlight::refresh_top();
        return true;
    }
    if start() {
        // Verify real interrupt delivery while the top screen is blank.
        // A bounded wait also covers stale monitors and masked interrupts.
        let began = hw::now();
        loop {
            match status() {
                1 => {
                    hw::backlight::refresh_top();
                    return true;
                }
                0 if !hw::elapsed(began, 3 * hw::SERVICE_PERIOD_US) => continue,
                _ => break,
            }
        }
    }
    stop();
    false
}

pub fn failed() -> bool {
    status() < 0
}

pub fn set_position(position: u32) -> bool {
    #[cfg(feature = "usb-debug")]
    if debug::active() {
        return debug::set_barrier_position(position);
    }
    barrier::set_position(position)
}

pub fn stop() {
    hw::backlight::disable_barrier();
    #[cfg(feature = "usb-debug")]
    if debug::active() {
        debug::barrier(BARRIER_STOP);
        return;
    }
    if barrier::owned() {
        // Standalone applications start with IRQs masked. Restore that
        // state and release PPI 30 only if this SDK acquired it.
        unsafe { asm!("cpsid i", options(nostack, preserves_flags)) };
        service::stop_barrier();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn __d3_panel_fault() {
    unsafe { asm!("cpsid aif", options(nostack, preserves_flags)) };
    crate::mp::shutdown();
    stop();
    hw::force_mono();
}
