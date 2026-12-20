// SPDX-License-Identifier: GPL-3.0-only
//! Thin client for the FIRM monitor. No USB state or IRQ code lives here.
use crate::{debug_abi::*, exec, hw};
use core::sync::atomic::{AtomicBool, Ordering};

#[unsafe(link_section = ".bss.d3_private")]
static ACTIVE: AtomicBool = AtomicBool::new(false);

unsafe extern "C" {
    static __d3_l1: u8;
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
    };
    let detach: DetachSd = crate::fs::shutdown;
    let op = if guarded_monitor() {
        INIT_GUARDED
    } else {
        INIT
    };
    // crt0 still masks interrupts. INIT owns the transition to a live timer
    // and may enable IRQs, so do not restore the old mask after it returns.
    let ready = dispatch(op, (&raw const config).addr(), detach as usize) == 1;
    ACTIVE.store(ready, Ordering::Release);
    if ready {
        // Also dim sessions started by an earlier FIRM monitor.
        hw::without_irq(hw::dim_usb);
        if op == INIT {
            log(b"Older USB monitor: I2C identity mappings retained. Update 3dos.firm.\n");
        }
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

pub fn foreground_poll() {
    if active() {
        call(FOREGROUND, 0, 0);
        poll();
    }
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
