// SPDX-License-Identifier: GPL-3.0-only
//! Retail LGR2 clock and L2 control on core 0.
use crate::hw::*;
use core::arch::asm;

const CPU_IF: usize = MPCORE + 0x100;
const DIST: usize = MPCORE + 0x1000;
const TIMER: usize = MPCORE + 0x600;
const AUX: usize = TIMER + 0x20;
const CLOCK_IRQ: u32 = 1 << (88 - 64);
const TIMER_IRQ: u32 = 1 << 29;
const ACK: u16 = 1 << 15;
const GPU_N3DS: usize = 0x1014_0400;

#[repr(u32)]
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum CpuMode {
    /// 268 MHz, L2 off. On New hardware the memory extensions stay powered.
    Old = 0,
    /// 804 MHz with L2 on retail New hardware.
    New = 1,
}

/// Nominal cycles per second for the active ARM11 profile.
#[unsafe(export_name = "d3_3ds_cpu_hz")]
pub extern "C" fn cpu_hz() -> u32 {
    core0();
    const BASE_HZ: u32 = 268_111_856;
    if fast_clock() { 3 * BASE_HZ } else { BASE_HZ }
}

// All powered cores must be idle. Mask IRQs in CPSR but leave the
// acknowledgement and the deadline visible to WFI.
fn handshake(target: u16, deadline: usize) -> bool {
    write16(SOC_MODE, target);
    let mut reply = 0;
    for _ in 0..32 {
        dsb();
        unsafe { asm!("wfi", options(nostack)) };
        reply = read16(SOC_MODE);
        if reply & ACK != 0 || read32(deadline + 12) & 1 != 0 {
            break;
        }
    }
    let success = reply & (ACK | 7) == (ACK | target);
    if reply & ACK != 0 {
        write16(SOC_MODE, reply);
    }
    success
}

/// The clock transition requires WFI on all powered cores. Luma leaves core
/// 1 parked in boot ROM. Leave the reset and power controls of cores 2/3 alone.
fn request_clock() -> bool {
    let original = read16(SOC_MODE);
    let control = read16(LGR_CONTROL);
    if original & 7 == 5 {
        return true;
    }
    if original & 7 > 1 || read32(MPCORE + 8) & 0xf0 != 0xf0 {
        return false;
    }

    // IRQs stay masked in CPSR. Only the SoC acknowledgement and a 50 ms
    // private timer deadline can wake this WFI. No application IRQs exist yet.
    write32(CPU_IF, 0);
    write32(DIST, 0);
    for bank in 0..4 {
        write32(DIST + 0x180 + bank * 4, u32::MAX);
    }
    write16(SOC_MODE, original);
    write32(TIMER + 8, 0);
    write32(TIMER + 12, 1);
    write32(DIST + 0x280, TIMER_IRQ);
    write32(DIST + 0x288, CLOCK_IRQ);
    write32(DIST + 0x41c, 0);
    write32(DIST + 0x458, 0);
    write32(DIST + 0x858, 1);
    write32(DIST + 0x100, TIMER_IRQ);
    write32(DIST + 0x108, CLOCK_IRQ);
    write32(CPU_IF + 4, 0xf0);
    write32(CPU_IF + 8, 3);
    write32(DIST, 1);
    write32(CPU_IF, 1);
    write32(TIMER, 50_000);
    write32(TIMER + 8, (133 << 8) | 5);

    write16(LGR_CONTROL, control | 0x101);
    dsb();
    // Allow the LGR memory and PL310 clocks to stabilize.
    unsafe {
        asm!("2: subs {0}, {0}, #1", "bne 2b", inout(reg) 512u32 => _, options(nostack));
    }
    let success = handshake(5, TIMER);
    if success {
        write8(GPU_N3DS, read8(GPU_N3DS) | 3);
    } else {
        write16(SOC_MODE, original & 7);
        write16(LGR_CONTROL, control);
    }
    write32(TIMER + 8, 0);
    write32(TIMER + 12, 1);
    write32(DIST + 0x180, TIMER_IRQ);
    write32(DIST + 0x188, CLOCK_IRQ);
    write32(DIST + 0x280, TIMER_IRQ);
    write32(DIST + 0x288, CLOCK_IRQ);
    write32(CPU_IF, 0);
    write32(DIST, 0);
    dsb();
    success
}

pub fn init() {
    if is_lgr2() && request_clock() {
        start_l2();
    }
}

// Preserve the free-running counter. Both 804 / 2 / 201 and 268 / 2 / 67
// give the same tick rate, including for the separately linked USB monitor.
// The auxiliary timer bounds WFI even when the game has no IRQ services.
fn switch(mode: CpuMode, irq_enabled: bool) -> bool {
    let fast = mode == CpuMode::New;
    let original = read16(SOC_MODE) & 7;
    if !matches!(original, 0 | 1 | 5) {
        return false;
    }
    if (original == 5) == fast {
        return l2_enabled() == fast;
    }
    // Only switch in a session that successfully entered New mode at boot.
    // A conservative startup fallback uses a different timer rate.
    if ticks_for_us(1) != 2 || read32(MPCORE + 8) & 0xf0 != 0xf0 || read16(LGR_CONTROL) & 0x100 == 0
    {
        return false;
    }
    let aux = read32(AUX + 8);
    let running = aux & 1 != 0;
    if (running && aux & 15 != 7) || (!running && !start_aux_timer()) {
        return false;
    }
    let had_l2 = l2_enabled();
    if had_l2 {
        // Publish dirty data before disabling PL310. No other core can
        // allocate a new cache line during the transition.
        finish_caches();
    }
    // Cleaning a full L2 can cross a service tick. Let the owner acknowledge
    // that tick before using its next deadline to guard the clock request.
    let near_tick = || read32(AUX + 12) & 1 != 0 || read32(AUX + 4) < 512;
    if running && irq_enabled && near_tick() {
        let start = now();
        unsafe { asm!("cpsie i", options(nostack, preserves_flags)) };
        while near_tick() && !elapsed(start, 600) {}
        unsafe { asm!("cpsid i", options(nostack, preserves_flags)) };
    }
    write16(SOC_MODE, read16(SOC_MODE));
    write32(DIST + 0x288, CLOCK_IRQ);
    write8(DIST + 0x458, 0);
    write8(DIST + 0x858, 1);
    write32(DIST + 0x108, CLOCK_IRQ);
    let target = if fast { 5 } else { 1 };
    let ok = handshake(target, AUX);
    if !ok {
        write16(SOC_MODE, original);
    }
    write32(DIST + 0x188, CLOCK_IRQ);
    write32(DIST + 0x288, CLOCK_IRQ);
    let actual = fast_clock();
    let divider = if actual { 200 } else { 66 };
    write32(TIMER + 8, (divider << 8) | 3);
    if running {
        // PPI 30 can have been started at 268 MHz after a prior switch.
        // Its reload value and prescaler must agree on the period.
        if read32(AUX) != SERVICE_PERIOD_US * 2 {
            write32(AUX, SERVICE_PERIOD_US * 2);
        }
        write32(AUX + 8, (divider << 8) | 7);
    } else {
        stop_aux_timer();
    }
    dsb();
    if actual && (ok || had_l2) {
        start_l2();
    }
    ok && actual == fast && l2_enabled() == fast
}

/// Change profiles between frames with other cores parked and DMA idle.
/// The default is the fastest supported profile at application startup.
pub fn set_cpu_mode(mode: CpuMode) -> bool {
    core0();
    if crate::worker::busy() {
        return false;
    }
    if !is_lgr2() {
        return mode == CpuMode::Old;
    }
    let previous: u32;
    unsafe {
        asm!("mrs {}, cpsr", "cpsid i", out(reg) previous, options(nostack, preserves_flags));
    }
    let ok = switch(mode, previous & 0x80 == 0);
    if previous & 0x80 == 0 {
        unsafe { asm!("cpsie i", options(nostack, preserves_flags)) };
    }
    ok
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_set_cpu_mode(mode: u32) -> bool {
    core0();
    match mode {
        0 => set_cpu_mode(CpuMode::Old),
        1 => set_cpu_mode(CpuMode::New),
        _ => false,
    }
}
