// SPDX-License-Identifier: GPL-3.0-only
//! Core 0 background work on PPI 30. Change the request mask with IRQs masked.
//! Only the active vector owner (standalone SDK or USB monitor) runs this code.
use crate::{barrier, hw};
use core::sync::atomic::{AtomicU32, Ordering::Relaxed};

pub const USB: u32 = 1;
const BARRIER: u32 = 2;
static REQUESTS: AtomicU32 = AtomicU32::new(0);

pub fn requested(task: u32) -> bool {
    REQUESTS.load(Relaxed) & task != 0
}

pub fn enable(task: u32) -> bool {
    let requests = REQUESTS.load(Relaxed);
    if requests == 0 && !hw::start_aux_timer() {
        return false;
    }
    REQUESTS.store(requests | task, Relaxed);
    true
}

pub fn disable(task: u32) {
    let requests = REQUESTS.load(Relaxed);
    REQUESTS.store(requests & !task, Relaxed);
    if requests != 0 && requests & !task == 0 {
        hw::stop_aux_timer();
    }
}

pub fn start_barrier() -> bool {
    if requested(BARRIER) || !enable(BARRIER) {
        return false;
    }
    if !barrier::start() {
        disable(BARRIER);
        return false;
    }
    true
}

pub fn stop_barrier() {
    barrier::stop();
    disable(BARRIER);
}

/// Handle the timing-sensitive output first. Only a live monitor has a
/// saved foreground frame and can proceed to service USB.
pub fn interrupt() -> bool {
    if !hw::acknowledge_aux_timer() {
        return false;
    }
    let requests = REQUESTS.load(Relaxed);
    if requests & BARRIER != 0 {
        barrier::tick();
    }
    requests & USB != 0
}
