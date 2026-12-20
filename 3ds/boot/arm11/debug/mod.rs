// SPDX-License-Identifier: GPL-3.0-only
//! USB monitor in the first FCRAM megabyte. Active only for debug launches.
mod link;
mod usb;

use crate::{audio, debug_abi::*, hw::*, image, power, service};
use core::{
    arch::asm,
    mem::MaybeUninit,
    sync::atomic::{AtomicBool, Ordering},
};
use usb::Session;

static ACTIVE: AtomicBool = AtomicBool::new(false);
static mut MONITOR: MaybeUninit<Session> = MaybeUninit::uninit();

#[repr(C)]
#[derive(Clone, Copy, Default)]
struct Frame {
    cpsr: u32,
    sp: u32,
    lr: u32,
    cause: u32,
    regs: [u32; 13],
    pc: u32,
}

impl Frame {
    fn bytes(&self) -> &[u8] {
        const _: () = assert!(core::mem::size_of::<Frame>() == 72);
        // Only u32 fields, with no padding bytes.
        unsafe { core::slice::from_raw_parts(core::ptr::from_ref(self).cast(), 72) }
    }
}

fn valid_region(config: &Init, address: usize, n: usize, writing: bool) -> bool {
    if !(1..=64).contains(&n) {
        return false;
    }
    let Some(end) = address.checked_add(n) else {
        return false;
    };
    if address >= 0x1800_0000 && end <= 0x1860_0000 {
        return true;
    }
    // The boot image, mailbox, argument block and debug stacks are private.
    if !(address >= image::MENU && end <= image::BOOT || address >= image::APP && end <= image::END)
    {
        return false;
    }
    !writing || end <= config.private_start || address >= config.private_end
}

fn active() -> bool {
    ACTIVE.load(Ordering::Acquire)
}

fn init(config: Init, detach: usize, guarded: bool) -> i32 {
    let limit = match config.base {
        image::MENU => image::BOOT,
        image::APP => image::END,
        _ => return 0,
    };
    if !(config.base..limit).contains(&config.private_start)
        || config.private_end > limit
        || !(config.private_start..config.private_end).contains(&config.sd_busy.addr())
    {
        return 0;
    }
    let detach_sd = if detach == 0 {
        None
    } else {
        if detach & 3 != 0
            || !(config.base..limit).contains(&detach)
            || detach - config.base + 4 > config.size as usize
        {
            return 0;
        }
        // The debug SDK supplies an ARM function in the verified payload.
        Some(unsafe { core::mem::transmute::<usize, DetachSd>(detach) })
    };
    crate::i2c::set_guarded(guarded);
    // A bare client can leave the counter stopped at loader handoff.
    if timer_running() {
        adopt_timer();
    } else {
        start_timer();
    }
    let mut session = Session::new(config, detach_sd);
    session.append(b"3DOS ARM11 debug session\n");
    unsafe { (&raw mut MONITOR).write(MaybeUninit::new(session)) };
    ACTIVE.store(true, Ordering::Release);
    if service::enable(service::USB) {
        log(b"Debug timer enabled\n");
        unsafe { asm!("cpsie i", options(nostack, preserves_flags)) };
    } else {
        log(b"Debug timer busy, polling only\n");
    }
    1
}

fn reset() -> ! {
    shutdown();
    finish_caches();
    unsafe { crate::return_to_usb(1) }
}

fn shutdown() {
    unsafe { asm!("cpsid aif", options(nostack)) };
    crate::worker::stop();
    ACTIVE.store(false, Ordering::Release);
    service::stop_barrier();
    service::disable(service::USB);
    dsb();
}

// Enter only after INIT and with IRQs masked. No borrow escapes the call.
fn with_session<T>(access: impl FnOnce(&mut Session) -> T) -> T {
    let ptr = &raw mut MONITOR;
    access(unsafe { (*ptr).assume_init_mut() })
}

fn log(bytes: &[u8]) {
    with_session(|session| session.append(bytes));
}

// The SDK masks IRQs around each operation. INIT enables the timer only
// after publishing the replacement state, with no mutable borrow left live.
#[unsafe(no_mangle)]
unsafe extern "C" fn __d3_dispatch(op: u32, data: usize, len: usize) -> i32 {
    if matches!(op, INIT | INIT_GUARDED) {
        return init(
            unsafe { (data as *const Init).read() },
            len,
            op == INIT_GUARDED,
        );
    }
    if !active() {
        if op == ENTER_USB && read32(MENU_GATE) == GATE {
            return crate::enter_usb();
        }
        return 0;
    }
    match op {
        LOG => {
            log(unsafe { core::slice::from_raw_parts(data as *const u8, len) });
            0
        }
        READ_LINE => {
            let out = unsafe { core::slice::from_raw_parts_mut(data as *mut u8, len) };
            with_session(|session| session.readline(out))
        }
        FOREGROUND => {
            with_session(|session| session.handling_line = false);
            0
        }
        CAN_SWITCH => with_session(|session| i32::from(session.can_switch(data != 0))),
        BARRIER => match data {
            BARRIER_START if service::requested(service::USB) => {
                i32::from(service::start_barrier())
            }
            BARRIER_STATUS => crate::barrier::status(),
            BARRIER_SET_POSITION => i32::from(crate::barrier::set_position(len as u32)),
            BARRIER_STOP => {
                service::stop_barrier();
                0
            }
            _ => -1,
        },
        SHUTDOWN => {
            shutdown();
            0
        }
        FAULT => {
            fault(data as u32);
            0
        }
        _ => -1,
    }
}

/// The assembly paths enter with IRQs masked, without borrowing the SDK state.
#[unsafe(no_mangle)]
extern "C" fn __d3_service(frame: &Frame) {
    // One control transfer can take setup, data and status events.
    // Leave room to reject a second request while SD still owns the bus.
    const EVENT_BUDGET: usize = 8;
    if !active() || (frame.cause == 0 && power::pending()) {
        return;
    }
    let ptr = &raw mut MONITOR;
    let session = unsafe { (*ptr).assume_init_mut() };
    if frame.cause != 0 {
        service::stop_barrier();
        session.pause(*frame);
        if frame.cause == 5 {
            session.returned();
        } else {
            force_mono();
            session.append(b"Application stopped. Inspect status and registers.\n");
        }
    }
    if !session.paused && session.last_error.is_some_and(|t| !elapsed(t, 100_000)) {
        return;
    }
    session.last_error = None;
    let mut count = 0;
    loop {
        if session.paused && power::pressed() {
            if session.frame.cause == 0 {
                // Leave the interrupt stack before invoking game code or
                // newlib. The monitor refuses further requests until exit.
                power::defer();
                session.paused = false;
                return;
            }
            // A returned main already closed its files. A faulted program
            // cannot safely be re-entered, even for its SD cleanup hook.
            shutdown();
            power::shutdown(|| session.frame.cause == 5);
        }
        match session.service(frame) {
            Ok(true) => count += 1,
            Ok(false) if session.paused => delay(100),
            Err(()) if session.paused => delay(5_000),
            Err(()) => {
                // Let the foreground run between failed cartridge requests.
                session.last_error = Some(now());
                break;
            }
            _ => break,
        }
        if !session.paused && count >= EVENT_BUDGET {
            break;
        }
    }
}

#[unsafe(no_mangle)]
extern "C" fn __d3_irq(frame: &Frame) {
    if service::interrupt() {
        __d3_service(frame);
    }
}

pub fn fault(cause: u32) {
    if active() {
        unsafe { asm!("cpsid aif", options(nostack, preserves_flags)) };
        __d3_service(&Frame {
            cause,
            ..Frame::default()
        });
    }
}

#[unsafe(no_mangle)]
extern "C" fn __d3_fault(frame: &Frame) -> ! {
    crate::worker::stop();
    audio::mute();
    write32(0x1020_2204, 0x0100_00cc);
    write32(0x1020_2a04, 0x0100_00cc);
    __d3_service(frame);
    loop {
        unsafe { asm!("wfi", options(nostack)) };
    }
}
