// SPDX-License-Identifier: GPL-3.0-only
//! One asynchronous job or preemptible batch on CPU1. FIRM owns the idle loop.
pub use crate::preempt::{Callback, MAX_TASKS, MIN_QUANTUM_US, MIN_STACK, Task, start_preemptive};
use crate::{events, exec, hw, worker::*};
use core::sync::atomic::{AtomicBool, Ordering};

core::arch::global_asm!(include_str!("worker.S"), options(raw));
unsafe extern "C" {
    static mut __d3_mp_l1: [u32; 4096];
    static mut __d3_mp_l2: [u32; 256];
    static __d3_mp_vectors: u8;
    fn __d3_mp_entry();
}

#[unsafe(link_section = ".bss.d3_private")]
static PENDING: AtomicBool = AtomicBool::new(false);

// Map FCRAM, optional AXI scratch, the private CPU interface and worker vectors.
// Slot zero and peripheral ranges stay inaccessible to a compute job.
fn tables(vectors: *const u8) {
    let l1 = &raw mut __d3_mp_l1;
    let l2 = &raw mut __d3_mp_l2;
    let page = vectors.addr() as u32 | hw::PAGE_RO;
    unsafe {
        if (*l1)[0xfff] != 0 {
            // CPU1 has already discarded its TLB at this point.
            if (*l2)[0xf0] != page {
                (*l2)[0xf0] = page;
                hw::clean(l2.addr() + 0xf0 * 4, 4);
            }
            return;
        }
        (*l1)[0x17e] = 0x17e1_0416;
        crate::mmu::map_worker_fcram(&mut *l1);
        (*l2)[0xf0] = page;
        (*l1)[0xfff] = l2.addr() as u32 | 1;
    }
    hw::clean(l1.addr(), 16384);
    hw::clean(l2.addr(), 1024);
}

// Startup checks the handshake with IRQs masked before installing the AXI
// section. Job dispatch can retry a timed-out wake without changing the map.
pub(crate) fn online() -> bool {
    match hw::read32(STATE) {
        ONLINE => return true,
        COLD => (),
        _ => return false,
    }
    signal(1);
    let start = hw::now();
    loop {
        // CPU1 updates the boot record with caches off.
        unsafe { hw::invalidate_lines(STATE, 32) };
        if hw::read32(STATE) == ONLINE {
            return true;
        }
        if hw::elapsed(start, 2_000) {
            return false;
        }
    }
}

/// Dispatch a bounded compute job on core 1. False means no job was issued.
/// # Safety
/// The callback must return, never call the SDK, and use at most 16 KiB of
/// stack. Keep all referenced data alive and synchronize any shared access.
/// A forced handoff can interrupt the callback without running destructors.
#[unsafe(export_name = "d3_mp_start_excore")]
pub unsafe extern "C" fn start_excore(
    core_id: u32,
    callback: Option<Callback>,
    arg0: usize,
    arg1: usize,
) -> bool {
    hw::core0();
    let Some(job) = callback else { return false };
    dispatch(core_id, job, arg0, arg1, &raw const __d3_mp_vectors, || {})
}

pub(crate) fn dispatch(
    core_id: u32,
    job: Callback,
    arg0: usize,
    arg1: usize,
    vectors: *const u8,
    prepare: impl FnOnce(),
) -> bool {
    if core_id != 1 || PENDING.load(Ordering::Acquire) || events::exiting() || exec::busy() {
        return false;
    }
    hw::without_irq(|| {
        if !online() || busy() {
            return false;
        }
        prepare();
        tables(vectors);
        hw::write32(REQUEST + 4, 0);
        hw::write32(REQUEST + 8, job as usize as u32);
        hw::write32(REQUEST + 12, arg0 as u32);
        hw::write32(REQUEST + 16, arg1 as u32);
        PENDING.store(true, Ordering::Release);
        hw::write32(REQUEST, __d3_mp_entry as *const () as u32);
        hw::clean(REQUEST, 32);
        signal(1);
        true
    })
}

/// Check once for a joinable job. A fault also makes a job ready.
/// The result stays pending and the worker owns the output until join.
#[unsafe(export_name = "d3_mp_ready")]
pub extern "C" fn ready(core_id: u32) -> bool {
    hw::core0();
    core_id == 1 && running() && !busy()
}

/// Wait for the submitted job. A missing or faulted job returns false.
/// Output is safe to consume after a successful join.
#[unsafe(export_name = "d3_mp_join_excore")]
pub extern "C" fn join_excore(core_id: u32) -> bool {
    hw::core0();
    if core_id != 1 || !PENDING.load(Ordering::Acquire) {
        return false;
    }
    while busy() {
        core::hint::spin_loop();
    }
    hw::dmb();
    let ok = hw::read32(REQUEST + 4) == 1;
    PENDING.store(false, Ordering::Release);
    ok
}

pub(crate) fn running() -> bool {
    PENDING.load(Ordering::Acquire)
}

pub(crate) fn shutdown() {
    stop();
    PENDING.store(false, Ordering::Release);
}

/// Start the local ARM11 cycle counter at full rate, resetting its value.
/// Inlined in a compute callback or its local fallback, without SDK state.
#[inline(always)]
pub fn begin_worker_cycles() {
    unsafe {
        core::arch::asm!("mcr p15, 0, {}, c15, c12, 0", in(reg) 5u32, options(nostack, preserves_flags));
    }
}

/// Read the local 32-bit counter. Subtract readings with wrapping_sub.
#[inline(always)]
pub fn worker_cycles() -> u32 {
    let cycles;
    unsafe {
        core::arch::asm!("mrc p15, 0, {}, c15, c12, 1", out(reg) cycles, options(nostack, preserves_flags));
    }
    cycles
}
