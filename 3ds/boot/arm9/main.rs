// SPDX-License-Identifier: GPL-3.0-only
#![no_std]
#![no_main]

use core::{
    arch::asm,
    panic::PanicInfo,
    ptr::{read_volatile, write_volatile},
};
#[path = "../mail.rs"]
mod mail;
mod ntr;

core::arch::global_asm!(include_str!("start.S"));

const CARD_CTL: *mut u16 = 0x1000_000c as _;
const CARD_POWER: *mut u8 = 0x1000_0010 as _;
const SD_CTL: *mut u16 = 0x1000_0020 as _;

fn wait_power(wanted: u8) -> bool {
    for _ in 0..2_000_000 {
        let status = unsafe { read_volatile(CARD_POWER) };
        if status & 0x0c == wanted {
            return true;
        }
    }
    false
}

fn power_card() -> bool {
    // Do not cycle an already powered cartridge. Preserve unrelated bits.
    unsafe {
        if read_volatile(CARD_POWER) & 1 != 0 {
            return true; // Empty. Report presence to ARM11 without touching the slot.
        }
        write_volatile(CARD_CTL, read_volatile(CARD_CTL) & !0x103);
        if read_volatile(CARD_CTL) & 0x103 != 0 {
            return false;
        }
        if read_volatile(CARD_POWER) & 12 == 12 && !wait_power(0) {
            return false;
        }
        if read_volatile(CARD_POWER) & 12 == 0 {
            write_volatile(CARD_POWER, 4);
            if !wait_power(4) {
                return false;
            }
        }
        if read_volatile(CARD_POWER) & 12 == 4 {
            write_volatile(CARD_POWER, 8);
        }
    }
    wait_power(8)
}

const IRQ_ENABLE: *mut u32 = 0x1000_1000 as _;
const IRQ_PENDING: *mut u32 = 0x1000_1004 as _;
const PXI_IRQ: *mut u8 = 0x1000_8003 as _;
const SYNC: u32 = 1 << 12;

fn park(wake: bool) {
    // Only the SD menu can request the two card operations after boot.
    // Keep IRQ exceptions masked. A pending PXI sync still releases WFI.
    unsafe {
        write_volatile(IRQ_ENABLE, 0);
        write_volatile(PXI_IRQ, if wake { 0x80 } else { 0 });
        write_volatile(IRQ_PENDING, SYNC);
        if wake {
            write_volatile(IRQ_ENABLE, SYNC);
        }
    }
    mail::signal(mail::PARKED);
    if !wake {
        loop {
            sleep();
        }
    }
}

fn sleep() {
    // Drain the reply and the interrupt acknowledgement before sleeping.
    unsafe {
        asm!(
            "mcr p15, 0, {r}, c7, c10, 4",
            "mcr p15, 0, {r}, c7, c0, 4",
            r = in(reg) 0u32, options(nostack)
        )
    };
}

#[panic_handler]
fn panic(_: &PanicInfo) -> ! {
    mail::signal(mail::TABLE_ERROR);
    loop {
        core::hint::spin_loop();
    }
}

#[unsafe(no_mangle)]
extern "C" fn boot9(argc: usize, argv: *const *const u32, magic: u32) -> ! {
    // Luma's framebuffer descriptors live on its old ITCM stack.
    if argc == 2 && magic & 0xffff == 0xbeef && !argv.is_null() {
        let fb = unsafe { read_volatile(argv.add(1)) };
        if !fb.is_null() {
            for (dst, src) in [
                (mail::TOP_A, 0),
                (mail::TOP_B, 3),
                (mail::BOTTOM_A, 2),
                (mail::BOTTOM_B, 5),
            ] {
                mail::write(dst, unsafe { read_volatile(fb.add(src)) });
            }
        }
    }

    // Route only the removable SD to TMIO3 on ARM11. Leave eMMC and Wi-Fi alone.
    unsafe {
        write_volatile(SD_CTL, (read_volatile(SD_CTL) & !0x201) | 0x100);
        mail::write(mail::SD_CONFIG, read_volatile(SD_CTL) as u32);
    }
    mail::signal(mail::READY);

    let mut parked = false;
    loop {
        if parked {
            sleep();
            unsafe {
                if read_volatile(IRQ_PENDING) & SYNC == 0 {
                    continue;
                }
                write_volatile(IRQ_PENDING, SYNC);
            }
        }
        match mail::read(mail::STATE) {
            mail::POWER => {
                let ok = power_card();
                mail::write(mail::CARD_STATUS, unsafe { read_volatile(CARD_POWER) }
                    as u32);
                mail::signal(if ok { mail::POWERED } else { mail::POWER_ERROR });
            }
            mail::PREPARE => {
                let ok = ntr::prepare(mail::read(mail::GAME_CODE));
                mail::signal(if ok {
                    mail::PREPARED
                } else {
                    mail::TABLE_ERROR
                });
            }
            mail::PARK_MENU if !parked => {
                park(true);
                parked = true;
            }
            mail::PARK => park(false),
            _ => core::hint::spin_loop(),
        }
    }
}
