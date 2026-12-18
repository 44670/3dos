// SPDX-License-Identifier: GPL-3.0-only
//! Retail LGR2 startup on core 0, before enabling the MMU or either data cache.
use crate::hw::*;
use core::arch::asm;

const CPU_IF: usize = MPCORE + 0x100;
const DIST: usize = MPCORE + 0x1000;
const TIMER: usize = MPCORE + 0x600;
const CLOCK_IRQ: u32 = 1 << (88 - 64);
const TIMER_IRQ: u32 = 1 << 29;
const ACK: u16 = 1 << 15;
const GPU_N3DS: usize = 0x1014_0400;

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
    write16(SOC_MODE, 5);
    let mut reply = 0;
    for _ in 0..32 {
        dsb();
        unsafe { asm!("wfi", options(nostack)) };
        reply = read16(SOC_MODE);
        if reply & ACK != 0 || read32(TIMER + 12) & 1 != 0 {
            break;
        }
    }
    let success = reply & (ACK | 7) == (ACK | 5);
    if reply & ACK != 0 {
        write16(SOC_MODE, reply);
    }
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
