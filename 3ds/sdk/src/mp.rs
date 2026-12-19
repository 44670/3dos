// SPDX-License-Identifier: GPL-3.0-only
//! One asynchronous compute job on CPU1. The boot monitor owns its idle loop.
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

pub type Callback = unsafe extern "C" fn(usize, usize);

// Map FCRAM, optional AXI scratch, the private CPU interface and worker vectors.
// Slot zero and peripheral ranges stay inaccessible to a compute job.
fn tables() {
    let l1 = &raw mut __d3_mp_l1;
    let l2 = &raw mut __d3_mp_l2;
    let axi = crate::mmu::axi_table();
    unsafe {
        if (*l1)[0xfff] != 0 {
            if (*l1)[0x1ff] != axi {
                (*l1)[0x1ff] = axi;
                hw::clean((&raw const (*l1)[0x1ff]).addr(), 4);
            }
            return;
        }
        (*l1)[0x1ff] = axi;
        (*l1)[0x17e] = 0x17e1_0416;
        for section in 0x200..0x280 {
            (*l1)[section] = (section as u32) << 20 | 0x1140e;
        }
        (*l2)[0xf0] = (&raw const __d3_mp_vectors).addr() as u32 | 0x65e;
        (*l1)[0xfff] = l2.addr() as u32 | 1;
    }
    hw::clean(l1.addr(), 16384);
    hw::clean(l2.addr(), 1024);
}

fn online() -> bool {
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
    if core_id != 1 || PENDING.load(Ordering::Acquire) || events::exiting() || exec::busy() {
        return false;
    }
    hw::without_irq(|| {
        if !online() || busy() {
            return false;
        }
        tables();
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
