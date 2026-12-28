// SPDX-License-Identifier: GPL-3.0-only
//! EP0 debug protocol. No endpoint is reopened during a normal handoff.
use super::link::{Transfer, command, event, receive, send};
use super::{Frame, profile, reset};
use crate::{
    audio,
    debug_abi::{DetachSd, Init},
    display,
    hw::*,
};

const DEVICE: &[u8] = &[
    18, 1, 0, 2, 0, 0, 0, 64, 0xfe, 0xca, 5, 0x3d, 0, 1, 1, 2, 0, 1,
];
const CONFIG: &[u8] = &[
    9, 2, 25, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 1, 0xff, 0x3d, 1, 0, 7, 5, 1, 2, 64, 0, 0,
];
const COOKIE: u16 = 0x3d01;
const LOG_SIZE: usize = 4096;
const LINE_SIZE: usize = 64;
const LINE_COUNT: usize = 8;
const MASTER: usize = 0x1010_3002;
// Reserved mailbox word 18. ARM9 is already parked. This counter survives
// reloading the exact same file and is never used outside debug sessions.
const GENERATION: usize = 0x200c_0048;

#[derive(Clone, Copy, PartialEq)]
enum Pending {
    None,
    OutStatus,
    Address(u8),
    Configured,
    Pause,
    Resume,
    Reset,
    Stalled,
    Write {
        address: usize,
        len: usize,
        patch: bool,
    },
    ConsoleData(usize),
    ConsoleAck,
    CaptureBarrier,
    CaptureProfile,
}

pub struct Session {
    pub last_error: Option<u32>,
    config: Init,
    detach_sd: Option<DetachSd>,
    pub paused: bool,
    pub frame: Frame,
    size: u32,
    crc: u32,
    configured: bool,
    final_displays: Option<[u8; 16]>,
    pending: Pending,
    saved_audio: u16,
    log: [u8; LOG_SIZE],
    end: u32,
    lines: [[u8; LINE_SIZE + 1]; LINE_COUNT],
    accepted: u32,
    consumed: u32,
    generation: u32,
    pub handling_line: bool,
    capture: bool,
    samples: usize,
    trace: [[u32; 3]; 4],
    pub profile: profile::Profile,
}

impl Session {
    pub fn new(config: Init, detach_sd: Option<DetachSd>) -> Self {
        let generation = read32(GENERATION).wrapping_add(1);
        write32(GENERATION, generation);
        // Publish immediately, including for clients that predate L2 support.
        clean(GENERATION, 4);
        Self {
            last_error: None,
            config,
            size: config.size,
            crc: config.crc,
            paused: false,
            configured: true,
            final_displays: None,
            pending: Pending::None,
            frame: Frame::default(),
            saved_audio: 0,
            log: [0; LOG_SIZE],
            end: 0,
            lines: [[0; LINE_SIZE + 1]; LINE_COUNT],
            accepted: 0,
            consumed: 0,
            generation,
            detach_sd,
            handling_line: false,
            capture: false,
            samples: 0,
            trace: [[0; 3]; 4],
            profile: profile::Profile::default(),
        }
    }

    pub fn bind_profile(&mut self, address: usize, version: usize) -> bool {
        self.profile.bind(&self.config, address, version)
    }

    pub fn append(&mut self, bytes: &[u8]) {
        for &byte in bytes {
            self.log[self.end as usize & (LOG_SIZE - 1)] = byte;
            self.end = self.end.wrapping_add(1);
        }
    }

    // Called only by the timer ISR, after the normal polarity write.
    pub fn sample_barrier(&mut self) {
        if self.capture {
            if let Some(sample) = crate::barrier::sample_irq() {
                self.trace[self.samples] = sample;
                self.samples += 1;
                self.capture = self.samples < self.trace.len();
            } else {
                self.capture = false;
            }
        }
    }

    pub fn can_switch(&self, local_io: bool) -> bool {
        if self.paused {
            return false;
        }
        if local_io {
            return !matches!(self.pending, Pending::Pause | Pending::Reset);
        }
        self.configured && self.pending == Pending::None
    }

    fn sd_busy(&self) -> bool {
        // INIT validated this atomic in the current SDK private section.
        unsafe { (*self.config.sd_busy).load(core::sync::atomic::Ordering::Acquire) }
    }

    pub fn readline(&mut self, dest: &mut [u8]) -> i32 {
        if self.consumed == self.accepted {
            return 0;
        }
        let line = &self.lines[self.consumed as usize % LINE_COUNT];
        let n = line[0] as usize;
        if dest.len() <= n {
            return -1;
        }
        dest[..n].copy_from_slice(&line[1..=n]);
        dest[n] = 0;
        self.consumed = self.consumed.wrapping_add(1);
        self.handling_line = true;
        n as i32
    }

    fn console_status(&self) -> [u8; 24] {
        let mut data = [0; 24];
        data[..4].copy_from_slice(b"D3C1");
        data[4..6].copy_from_slice(&(LINE_SIZE as u16).to_le_bytes());
        data[6..8].copy_from_slice(&(LINE_COUNT as u16).to_le_bytes());
        data[8..12].copy_from_slice(&self.accepted.to_le_bytes());
        data[12..16].copy_from_slice(&self.consumed.to_le_bytes());
        data[16..20].copy_from_slice(&self.generation.to_le_bytes());
        let flags = u32::from(self.sd_busy()) | (u32::from(self.handling_line) << 1);
        data[20..].copy_from_slice(&flags.to_le_bytes());
        data
    }

    pub fn pause(&mut self, frame: Frame) {
        if !self.paused {
            crate::barrier::suspend();
            self.saved_audio = read16(MASTER);
            write16(MASTER, self.saved_audio | 1);
        }
        self.paused = true;
        self.frame = frame;
    }

    pub fn returned(&mut self) {
        self.handling_line = false;
        // Keep the last RGB565 pages available to the host while the LCDs
        // show the loader in its separate BGR8 buffers in VRAM.
        self.final_displays = Some(display_report());
        display::restore();
        display::line(3, "APP EXITED  /  CRC", self.crc);
        if self.configured {
            dim_usb();
        }
        self.show_link();
        self.append(b"Application exited. Ready for reload.\n");
    }

    fn show_link(&self) {
        if self.final_displays.is_none() {
            return;
        }
        if self.configured {
            display::line(2, "USB READY", 0);
            display::hint("READY FOR RELOAD");
        } else {
            display::line(2, "USB WAIT", 0);
            display::hint("CONNECT DSPICO USB");
        }
    }

    fn status(&self) -> [u8; 28] {
        let mut data = [0; 28];
        let stage = if self.frame.cause != 0 {
            7
        } else if self.paused {
            6
        } else {
            5
        };
        let values = [
            u32::from_le_bytes(*b"3DOS"),
            1,
            stage,
            self.frame.cause,
            self.end,
            self.size,
            self.crc,
        ];
        for (dest, value) in data.chunks_exact_mut(4).zip(values) {
            dest.copy_from_slice(&value.to_le_bytes());
        }
        data
    }

    fn stall(&mut self) -> Transfer {
        self.pending = Pending::Stalled;
        command(9, 0, 0, 0)?;
        command(9, 0x80, 0, 0)
    }

    fn reply(&mut self, data: &[u8], n: usize) -> Transfer {
        self.pending = Pending::OutStatus;
        send(&data[..n.min(data.len())])
    }

    fn setup(&mut self, first: u32, second: u32) -> Transfer {
        if self.pending == Pending::Stalled {
            command(10, 0, 0, 0)?;
            command(10, 0x80, 0, 0)?;
        }
        self.pending = Pending::None;
        let kind = (second >> 24) as u8 | (((first >> 29) as u8 & 1) << 7);
        let req = (second >> 16) as u8;
        let value = second as u16;
        let index = first as u16;
        let n = (first as usize >> 16) & 0x1fff;
        let address = (index as usize) << 16 | value as usize;
        let tagged = value == COOKIE && index == 0;
        let mut buf = [0u8; 64];

        match (kind, req) {
            // Remain enumerable if the host resets the bus during a session.
            (0x80, 6) if n != 0 => match value {
                0x100 => return self.reply(DEVICE, n),
                0x200 => return self.reply(CONFIG, n),
                0x300 => return self.reply(&[4, 3, 9, 4], n),
                0x301 | 0x302 => {
                    let name: &[u8] = if value == 0x301 {
                        b"3DOS"
                    } else {
                        b"3DOS USB Loader"
                    };
                    buf[0] = (2 + name.len() * 2) as u8;
                    buf[1] = 3;
                    for (i, &byte) in name.iter().enumerate() {
                        buf[2 + i * 2] = byte;
                    }
                    return self.reply(&buf[..buf[0] as usize], n);
                }
                _ => return self.stall(),
            },
            (0, 5) if value < 128 && index == 0 && n == 0 => {
                self.pending = Pending::Address(value as u8);
                return command(2, 0, 0, 0);
            }
            (0, 9) if value <= 1 && index == 0 && n == 0 => {
                if self.configured {
                    command(8, 0, 0, 0)?;
                }
                self.configured = false;
                if value == 1 {
                    command(13, 1, 2, 64)?;
                    self.pending = Pending::Configured;
                } else {
                    self.show_link();
                }
            }
            (0x80, 8) if n == 1 => return self.reply(&[self.configured as u8], 1),
            (0x80..=0x82, 0) if n == 2 => return self.reply(&[0, 0], n),
            _ if !self.configured => return self.stall(),
            (0x81, 10) if n == 1 && index == 0 => return self.reply(&[0], 1),
            (1, 11) if n == 0 && value == 0 && index == 0 => (),
            (2, 1) if n == 0 && value == 0 && index == 1 => command(10, 1, 0, 0)?,
            (0xc0, 0x50) if tagged && n != 0 => return self.reply(&self.status(), n),
            (0x40, 0x54) if tagged && n == 0 && !self.sd_busy() => self.pending = Pending::Pause,
            (0x40, 0x55) if tagged && n == 0 && self.frame.cause == 0 => {
                self.pending = Pending::Resume
            }
            (0x40, 0x56) if tagged && n == 0 && !self.sd_busy() => self.pending = Pending::Reset,
            (0xc0, 0x57) if (1..=64).contains(&n) => {
                let available = self.end.wrapping_sub(address as u32) as usize;
                if available > LOG_SIZE || n > available {
                    return self.stall();
                }
                for (i, dest) in buf[..n].iter_mut().enumerate() {
                    *dest = self.log[address.wrapping_add(i) & (LOG_SIZE - 1)];
                }
                return self.reply(&buf, n);
            }
            (0xc0, 0x58) if self.paused && self.config.valid_region(address, n, false) => {
                for (i, dest) in buf[..n].iter_mut().enumerate() {
                    *dest = read8(address + i);
                }
                return self.reply(&buf, n);
            }
            (0x40, 0x5f) if tagged && n == 0 => self.pending = Pending::CaptureBarrier,
            (0x40, 0x60) if tagged && n == 0 && self.profile.enabled() => {
                self.pending = Pending::CaptureProfile
            }
            (0xc0, 0x60 | 0x61) if self.profile.enabled() => {
                let stall = req == 0x61;
                if tagged && n == profile::REPORT_BYTES {
                    return self.reply(&self.profile.report(stall, self.generation), n);
                }
                if n <= buf.len() && self.profile.read(stall, address, &mut buf[..n]) {
                    return self.reply(&buf, n);
                }
                return self.stall();
            }
            (0xc0, 0x5f) if tagged && n == 64 => {
                let fields = crate::barrier::report()
                    .into_iter()
                    .chain([self.samples as u32])
                    .chain(self.trace.iter().flatten().copied());
                for (slot, value) in buf.chunks_exact_mut(4).zip(fields) {
                    slot.copy_from_slice(&value.to_le_bytes());
                }
                return self.reply(&buf, n);
            }
            (0xc0, 0x5e) if tagged && self.paused && n == 8 && self.config.patch_end != 0 => {
                buf[..4].copy_from_slice(&self.config.base.to_le_bytes());
                buf[4..8].copy_from_slice(&self.config.patch_end.to_le_bytes());
                return self.reply(&buf, n);
            }
            // Pause freezes core 0. A bounded worker may still be finishing
            // the current batch, so wait for its release before patching.
            (0x40, 0x59 | 0x5e) if self.paused && !crate::worker::busy() => {
                let patch = req == 0x5e;
                let valid = if patch {
                    self.config.valid_patch(address, n)
                } else {
                    self.config.valid_region(address, n, true)
                };
                if !valid {
                    return self.stall();
                }
                self.pending = Pending::Write {
                    address,
                    len: n,
                    patch,
                };
                return command(0x10, 0, 0, n as u32);
            }
            (0xc0, 0x5a) if self.paused && (1..=64).contains(&n) => {
                let frame = self.frame;
                let bytes = frame.bytes();
                if address > bytes.len() || n > bytes.len() - address {
                    return self.stall();
                }
                return self.reply(&bytes[address..], n);
            }
            (0xc0, 0x5b) if self.paused && tagged && matches!(n, 8 | 16) => {
                let report = self.final_displays.unwrap_or_else(display_report);
                return self.reply(&report, n);
            }
            (0xc0, 0x5c) if tagged && n == 24 => return self.reply(&self.console_status(), n),
            (0x40, 0x5d)
                if tagged
                    && !self.paused
                    && !self.sd_busy()
                    && (1..=LINE_SIZE).contains(&n)
                    && self.accepted.wrapping_sub(self.consumed) < LINE_COUNT as u32 =>
            {
                self.pending = Pending::ConsoleData(n);
                return command(0x10, 0, 0, n as u32);
            }
            _ => return self.stall(),
        }
        send(&[])
    }

    fn complete(&mut self, ep: u8, n: usize, frame: &Frame) -> Transfer {
        if ep == 0 {
            if let Pending::ConsoleData(expected) = self.pending {
                self.pending = Pending::None;
                if n != expected {
                    return self.stall();
                }
                let packet = receive()?;
                let bytes = &packet[..n];
                if bytes.iter().any(|&b| matches!(b, 0 | b'\n' | b'\r'))
                    || core::str::from_utf8(bytes).is_err()
                {
                    return self.stall();
                }
                // Publish only after the status stage. A new SETUP or a bus
                // reset before then must discard the unacknowledged command.
                let line = &mut self.lines[self.accepted as usize % LINE_COUNT];
                line[0] = n as u8;
                line[1..=n].copy_from_slice(bytes);
                self.pending = Pending::ConsoleAck;
                return send(&[]);
            }
            if let Pending::Write {
                address,
                len: expected,
                patch,
            } = self.pending
            {
                self.pending = Pending::None;
                if n != expected {
                    return self.stall();
                }
                let bytes = receive()?;
                if patch {
                    if !self.config.patch(address, &bytes[..n]) {
                        return self.stall();
                    }
                } else {
                    for (i, &byte) in bytes[..n].iter().enumerate() {
                        write8(address + i, byte);
                    }
                }
                if address >= 0x2000_0000 {
                    clean(address, n);
                    unsafe {
                        core::arch::asm!(
                            "mcr p15, 0, {r}, c7, c5, 0",
                            "mcr p15, 0, {r}, c7, c5, 6",
                            "mcr p15, 0, {r}, c7, c10, 4",
                            "mcr p15, 0, {r}, c7, c5, 4",
                            r = in(reg) 0u32, options(nostack)
                        );
                    }
                }
                dsb();
                return send(&[]);
            }
        } else if ep == 0x80 {
            match core::mem::replace(&mut self.pending, Pending::None) {
                Pending::OutStatus => command(0x10, 0, 0, 0)?,
                Pending::Address(a) => command(12, a, 0, 0)?,
                Pending::Configured if n == 0 => {
                    self.configured = true;
                    dim_usb();
                    self.show_link();
                }
                Pending::ConsoleAck if n == 0 => self.accepted = self.accepted.wrapping_add(1),
                Pending::CaptureBarrier if n == 0 => {
                    self.samples = 0;
                    self.trace = [[0; 3]; 4];
                    self.capture = !self.paused && crate::barrier::status() == 1;
                }
                Pending::Pause if n == 0 && !self.paused => self.pause(*frame),
                Pending::CaptureProfile if n == 0 => self.profile.publish(),
                Pending::Resume if n == 0 && self.paused && self.frame.cause == 0 => {
                    write16(MASTER, self.saved_audio);
                    self.profile.resume();
                    self.paused = false;
                }
                Pending::Reset if n == 0 => {
                    crate::service::stop_barrier();
                    force_mono();
                    crate::worker::stop();
                    audio::mute();
                    audio::stop_all();
                    // No I/O can start between accepting Reset and this ACK.
                    // Never re-enter a crashed program. Normal return already
                    // detached the volume before stopping in the debugger.
                    if self.frame.cause == 0
                        && let Some(detach) = self.detach_sd
                    {
                        detach();
                    }
                    reset();
                }
                _ => {}
            }
        }
        Ok(())
    }

    fn next_event(&mut self) -> Transfer<u32> {
        event().inspect_err(|_| {
            // A queue gap invalidates any action waiting for a status packet.
            if self.pending != Pending::Stalled {
                self.pending = Pending::None;
            }
        })
    }

    pub fn service(&mut self, frame: &Frame) -> Transfer<bool> {
        let ev = self.next_event()?;
        if ev & (1 << 30) != 0 {
            let second = self.next_event()?;
            self.setup(ev, second)?;
        } else if ev >> 28 == 3 {
            self.complete(ev as u8, ((ev >> 8) & 0x1fff) as usize, frame)?;
        } else if ev == 1 || ev == 2 {
            self.pending = Pending::None;
            self.configured = false;
            self.show_link();
        }
        Ok(ev != 0)
    }
}

fn display_report() -> [u8; 16] {
    let mut buf = [0; 16];
    for (i, port) in [0x1040_0400, 0x1040_0500].into_iter().enumerate() {
        let format = read32(port + 0x70);
        if format & 7 == 2 && read32(port + 0x90) == 480 {
            let page = (read32(port + 0x78) & 1) as usize;
            let address = read32(port + 0x68 + page * 4);
            buf[i * 4..i * 4 + 4].copy_from_slice(&address.to_le_bytes());
            if i == 0 {
                let width = read32(port + 0x5c) & 0xffff;
                buf[12..16].copy_from_slice(&width.to_le_bytes());
                if format & 0x70 == 0x20 {
                    let right = read32(port + 0x94 + page * 4);
                    buf[8..12].copy_from_slice(&right.to_le_bytes());
                }
            }
        }
    }
    buf
}
