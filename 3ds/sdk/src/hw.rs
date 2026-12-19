// SPDX-License-Identifier: GPL-3.0-only
//! Privileged ARM11 operations used by the single-owner runtime.
use core::arch::asm;
#[path = "../../boot/arm11/hw.rs"]
mod common;
pub use common::*;

#[inline(always)]
pub fn core_id() -> usize {
    let affinity: usize;
    unsafe {
        asm!("mrc p15, 0, {}, c0, c0, 5", out(reg) affinity, options(nostack, preserves_flags))
    };
    affinity & 3
}

#[inline(always)]
pub fn core0() {
    if core_id() != 0 {
        panic!("3DOS hardware API called on a secondary core");
    }
}

/// Keep a device transaction indivisible with respect to monitor entry.
/// The standalone stereo IRQ has its own bus and never accesses SDK state.
#[inline]
pub fn without_irq<T>(op: impl FnOnce() -> T) -> T {
    #[cfg(feature = "usb-debug")]
    let previous: u32;
    #[cfg(feature = "usb-debug")]
    unsafe {
        asm!("mrs {}, cpsr", "cpsid i", out(reg) previous, options(nostack, preserves_flags));
    }
    let result = op();
    #[cfg(feature = "usb-debug")]
    if previous & 0x80 == 0 {
        unsafe { asm!("cpsie i", options(nostack, preserves_flags)) };
    }
    result
}

unsafe extern "C" {
    static __d3_image_start: u8;
    static mut __d3_l1: [u32; 4096];
    static mut __d3_vectors_l2: [u32; 256];
}

pub fn image_base() -> usize {
    (&raw const __d3_image_start).addr()
}

/// Called exactly once with caches off for data and both tables zeroed by 3DOX.
pub unsafe fn enable_mmu(debug: bool) {
    const SECTION: u32 = 2 | (1 << 10) | (1 << 16); // Privileged RW, shared.
    const XN: u32 = 1 << 4;
    const DEVICE: u32 = SECTION | XN | 4;
    const NORMAL_NC: u32 = SECTION | XN | (1 << 12);
    const NORMAL_WB: u32 = SECTION | (1 << 12) | 12;

    let table_ptr = &raw mut __d3_l1;
    let vector_ptr = &raw mut __d3_vectors_l2;
    let l1 = unsafe { &mut *table_ptr };
    let vectors = unsafe { &mut *vector_ptr };
    for (section, entry) in l1.iter_mut().enumerate() {
        let attr = match section {
            0x101..=0x104 | 0x17e => DEVICE,
            0x180..=0x185 => NORMAL_NC,
            0x200..=0x27f => NORMAL_WB,
            _ => continue,
        };
        *entry = (section as u32) << 20 | attr;
    }
    // Standalone exceptions use the current 3DOX. A live USB session
    // uses the FIRM vector page, outside both replaceable images.
    let vectors_base = if debug {
        crate::debug_abi::VECTORS
    } else {
        image_base()
    };
    vectors[0xf0] = vectors_base as u32 | (1 << 10) | (1 << 9) | (1 << 6) | (1 << 4) | 0xe;
    l1[0xfff] = vectors.as_ptr() as u32 | 1;
    dsb();

    // Other cores are parked. Preserve alias access bits and invalidate tags
    // before joining the snoop control unit.
    let scu = read32(MPCORE);
    if scu & 1 == 0 {
        write32(MPCORE + 12, 0xffff);
        write32(MPCORE, scu | 1);
        dsb();
    }
    unsafe {
        asm!(
            "mcr p15, 0, {zero}, c13, c0, 0", // FCSE PID
            "mcr p15, 0, {zero}, c13, c0, 1", // Context ID
            "mcr p15, 0, {zero}, c2, c0, 2",  // TTBCR
            "mcr p15, 0, {ttbr}, c2, c0, 0",  // TTBR0, shared walk
            "mcr p15, 0, {client}, c3, c0, 0",
            "mcr p15, 0, {zero}, c8, c7, 0",  // Invalidate TLB
            "mcr p15, 0, {zero}, c7, c7, 0",  // Invalidate I/D and branch cache
            "mcr p15, 0, {zero}, c7, c10, 4",
            "mrc p15, 0, {tmp}, c1, c0, 1",
            "orr {tmp}, {tmp}, #0x2f",         // SMP, folding and prediction
            "mcr p15, 0, {tmp}, c1, c0, 1",
            "mrc p15, 0, {tmp}, c1, c0, 0",
            "orr {tmp}, {tmp}, {bits}",       // XP, U, V, I, Z, C, M
            "mcr p15, 0, {tmp}, c1, c0, 0",
            "mcr p15, 0, {zero}, c7, c5, 4",
            zero = in(reg) 0u32,
            client = in(reg) 1u32,
            ttbr = in(reg) l1.as_ptr() as u32 | 2,
            bits = in(reg) 0xc0_3805u32,
            tmp = out(reg) _,
            options(nostack, preserves_flags)
        );
    }
}

#[unsafe(no_mangle)]
extern "C" fn __d3_service_irq() {
    crate::service::interrupt();
}
