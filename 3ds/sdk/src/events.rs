// SPDX-License-Identifier: GPL-3.0-only
//! Dispatch foreground events before borrowing input or console state.
use crate::{audio, exec, ffi, fs, hw, panel, power};
use core::sync::atomic::{AtomicBool, Ordering};

type Callback = extern "C" fn();
const CAPACITY: usize = 32;

#[unsafe(link_section = ".bss.d3_private")]
static mut CALLBACKS: [Option<Callback>; CAPACITY] = [None; CAPACITY];
#[unsafe(link_section = ".bss.d3_private")]
static EXITING: AtomicBool = AtomicBool::new(false);
// One physical radio. A platform driver owns it from claim until release.
#[unsafe(link_section = ".bss.d3_private")]
static mut RADIO_STOP: Option<Callback> = None;

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_radio_claim(stop: Option<Callback>) -> i32 {
    hw::core0();
    if stop.is_none() || exiting() || exec::busy() {
        return -1;
    }
    // Core 0 owns the driver. Never call application code from an IRQ.
    if unsafe { RADIO_STOP }.is_some() {
        return -1;
    }
    unsafe { RADIO_STOP = stop };
    0
}

#[unsafe(no_mangle)]
pub(crate) extern "C" fn d3_3ds_radio_release() {
    hw::core0();
    // Consume before calling so explicit release and exit cannot stop twice.
    let stop = unsafe { (&mut *(&raw mut RADIO_STOP)).take() };
    if let Some(stop) = stop {
        stop();
    }
}

pub(crate) fn exiting() -> bool {
    EXITING.load(Ordering::Relaxed)
}

/// Register a core 0 callback for normal return or a power-button shutdown.
/// Up to 32 callbacks run in reverse order, before stdio and SD teardown.
pub fn at_exit(callback: extern "C" fn()) -> bool {
    hw::core0();
    if exiting() {
        return false;
    }
    // Core 0 is the sole owner. The monitor never touches these slots.
    let slots = unsafe { &mut *(&raw mut CALLBACKS) };
    let Some(slot) = slots.iter_mut().find(|slot| slot.is_none()) else {
        return false;
    };
    *slot = Some(callback);
    true
}

#[unsafe(no_mangle)]
extern "C" fn d3_atexit(callback: Option<Callback>) -> i32 {
    hw::core0();
    if callback.is_some_and(at_exit) { 0 } else { -1 }
}

#[unsafe(no_mangle)]
extern "C" fn atexit(callback: Option<Callback>) -> i32 {
    d3_atexit(callback)
}

fn cleanup() -> bool {
    // Take each pointer before running user code. Callbacks may use the
    // filesystem, but cannot register more callbacks or launch another app.
    for i in (0..CAPACITY).rev() {
        let callback = unsafe { CALLBACKS[i].take() };
        if let Some(call) = callback {
            call();
        }
    }
    d3_3ds_radio_release();
    let flushed = ffi::flush_output();
    let detached = fs::finish();
    audio::mute();
    audio::stop_all();
    flushed && detached
}

/// Both input and console loops service POWER without consuming each other's data.
pub(crate) fn process_events() {
    hw::core0();
    if exiting() || exec::busy() {
        return;
    }
    #[cfg(feature = "usb-debug")]
    let exit = crate::debug::foreground_poll();
    check_power();
    #[cfg(feature = "usb-debug")]
    if exit {
        finish(false);
    }
}

fn check_power() {
    hw::without_irq(|| {
        if power::pressed() {
            finish(true);
        }
    });
}

#[unsafe(no_mangle)]
extern "C" fn __d3_exit() -> ! {
    hw::core0();
    // A final POWER check also covers applications with no event loop.
    if !exiting() && !exec::busy() {
        check_power();
    }
    finish(false)
}

fn finish(power_off: bool) -> ! {
    unsafe { core::arch::asm!("cpsid aif", options(nostack)) };
    let first = !EXITING.swap(true, Ordering::Relaxed);
    panel::stop();
    crate::mp::shutdown();
    if power_off {
        #[cfg(feature = "usb-debug")]
        crate::debug::shutdown();
        audio::mute();
        power::shutdown(cleanup);
    }
    // A live monitor snapshots the original stereo addresses before
    // restoring the loader's mono buffers. Preserve that metadata.
    #[cfg(feature = "usb-debug")]
    let monitor = crate::debug::active();
    #[cfg(not(feature = "usb-debug"))]
    let monitor = false;
    if !monitor {
        hw::force_mono();
    }
    if first {
        let clean = cleanup();
        if !clean {
            crate::debug_log(format_args!("File flush or SD teardown failed\n"));
        }
        let focus = ffi::menu_focus();
        if focus[0] != 0 {
            if clean {
                let path = core::ffi::CStr::from_bytes_until_nul(&focus).unwrap();
                let error = exec::resume_menu(path);
                crate::debug_log(format_args!("Menu load failed ({error})\n"));
            }
            if !monitor {
                crate::display::exit_error(clean);
            }
        }
    }
    // The monitor retains the final display and memory until a USB reload.
    hw::finish_caches();
    #[cfg(feature = "usb-debug")]
    crate::debug::fault(5);
    power::wait()
}
