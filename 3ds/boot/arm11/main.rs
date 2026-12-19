// SPDX-License-Identifier: GPL-3.0-only
#![no_std]
#![no_main]

#[path = "../../sdk/src/audio.rs"]
#[allow(dead_code)]
mod audio;
mod barrier;
mod card;
mod debug;
#[cfg_attr(feature = "usb-only", allow(dead_code))]
mod debug_abi;
mod display;
#[path = "../../sdk/src/font.rs"]
mod font;
mod hw;
mod i2c;
mod image;
#[path = "../mail.rs"]
#[cfg_attr(feature = "usb-only", allow(dead_code))]
mod mail;
mod power;
#[cfg(not(feature = "usb-only"))]
mod sd;
mod service;
#[cfg(not(feature = "usb-only"))]
mod tmio;
mod usb;

core::arch::global_asm!(
    include_str!("start.S"),
    include_str!("debug/vectors.S"),
    options(raw)
);

unsafe extern "C" {
    fn enter_image(
        top: u32,
        source: u32,
        bytes: u32,
        bottom: u32,
        gate: u32,
        crc: u32,
        entry: usize,
    ) -> !;
    fn return_to_usb(warm: u32) -> !;
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    stop(0xff)
}

fn stop(code: u32) -> ! {
    display::line(5, "BOOT ERROR", code);
    if matches!(code, 0x53..=0x55) {
        let id = mail::read(card::ID_WORD);
        display::line(3, "CARD ID", id);
        display::hint(match (code, id) {
            (0x53, 0 | u32::MAX) => "CHECK DSPICO TF / POWER",
            (0x53, _) => "CHECK DSPICO CARD ID",
            _ => "CHECK DSPICO HANDSHAKE",
        });
    } else {
        display::hint("CHECK BOOT ERROR");
    }
    mail::write(14, code);
    power::wait()
}

fn wait_reply(expected: u32, cached: bool) -> Result<(), u32> {
    let start = hw::now();
    loop {
        if cached {
            // ARM9 owns the first two clean lines until it posts the reply.
            unsafe { hw::invalidate_lines(image::BOOT, 32) };
        }
        match mail::read(mail::STATE) {
            s if s == expected => {
                if cached {
                    // The command pairs cross a line boundary. Discard any
                    // speculative fills from before the response as well.
                    unsafe { hw::invalidate_lines(image::BOOT, 64) };
                }
                return Ok(());
            }
            mail::POWER_ERROR => return Err(0x50),
            mail::TABLE_ERROR => return Err(0x58),
            _ if hw::elapsed(start, 3_000_000) => return Err(0x40 + expected),
            _ => (),
        }
    }
}

fn request(op: u32, expected: u32) -> Result<(), u32> {
    let cached = !cfg!(feature = "usb-only") && hw::read32(debug_abi::MENU_GATE) == debug_abi::GATE;
    mail::signal(op);
    if cached {
        hw::clean(image::BOOT, 64);
        hw::write8(0x1016_3003, 1 << 6); // PXI sync IRQ to ARM9
        hw::dsb();
    }
    wait_reply(expected, cached)
}

fn run() -> Result<core::convert::Infallible, u32> {
    wait_reply(mail::READY, false)?;
    power::cold_start();
    display::init(cfg!(feature = "usb-only"));
    // ARM9 routes the port for the SDK even when the loader never uses it.
    display::line(0, "ARM9 SD ROUTE", mail::read(mail::SD_CONFIG));
    // Only this core ever holds the application memory during loading.
    let ram = &mut unsafe { image::storage() };
    #[cfg(feature = "usb-only")]
    display::line(1, "USB DEVELOPMENT", 0);
    #[cfg(not(feature = "usb-only"))]
    {
        display::line(1, "READING SD MENU", 0);
        match sd::menu(ram) {
            Ok(app) => {
                hw::set_brightness(50);
                display::line(1, "SD MENU CRC", app.crc);
                if app.base == image::MENU {
                    request(mail::PARK_MENU, mail::PARKED)?;
                    hw::write32(debug_abi::MENU_GATE, debug_abi::GATE);
                } else {
                    request(mail::PARK, mail::PARKED)?;
                }
                launch(ram, app, 0, false);
            }
            Err(code) => {
                mail::write(15, code);
                if code >= 0x100 && code != 0x20d {
                    display::line(0, "TMIO STATUS", mail::read(16));
                }
                display::line(
                    1,
                    if code == 4 {
                        "NO SD MENU"
                    } else {
                        "SD MENU ERROR"
                    },
                    code,
                );
            }
        }
    }
    display::line(2, "DSPICO INIT", 0);
    display::hint("CHECKING DSPICO");
    loop {
        match card::init() {
            Ok(()) => {
                display::line(3, "CARD ID", mail::read(card::ID_WORD));
                break;
            }
            Err(0x51) => {
                display::line(2, "INSERT DSPICO", 0x51);
                display::hint("INSERT DSPICO");
            }
            // USB can keep the Pico in BOOTSEL across a console restart.
            // Retry only a silent bus, before entering cartridge secure mode.
            #[cfg(feature = "usb-only")]
            Err(0x53) if matches!(mail::read(card::ID_WORD), 0 | u32::MAX) => {
                display::line(2, "RETRY DSPICO", 0x53);
                display::line(3, "CARD ID", mail::read(card::ID_WORD));
                display::hint("CHECK DSPICO TF / POWER");
            }
            Err(code) => {
                display::line(2, "CARD STATUS", mail::read(mail::CARD_STATUS));
                return Err(code);
            }
        }
        for _ in 0..10 {
            hw::delay(50_000);
            power::poll();
        }
    }
    request(mail::PARK, mail::PARKED)?;
    usb_launch(ram, false)
}

// Called on the FIRM stack with the SDK timer running and IRQs masked.
// Keep the menu's mappings, stack and LCD pages live until the probe succeeds.
#[cfg(not(feature = "usb-only"))]
fn enter_usb() -> i32 {
    hw::adopt_timer();
    if let Err(code) = card::init() {
        return code as i32;
    }
    // The two card IDs alone do not identify the extended USB protocol.
    // The event queue must be empty before the first USB initialization.
    // Give the cartridge time to settle after the last game-mode command.
    // No event can belong to a live host transfer before USB initialization.
    for attempt in 0..5 {
        match card::event() {
            Ok(0) => break,
            Err(0x57) if attempt < 4 => hw::delay(250),
            Err(code) => return code as i32,
            Ok(_) => return 0x57,
        }
    }
    if let Err(code) = request(mail::PARK, mail::PARKED) {
        return code as i32;
    }
    hw::write32(debug_abi::MENU_GATE, 0);
    audio::mute();
    audio::stop_all();
    hw::finish_caches();
    unsafe { return_to_usb(0) }
}

fn usb_launch(ram: &mut image::Storage, warm: bool) -> Result<core::convert::Infallible, u32> {
    let (app, debug) = usb::load(ram, warm)?;
    launch(ram, app, 1, debug)
}

fn launch(ram: &mut image::Storage, app: image::Header, source: u32, debug: bool) -> ! {
    power::poll();
    let gate = if debug { debug_abi::GATE } else { 0 };
    display::line(
        4,
        if source == 0 {
            "START SD MENU"
        } else {
            "START USB APP"
        },
        app.size,
    );
    display::hint("STARTING APP");
    hw::stop_timer();
    app.clear_bss(ram);
    unsafe {
        enter_image(
            display::framebuffer(mail::TOP_A),
            source,
            app.size,
            display::framebuffer(mail::BOTTOM_A),
            gate,
            app.crc,
            app.base,
        )
    }
}

#[unsafe(no_mangle)]
extern "C" fn boot11_resume(warm: u32) -> ! {
    hw::discard_l2();
    hw::start_timer();
    display::restore();
    match usb_launch(&mut unsafe { image::storage() }, warm != 0) {
        Err(code) => stop(code),
        Ok(never) => match never {},
    }
}

#[unsafe(no_mangle)]
extern "C" fn boot11() -> ! {
    hw::start_timer();
    match run() {
        Err(code) => stop(code),
        Ok(never) => match never {},
    }
}
