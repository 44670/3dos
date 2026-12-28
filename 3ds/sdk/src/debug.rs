// SPDX-License-Identifier: GPL-3.0-only
//! Thin client for the FIRM monitor. No USB state or IRQ code lives here.
use crate::{debug_abi::*, exec, hw};
use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};

#[unsafe(link_section = ".bss.d3_private")]
static ACTIVE: AtomicBool = AtomicBool::new(false);

#[unsafe(link_section = ".bss.d3_private")]
static PROGRESS: Progress = Progress {
    thread: AtomicU32::new(0),
    input: AtomicU32::new(0),
    yielded: AtomicU32::new(0),
    network: AtomicU32::new(0),
};

fn profiling() -> bool {
    PROGRESS.thread.load(Ordering::Relaxed) != 0
}

pub fn input(now: Option<u32>) {
    if !profiling() {
        return;
    }
    // Zero means unseen. Keep the common path local to the SDK.
    let stamp = now.unwrap_or_else(hw::now) | 1;
    let previous = PROGRESS.input.load(Ordering::Relaxed);
    if previous != 0 && stamp.wrapping_sub(previous) >= PROFILE_STALL_US {
        // A gap can end between two ticks, or entirely under an IRQ mask.
        // Publish the new stamp and close the interval as one operation.
        hw::without_irq(|| {
            PROGRESS.input.store(stamp, Ordering::Relaxed);
            dispatch(PROFILE_INPUT_GAP, previous as usize, stamp as usize);
        });
    } else {
        PROGRESS.input.store(stamp, Ordering::Relaxed);
    }
}

pub fn scheduled(thread: u32, now: u32) {
    if profiling() {
        PROGRESS.thread.store(thread, Ordering::Relaxed);
        PROGRESS.yielded.store(now | 1, Ordering::Relaxed);
    }
}

// Link this wrapper only for debug Wi-Fi clients. It also works with the
// prebuilt radio archive, which is identical in both SDK configurations.
#[unsafe(no_mangle)]
unsafe extern "C" fn __wrap_d3_net_poll(fds: *mut core::ffi::c_void, count: i32, ms: i32) -> i32 {
    unsafe extern "C" {
        fn __real_d3_net_poll(fds: *mut core::ffi::c_void, count: i32, ms: i32) -> i32;
    }
    hw::core0();
    if profiling() {
        PROGRESS.network.store(hw::now() | 1, Ordering::Relaxed);
    }
    unsafe { __real_d3_net_poll(fds, count, ms) }
}

unsafe extern "C" {
    static __d3_l1: u8;
    static __d3_rom_end: u8;
    static __d3_private_end: u8;
}

pub fn active() -> bool {
    ACTIVE.load(Ordering::Acquire)
}

fn dispatch(operation: u32, data: usize, len: usize) -> i32 {
    type Dispatch = unsafe extern "C" fn(u32, usize, usize) -> i32;
    // A live monitor or the explicit SD menu capability selects this table.
    let dispatch = unsafe { core::mem::transmute::<usize, Dispatch>(GATE as usize) };
    unsafe { dispatch(operation, data, len) }
}

fn call(operation: u32, data: usize, len: usize) -> i32 {
    hw::without_irq(|| dispatch(operation, data, len))
}

pub fn enter_usb() -> i32 {
    call(ENTER_USB, 0, 0)
}

pub fn init(gate: u32, size: u32, crc: u32) {
    if gate != GATE {
        return;
    }
    let config = Init {
        base: hw::image_base(),
        size,
        crc,
        private_start: (&raw const __d3_l1).addr(),
        private_end: (&raw const __d3_private_end).addr(),
        sd_busy: &raw const exec::SD_BUSY,
        readonly_end: crate::mmu::readonly_end(),
        patch_end: (&raw const __d3_rom_end).addr(),
    };
    let detach: DetachSd = crate::fs::shutdown;
    // crt0 still masks interrupts. INIT owns the transition to a live timer
    // and may enable IRQs, so do not restore the old mask after it returns.
    let ready = dispatch(INIT, (&raw const config).addr(), detach as usize) == 1;
    ACTIVE.store(ready, Ordering::Release);
    if ready {
        hw::without_irq(|| {
            hw::dim_usb();
            if dispatch(
                PROFILE_BIND,
                (&raw const PROGRESS).addr(),
                PROFILE_VERSION as usize,
            ) == 1
            {
                PROGRESS.thread.store(1, Ordering::Relaxed);
            }
        });
    }
}

pub fn log(bytes: &[u8]) {
    if active() {
        call(LOG, bytes.as_ptr().addr(), bytes.len());
    }
}

pub fn readline(dest: &mut [u8]) -> i32 {
    call(READ_LINE, dest.as_mut_ptr().addr(), dest.len())
}

pub fn poll() {
    if active() {
        // The second ARM branch saves the cooperative caller's registers.
        let poll =
            unsafe { core::mem::transmute::<usize, unsafe extern "C" fn()>(GATE as usize + 4) };
        unsafe { poll() };
    }
}

pub fn foreground_poll() -> bool {
    if active() {
        let exit = call(FOREGROUND, 0, 0) == 1;
        poll();
        return exit;
    }
    false
}

pub fn handoff_entry(local_io: bool) -> Option<u32> {
    if !active() {
        return Some(0);
    }
    (call(CAN_SWITCH, local_io as usize, 0) == 1).then_some(GATE)
}

pub fn shutdown() {
    if active() {
        call(SHUTDOWN, 0, 0);
        ACTIVE.store(false, Ordering::Release);
    }
}

pub fn fault(cause: u32) {
    if active() {
        call(FAULT, cause as usize, 0);
    }
}

pub fn barrier(action: usize) -> i32 {
    call(BARRIER, action, 0)
}

pub fn set_barrier_position(position: u32) -> bool {
    call(BARRIER, BARRIER_SET_POSITION, position as usize) == 1
}
