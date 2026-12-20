// SPDX-License-Identifier: GPL-3.0-only
//! Physical register access and cache operations shared by FIRM and SDK.
use core::arch::asm;
use core::ptr::{read_volatile, write_volatile};

#[inline]
pub fn read8(a: usize) -> u8 {
    unsafe { read_volatile(a as *const u8) }
}
#[inline]
pub fn read16(a: usize) -> u16 {
    unsafe { read_volatile(a as *const u16) }
}
#[inline]
pub fn read32(a: usize) -> u32 {
    unsafe { read_volatile(a as *const u32) }
}
#[inline]
pub fn write8(a: usize, v: u8) {
    unsafe { write_volatile(a as *mut u8, v) }
}
#[inline]
pub fn write16(a: usize, v: u16) {
    unsafe { write_volatile(a as *mut u16, v) }
}
#[inline]
pub fn write32(a: usize, v: u32) {
    unsafe { write_volatile(a as *mut u32, v) }
}

// These also serve as compiler barriers. ARMv6 uses CP15 for DMB and DSB.
#[inline(always)]
pub fn dmb() {
    unsafe { asm!("mcr p15, 0, {}, c7, c10, 5", in(reg) 0u32, options(nostack, preserves_flags)) };
}

#[inline(always)]
pub fn dsb() {
    unsafe { asm!("mcr p15, 0, {}, c7, c10, 4", in(reg) 0u32, options(nostack, preserves_flags)) };
}

#[inline(always)]
pub fn core_id() -> usize {
    let affinity: usize;
    unsafe {
        asm!("mrc p15, 0, {}, c0, c0, 5", out(reg) affinity, options(nostack, preserves_flags))
    };
    affinity & 3
}

/// A short critical section on the calling CPU. The closure must stay in
/// the same CPU mode and leave IRQ and FIQ masked. May nest, including in IRQ.
#[inline(always)]
pub fn with_interrupts_masked<T>(op: impl FnOnce() -> T) -> T {
    let saved: u32;
    unsafe {
        asm!("mrs {}, cpsr", "cpsid if", out(reg) saved, options(nostack, preserves_flags));
    }
    let result = op();
    unsafe {
        asm!("msr cpsr_c, {}", in(reg) saved, options(nostack, preserves_flags));
    }
    result
}

// Domains are per CPU. Only the I2C driver may enable Domain 1 or 2.
// The descriptors stay fixed, so changing the DACR needs no TLB invalidation.
#[inline(always)]
pub fn domain_zero_only() {
    unsafe {
        asm!(
            "mcr p15, 0, {v}, c3, c0, 0",
            "mcr p15, 0, {v}, c7, c5, 4",
            v = in(reg) 1u32, options(nostack, preserves_flags)
        );
    }
}

pub const MPCORE: usize = 0x17e0_0000;
pub const PL310: usize = 0x17e1_0000;
pub const SOC_MODE: usize = 0x1014_1300;
pub const LGR_CONTROL: usize = 0x1014_1304;
const TIMER: usize = MPCORE + 0x600;

pub fn is_lgr2() -> bool {
    read16(0x1014_0ffc) & 7 == 7
}

pub fn fast_clock() -> bool {
    is_lgr2() && read16(SOC_MODE) & 7 == 5
}

pub fn has_pl310() -> bool {
    fast_clock() && read16(LGR_CONTROL) & 0x100 != 0 && read32(PL310) & 0xff00_03c0 == 0x4100_00c0
}

pub fn l2_enabled() -> bool {
    has_pl310() && read32(PL310 + 0x100) & 1 != 0
}

fn wait_l2(offset: usize, mask: u32) {
    for _ in 0..2_000_000 {
        if read32(PL310 + offset) & mask == 0 {
            return;
        }
    }
    panic!("PL310 maintenance timeout");
}

fn sync_l2() {
    write32(PL310 + 0x730, 0);
    wait_l2(0x730, 1);
    dsb();
}

fn l2_all(operation: usize) {
    // The PL310 rejects a second operation during background way maintenance.
    // In particular, a debugger IRQ must not start a clean or reset here.
    with_interrupts_masked(|| {
        let ways = if read32(PL310 + 0x104) & (1 << 16) != 0 {
            0xffff
        } else {
            0xff
        };
        write32(PL310 + operation, ways);
        wait_l2(operation, ways);
        sync_l2();
    });
}

/// Only call with the MMU and L1 off, before consuming a new image.
/// Stale data from an abandoned debug session must never be written back
/// over bytes that the loader has already replaced through uncached stores.
pub fn discard_l2() {
    if l2_enabled() {
        l2_all(0x77c);
        write32(PL310 + 0x100, 0);
        dsb();
    }
}

#[allow(dead_code)]
pub fn start_l2() {
    if has_pl310() {
        if read32(PL310 + 0x100) & 1 != 0 {
            discard_l2();
        } else {
            l2_all(0x77c);
        }
        write32(PL310 + 0x100, 1);
        dsb();
    }
}

fn clean_l1() {
    unsafe { asm!("mcr p15, 0, {}, c7, c10, 0", in(reg) 0u32, options(nostack, preserves_flags)) };
    dsb();
}

/// Publish the live runtime, including the next executable, argument block
/// and monitor state. The caller keeps IRQs masked through the transition.
pub fn finish_caches() {
    clean_l1();
    if l2_enabled() {
        l2_all(0x7fc); // Clean and invalidate all ways, then drain the buffer.
        write32(PL310 + 0x100, 0);
        dsb();
    }
}

/// Publish CPU writes before a noncoherent reader (CSND, debugger or DMA).
pub fn clean(start: usize, bytes: usize) {
    if bytes == 0 {
        return;
    }
    let end = start + bytes;
    let line = start & !31;
    if bytes >= 16 * 1024 {
        clean_l1();
    } else {
        for p in (line..end).step_by(32) {
            unsafe {
                asm!("mcr p15, 0, {}, c7, c10, 1", in(reg) p, options(nostack, preserves_flags))
            };
        }
        dsb();
    }
    if l2_enabled() {
        if bytes >= 2 * 1024 * 1024 {
            l2_all(0x7bc);
        } else {
            for p in (line..end).step_by(32) {
                write32(PL310 + 0x7b0, p as u32);
            }
            sync_l2();
        }
    }
}

pub const SECTION_RW: u32 = 0x1140e; // Shared write-back, privileged RW.
pub const SECTION_RO: u32 = SECTION_RW | (1 << 15); // APX, AP = 01.
pub const PAGE_RW: u32 = 0x45e; // Same memory attributes on the 4 KiB boundary pages.
pub const PAGE_RO: u32 = PAGE_RW | (1 << 9);

/// Publish changed descriptors with interrupts masked and CPU1 idle.
/// Invalidate core 0 permissions. CPU1 flushes its TLB at every job entry.
pub fn publish_mappings(address: usize, bytes: usize) {
    clean(address, bytes);
    unsafe {
        asm!(
            "mcr p15, 0, {v}, c8, c7, 0",
            "mcr p15, 0, {v}, c7, c10, 4",
            "mcr p15, 0, {v}, c7, c5, 4",
            v = in(reg) 0u32, options(nostack, preserves_flags)
        );
    }
}

/// Discard full, clean cache lines after a noncoherent writer has taken
/// ownership. The caller must have published all CPU writes before that.
#[allow(dead_code)]
pub unsafe fn invalidate_lines(start: usize, bytes: usize) {
    debug_assert_eq!((start | bytes) & 31, 0);
    let lines = (start..start + bytes).step_by(32);
    if l2_enabled() {
        for p in lines.clone() {
            write32(PL310 + 0x770, p as u32);
        }
        sync_l2();
    }
    for p in lines {
        unsafe { asm!("mcr p15, 0, {}, c7, c6, 1", in(reg) p, options(nostack, preserves_flags)) };
    }
    dsb();
}

use core::sync::atomic::{AtomicBool, AtomicU32, Ordering};

// The MPCore timer input follows the CPU at half rate. A divider of 402
// would exceed eight bits. Count twice per us at 804 MHz and extend the
// 31-bit microsecond counter in software on core 0.
static DOUBLE_RATE: AtomicBool = AtomicBool::new(false);
static PREVIOUS: AtomicU32 = AtomicU32::new(0);

pub fn timer_config() -> (u32, u32) {
    if fast_clock() { (200, 2) } else { (133, 1) }
}

pub fn adopt_timer() {
    DOUBLE_RATE.store(fast_clock(), Ordering::Relaxed);
    PREVIOUS.store(0, Ordering::Relaxed);
}

pub fn start_timer() {
    let (divider, _) = timer_config();
    write32(TIMER + 8, 0);
    write32(TIMER + 12, 1);
    write32(TIMER, u32::MAX);
    write32(TIMER + 8, (divider << 8) | 3);
    adopt_timer();
}

#[allow(dead_code)]
pub fn timer_running() -> bool {
    read32(TIMER + 8) & 1 != 0
}

pub fn stop_timer() {
    write32(TIMER + 8, 0);
    write32(TIMER + 12, 1);
}

#[inline]
pub fn raw_ticks() -> u32 {
    !read32(TIMER + 4)
}

#[inline]
pub fn ticks_for_us(us: u32) -> u32 {
    us << u32::from(DOUBLE_RATE.load(Ordering::Relaxed))
}

#[inline]
pub fn now() -> u32 {
    let ticks = raw_ticks();
    if !DOUBLE_RATE.load(Ordering::Relaxed) {
        return ticks;
    }
    // The FIRM IRQ monitor and foreground SDK have independent clocks.
    let previous = PREVIOUS.load(Ordering::Relaxed);
    let next = previous.wrapping_add((ticks >> 1).wrapping_sub(previous) & 0x7fff_ffff);
    PREVIOUS.store(next, Ordering::Relaxed);
    next
}

#[inline]
pub fn elapsed(start: u32, us: u32) -> bool {
    now().wrapping_sub(start) >= us
}

pub fn delay(us: u32) {
    let start = now();
    while !elapsed(start, us) {}
}

#[path = "backlight.rs"]
pub mod backlight;
#[allow(unused_imports)]
pub use backlight::{brightness, dim_usb, set_brightness};

/// Switch only mode-specific PDC0 timing fields. Never stop a running scanout DMA.
/// The panel scans columns. Wide and stereo consume 800 physical columns.
pub fn top_timing(wide: bool, stereo: bool) {
    const PORT: usize = 0x1040_0400;
    let full = wide || stereo;
    let end = if full { 802u32 } else { 402 };
    backlight::disable_barrier();
    write32(PORT + 0x24, if full { 827 } else { 413 });
    for offset in [0x2c, 0x30, 0x34] {
        write32(PORT + offset, end);
    }
    write32(PORT + 0x40, ((end + 4) << 16) | end);
    write32(PORT + 0x5c, (240 << 16) | if wide { 800 } else { 400 });
    write32(PORT + 0x64, (end << 16) | 2);
    dsb();
}

const GICC: usize = 0x17e0_0100;
const GICD: usize = 0x17e0_1000;
const AUX_TIMER: usize = 0x17e0_0620;
const TIMER_IRQ: u32 = 30;
pub const SERVICE_PERIOD_US: u32 = 10_000;

/// Use the second private counter only in ordinary timer mode. Its single
/// owner is either the monitor or a standalone New 3DS stereo application.
/// The caller must set up the IRQ vector and unmask interrupts separately.
pub fn start_aux_timer() -> bool {
    if read32(AUX_TIMER + 8) & 9 != 0 {
        return false;
    }
    write32(GICC, 0);
    write32(GICD, 0);
    for i in 0..4 {
        write32(GICD + 0x180 + 4 * i, u32::MAX);
        write32(GICD + 0x280 + 4 * i, u32::MAX);
    }
    let priority = GICD + 0x400 + 28;
    write32(priority, read32(priority) & !0x00ff_0000);
    write32(GICC + 4, 0x10);
    write32(GICC + 8, 3);
    write32(GICD + 0x100, 1 << TIMER_IRQ);
    write32(GICD, 1);
    write32(GICC, 1);
    write32(AUX_TIMER + 12, 1);
    let (divider, scale) = timer_config();
    write32(AUX_TIMER, SERVICE_PERIOD_US * scale);
    write32(AUX_TIMER + 8, (divider << 8) | 7);
    dsb();
    true
}

pub fn stop_aux_timer() {
    write32(AUX_TIMER + 8, 0);
    write32(AUX_TIMER + 12, 1);
    write32(GICD + 0x180, 1 << TIMER_IRQ);
    write32(GICD + 0x280, 1 << TIMER_IRQ);
    write32(GICC, 0);
    // The distributor is shared. A standalone 3D to 2D switch must
    // leave a just-issued wakeup deliverable on CPU1.
    if !crate::worker::busy() {
        write32(GICD, 0);
    }
    dsb();
}

pub fn acknowledge_aux_timer() -> bool {
    let token = read32(GICC + 12);
    let id = token & 0x3ff;
    if id == TIMER_IRQ {
        write32(AUX_TIMER + 12, 1);
        dsb();
    }
    if id < 1020 {
        write32(GICC + 16, token);
    }
    id == TIMER_IRQ
}

/// Leave LCD0 scanning its left page in ordinary 400-column 2D. This
/// path must also work when the interrupted video state cannot be borrowed.
pub fn force_mono() {
    const TOP: usize = 0x1040_0400;
    top_timing(false, false);
    write32(TOP + 0x94, read32(TOP + 0x68));
    write32(TOP + 0x98, read32(TOP + 0x6c));
    write32(TOP + 0x70, (read32(TOP + 0x70) & !0x60) | 0x40);
    dsb();
}
