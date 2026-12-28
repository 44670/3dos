// SPDX-License-Identifier: GPL-3.0-only
//! 3DOS application runtime. The ARM library is linked into each 3DOX file.
#![cfg_attr(target_arch = "arm", no_std)]
#![cfg(any(target_arch = "arm", test))]

mod audio;
mod extra;
#[cfg(target_arch = "arm")]
mod font;
mod input;
pub mod pixel_font;
mod preempt;
mod sticks;
pub mod thread;
#[cfg(target_arch = "arm")]
pub use three_dos_core::{Finger, Gamepad, Input, Touch, abxy, button, button_edges, capability};

mod rotate;
pub mod rtc;

#[cfg(target_arch = "arm")]
#[path = "../../boot/arm11/barrier.rs"]
mod barrier;
#[cfg(target_arch = "arm")]
mod codec;
#[cfg(all(target_arch = "arm", feature = "usb-debug"))]
mod debug;
#[cfg(target_arch = "arm")]
#[path = "../../boot/arm11/debug_abi.rs"]
#[cfg_attr(not(feature = "usb-debug"), allow(dead_code))]
mod debug_abi;
#[cfg(target_arch = "arm")]
#[path = "../../boot/arm11/display.rs"]
#[allow(dead_code)]
mod display;
#[cfg(target_arch = "arm")]
mod events;
#[cfg(target_arch = "arm")]
mod exec;
#[cfg(target_arch = "arm")]
mod ffi;
#[cfg(target_arch = "arm")]
pub mod fs;
#[cfg(target_arch = "arm")]
pub mod gpu;
#[cfg(target_arch = "arm")]
mod hw;
#[cfg(target_arch = "arm")]
#[path = "../../boot/arm11/i2c.rs"]
mod i2c;
#[cfg(test)]
#[path = "../../boot/arm11/i2c_policy.rs"]
mod i2c_policy;
#[path = "../../boot/arm11/image.rs"]
#[allow(dead_code)]
mod image;
#[cfg(target_arch = "arm")]
#[path = "../../boot/mail.rs"]
#[allow(dead_code)]
mod mail;
#[cfg(target_arch = "arm")]
pub mod mmu;
#[cfg(target_arch = "arm")]
pub mod mp;
#[cfg(target_arch = "arm")]
mod panel;
#[cfg(target_arch = "arm")]
mod performance;
#[cfg(target_arch = "arm")]
#[path = "../../boot/arm11/power.rs"]
#[allow(dead_code)]
mod power;
#[cfg(target_arch = "arm")]
mod resfs;
#[cfg(target_arch = "arm")]
#[path = "../../boot/arm11/service.rs"]
mod service;
#[cfg(target_arch = "arm")]
#[path = "../../boot/arm11/tmio.rs"]
mod tmio;
#[cfg(target_arch = "arm")]
pub mod video;
#[cfg(target_arch = "arm")]
#[path = "../../boot/arm11/worker.rs"]
mod worker;

#[cfg(target_arch = "arm")]
pub use events::at_exit;
#[cfg(target_arch = "arm")]
pub use ffi::d3_3ds_enable_new3ds_inputs as enable_new3ds_inputs;
#[cfg(target_arch = "arm")]
pub use ffi::d3_3ds_load_stick_calibration as load_stick_calibration;
#[cfg(target_arch = "arm")]
pub use ffi::d3_3ds_peek_buttons as peek_buttons;
#[cfg(target_arch = "arm")]
pub use ffi::d3_process_events_and_scan_input as process_events_and_scan_input;
#[cfg(target_arch = "arm")]
pub use performance::{CpuMode, cpu_hz, set_cpu_mode};

#[cfg(all(target_arch = "arm", feature = "usb-debug"))]
pub use ffi::usb_image_size;

/// Extend a CRC-32 using the same convention as the 3DOX loader. Start with zero.
#[cfg(target_arch = "arm")]
pub fn crc32(previous: u32, bytes: &[u8]) -> u32 {
    hw::core0();
    image::crc32(previous, bytes)
}

#[cfg(target_arch = "arm")]
#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    use core::sync::atomic::{AtomicU32, Ordering};
    #[unsafe(no_mangle)]
    static D3_PANIC: [AtomicU32; 4] = [const { AtomicU32::new(0) }; 4];

    hw::domain_zero_only();
    let core = hw::core_id();
    D3_PANIC[core].store(1, Ordering::Release);
    if core == 1 && mp::running() {
        // A worker-side SDK misuse fails this job through its private vectors.
        unsafe { core::arch::asm!("udf #1", options(noreturn)) };
    }
    if core == 0 {
        panel::__d3_panel_fault();
        audio::mute();
        // Magenta indicates a runtime panic. Red is a CPU exception in crt0.
        hw::write32(0x1020_2204, 0x01b0_00d0);
        hw::write32(0x1020_2a04, 0x01b0_00d0);
        #[cfg(feature = "usb-debug")]
        debug::fault(4);
    }
    hw::dsb();
    loop {
        unsafe { core::arch::asm!("wfi", options(nostack)) };
    }
}

#[cfg(test)]
mod tests;

/// Wrapping microseconds on core 0. Use wrapping_sub for elapsed time.
#[cfg(target_arch = "arm")]
pub fn time_us() -> u32 {
    hw::core0();
    hw::now()
}

/// Publish an FCRAM slice to a noncoherent hardware reader. Leave cache
/// lines valid for subsequent CPU use. VRAM is already non-cacheable.
#[cfg(target_arch = "arm")]
pub fn clean_data_cache<T>(data: &[T]) -> bool {
    ffi::d3_3ds_clean_data_cache(data.as_ptr().cast(), core::mem::size_of_val(data))
}

/// Format a message directly into the USB debug log without a heap or libc.
#[cfg(target_arch = "arm")]
pub fn debug_log(_args: core::fmt::Arguments<'_>) {
    hw::core0();
    #[cfg(feature = "usb-debug")]
    if debug::active() {
        struct Log;
        impl core::fmt::Write for Log {
            fn write_str(&mut self, text: &str) -> core::fmt::Result {
                for bytes in text.as_bytes().chunks(256) {
                    debug::log(bytes);
                }
                Ok(())
            }
        }
        let _ = core::fmt::write(&mut Log, _args);
    }
}

/// Set both backlights to a perceptual level from 0 to 100. Zero stays lit.
/// Values above 100 leave both displays unchanged.
#[cfg(target_arch = "arm")]
pub fn set_brightness(percent: u32) -> bool {
    hw::core0();
    hw::without_irq(|| hw::set_brightness(percent))
}

/// Return the requested level, or zero when USB has dimmed the screens or both are off.
#[cfg(target_arch = "arm")]
pub fn brightness() -> u32 {
    hw::core0();
    hw::without_irq(hw::brightness)
}

/// Process foreground events and read at most one UTF-8 command without sampling input.
#[cfg(target_arch = "arm")]
pub fn debug_readline(buffer: &mut [u8; 65]) -> Option<&str> {
    let count = ffi::d3_debug_readline(buffer.as_mut_ptr().cast(), buffer.len() as u32);
    if count <= 0 {
        return None;
    }
    core::str::from_utf8(&buffer[..count as usize]).ok()
}

/// Check the foreground owner before entering an application allocator.
#[cfg(target_arch = "arm")]
#[inline]
pub fn require_core0() {
    hw::core0()
}
