// SPDX-License-Identifier: GPL-3.0-only
//! A small full-speed USB device. EP0 handles enumeration and boot
//! requests. EP1 OUT receives the header and body in 512-byte transfers.
//! USB is initialized once regardless of how many uploads are attempted.
use crate::{
    card, display, hw,
    image::{BLOCK, Header, crc32},
};

const DEVICE: &[u8] = &[
    18, 1, 0, 2, 0, 0, 0, 64, 0xfe, 0xca, 0x05, 0x3d, 0, 1, 1, 2, 0, 1,
];
const CONFIG: &[u8] = &[
    9, 2, 25, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 1, 0xff, 0x3d, 1, 0, 7, 5, 1, 2, 64, 0, 0,
];
const EP0_IN: u8 = 0x80;
const EP_OUT: u8 = 1;
const START_TRANSFER: u8 = 0x10;
const BOOT_COOKIE: u16 = 0x3d01;

#[derive(Clone, Copy, PartialEq)]
enum Stage {
    Idle = 0,
    Header = 1,
    Data = 2,
    Verified = 3,
    Failed = 4,
}

struct Upload {
    stage: Stage,
    error: u32,
    image: Header,
    done: u32,
    crc: u32,
}

impl Upload {
    fn new(stage: Stage) -> Self {
        Self {
            stage,
            error: 0,
            image: Header::default(),
            done: 0,
            crc: 0,
        }
    }

    fn status(&self) -> [u8; 28] {
        let mut buf = [0; 28];
        let words = [
            u32::from_le_bytes(*b"3DOS"),
            1,
            self.stage as u32,
            self.error,
            self.done,
            self.image.size,
            self.crc,
        ];
        for (slot, w) in buf.chunks_exact_mut(4).zip(words) {
            slot.copy_from_slice(&w.to_le_bytes());
        }
        buf
    }

    fn accept(&mut self, data: &[u8; BLOCK], ram: &mut crate::image::Storage) -> Result<(), u32> {
        if self.stage == Stage::Header {
            self.image = Header::parse(data)?;
            self.stage = Stage::Data;
            display::line(3, "RECEIVING", self.image.size);
            display::hint("USB UPLOAD");
            return Ok(());
        }
        if self.stage != Stage::Data {
            return Err(0x60);
        }
        // A sector never spans two destinations. Do not store padding
        // in a RAM gap or in the tail that must be zeroed only on Execute.
        let offset = crate::image::HEADER_SIZE + self.done;
        let seg = self
            .image
            .files()
            .find(|s| offset < s.offset + s.file_size)
            .ok_or(0x62u32)?;
        let within = offset - seg.offset;
        let written = BLOCK.min((seg.file_size - within) as usize);
        if data[written..].iter().any(|&v| v != 0) {
            return Err(0x62);
        }
        let start = (seg.address + within) as usize - self.image.base;
        ram.slot(&self.image)[start..start + written].copy_from_slice(&data[..written]);
        let n = BLOCK.min((self.image.size - self.done) as usize);
        self.crc = crc32(self.crc, &data[..n]);
        self.done += n as u32;
        if self.done == self.image.size {
            if self.crc != self.image.crc {
                return Err(0x34);
            }
            self.stage = Stage::Verified;
            display::line(3, "VERIFIED", self.crc);
            display::progress(self.done, self.image.size);
            display::hint("READY TO RUN");
        } else if self.done & 0x3ffff == 0 {
            display::line(3, "RECEIVED", self.done);
            display::progress(self.done, self.image.size);
        }
        Ok(())
    }
}

#[derive(Clone, Copy)]
enum Action {
    None,
    AwaitOutStatus,
    Address(u8),
    Configured,
    Boot,
    Stalled,
}

struct Usb {
    configured: bool,
    receiving: bool,
    debug: bool,
    after_in: Action,
    upload: Upload,
}

impl Usb {
    fn new() -> Self {
        Self {
            configured: false,
            receiving: false,
            debug: false,
            after_in: Action::None,
            upload: Upload::new(Stage::Idle),
        }
    }

    fn arm_out(&mut self) -> Result<(), u32> {
        if !self.receiving {
            card::control(START_TRANSFER, EP_OUT, 0, BLOCK as u32)?;
            self.receiving = true;
        }
        Ok(())
    }

    fn reply(&mut self, data: &[u8], requested: usize) -> Result<(), u32> {
        // All descriptors and replies fit into one EP0 packet.
        self.after_in = Action::AwaitOutStatus;
        card::send(EP0_IN, &data[..requested.min(data.len())])
    }

    fn stall(&mut self) -> Result<(), u32> {
        self.after_in = Action::Stalled;
        card::control(9, 0, 0, 0)?;
        card::control(9, EP0_IN, 0, 0)
    }

    fn setup(
        &mut self,
        first: u32,
        second: u32,
        ram: &mut crate::image::Storage,
    ) -> Result<(), u32> {
        if matches!(self.after_in, Action::Stalled) {
            card::control(10, 0, 0, 0)?;
            card::control(10, EP0_IN, 0, 0)?;
        }
        self.after_in = Action::None;
        let kind = ((second >> 24) as u8) | (((first >> 29) as u8 & 1) << 7);
        let req = (second >> 16) as u8;
        let val = second as u16;
        let index = first as u16;
        let length = ((first >> 16) & 0x1fff) as usize;
        match (kind, req) {
            (0x80, 6) if length > 0 => match val {
                0x0100 => return self.reply(DEVICE, length),
                0x0200 => return self.reply(CONFIG, length),
                0x0300 => return self.reply(&[4, 3, 9, 4], length),
                0x0301 | 0x0302 => {
                    let name: &[u8] = if val == 0x301 {
                        b"3DOS"
                    } else {
                        b"3DOS USB Loader"
                    };
                    let mut buf = [0; 64];
                    buf[0] = (2 + name.len() * 2) as u8;
                    buf[1] = 3;
                    for (i, c) in name.iter().enumerate() {
                        buf[2 + i * 2] = *c;
                    }
                    return self.reply(&buf[..buf[0] as usize], length);
                }
                _ => return self.stall(),
            },
            (0x00, 5) if index == 0 && val < 128 && length == 0 => {
                self.after_in = Action::Address(val as u8);
                return card::control(2, 0, 0, 0); // DSpico sends the status ZLP
            }
            (0x00, 9) if index == 0 && val <= 1 && length == 0 => {
                if self.configured {
                    card::control(8, 0, 0, 0)?;
                }
                *self = Self::new();
                if val == 1 {
                    card::control(13, EP_OUT, 2, 64)?; // open full-speed bulk OUT
                    self.after_in = Action::Configured;
                }
            }
            (0x80, 8) if length == 1 => return self.reply(&[self.configured as u8], length),
            (0x80..=0x82, 0) if length == 2 => return self.reply(&[0, 0], length),
            (0x81, 10) if self.configured && index == 0 && length == 1 => {
                return self.reply(&[0], 1);
            }
            (0x01, 11) if self.configured && index == 0 && val == 0 && length == 0 => (),
            (0x02, 1) if index == 1 && val == 0 && length == 0 && self.configured => {
                card::control(10, EP_OUT, 0, 0)?;
            }
            (0xc0, 0x50) if val == BOOT_COOKIE && index == 0 && length > 0 => {
                return self.reply(&self.upload.status(), length);
            }
            (0x40, 0x51) if val == BOOT_COOKIE && index == 0 && length == 0 && self.configured => {
                self.upload = Upload::new(Stage::Header);
                self.arm_out()?;
                display::line(3, "WAITING FOR IMAGE", 0);
                display::progress(0, 1);
            }
            (0x40, 0x52 | 0x53)
                if val == BOOT_COOKIE
                    && index == 0
                    && length == 0
                    && self.configured
                    && self.upload.stage == Stage::Verified =>
            {
                let debug = req == 0x53;
                if debug
                    && !self
                        .upload
                        .image
                        .debug_capable(ram.slot(&self.upload.image))
                {
                    return self.stall();
                }
                self.debug = debug;
                self.after_in = Action::Boot;
            }
            _ => return self.stall(),
        }
        card::send(EP0_IN, &[])
    }

    fn complete(
        &mut self,
        ep: u8,
        len: usize,
        ram: &mut crate::image::Storage,
    ) -> Result<Option<Header>, u32> {
        match ep {
            EP0_IN => {
                let action = core::mem::replace(&mut self.after_in, Action::None);
                match action {
                    Action::Address(a) => card::control(12, a, 0, 0)?,
                    Action::Configured if len == 0 => {
                        self.configured = true;
                        hw::dim_usb();
                        display::line(2, "USB READY", 0);
                        display::hint("WAITING FOR UPLOAD");
                    }
                    Action::AwaitOutStatus => card::control(START_TRANSFER, 0, 0, 0)?,
                    Action::Boot if self.upload.stage == Stage::Verified && len == 0 => {
                        return Ok(Some(self.upload.image));
                    }
                    _ => (),
                }
            }
            EP_OUT if self.receiving => {
                self.receiving = false;
                let result = if len == BLOCK {
                    let mut buf = [0; BLOCK];
                    card::receive(EP_OUT, &mut buf)?;
                    self.upload.accept(&buf, ram)
                } else {
                    Err(0x61)
                };
                if let Err(code) = result {
                    self.upload.stage = Stage::Failed;
                    self.upload.error = code;
                    display::line(3, "REJECTED", code);
                    display::hint("RETRY USB UPLOAD");
                } else if self.upload.stage == Stage::Data {
                    self.arm_out()?;
                }
            }
            _ => (),
        }
        Ok(None)
    }

    fn poll(
        &mut self,
        ram: &mut crate::image::Storage,
        trace: &mut LinkTrace,
    ) -> Result<Option<Header>, u32> {
        let event = card::event()?;
        if event != 0 {
            trace.event = event;
            trace.last_activity = Some(hw::now());
        }
        if event & (1 << 30) != 0 {
            let setup = card::event()?;
            trace.setup = setup | ((event & (1 << 29)) << 2);
            self.setup(event, setup, ram)?;
        } else if event >> 28 == 3 {
            return self.complete(event as u8, ((event >> 8) & 0x1fff) as usize, ram);
        } else if event == 1 || event == 2 {
            let had_image = self.upload.done > 0;
            *self = Self::new();
            display::line(2, "USB ENUMERATING", event);
            display::line(
                3,
                if event == 1 {
                    "USB BUS RESET"
                } else {
                    "USB UNPLUGGED"
                },
                0,
            );
            if had_image {
                display::progress(0, 1);
            }
        } else if event == 0 {
            // Keep screen rendering out of the control transfer itself.
            if !self.configured && trace.last_activity.is_some_and(|t| hw::elapsed(t, 500_000)) {
                trace.last_activity = None;
                trace.show_history();
            }
            hw::delay(120);
        }
        Ok(None)
    }
}

#[derive(Default)]
struct LinkTrace {
    event: u32,
    setup: u32,
    last_activity: Option<u32>,
    misses: u32,
}

impl LinkTrace {
    fn show_history(&self) {
        display::line(3, "LAST EVENT", self.event);
        display::line(4, "LAST SETUP", self.setup);
    }

    fn retry(&mut self, usb: &mut Usb) -> Result<(), u32> {
        // A missing queue word may have been part of a SETUP or completion.
        // Never apply a later acknowledgement to an earlier launch request.
        if !matches!(usb.after_in, Action::Stalled) {
            usb.after_in = Action::None;
        }
        self.misses = self.misses.saturating_add(1);
        if self.misses < 5 {
            hw::delay(250);
            return Ok(());
        }
        if self.misses == 5 {
            display::line(2, "USB EVENT RETRY", 0x57);
            self.show_history();
        }
        if self.misses == 5 || self.misses & 15 == 0 {
            // B8 is a read-only probe in unscrambled game mode. Never rerun
            // USB INIT or replay a command whose completion is uncertain.
            let id = card::game_id()?;
            display::line(5, "BUS ID", id);
            display::hint(if id == crate::mail::read(card::ID_WORD) {
                "CHECK USB EVENTS"
            } else {
                "CHECK CARD CONTACT"
            });
        }
        hw::delay(50_000);
        Ok(())
    }

    fn recovered(&mut self, usb: &Usb) {
        if self.misses >= 5 {
            display::line(
                2,
                if usb.configured {
                    "USB READY"
                } else {
                    "USB WAIT"
                },
                0,
            );
            display::line(4, "USB LINK RESTORED", self.misses);
            display::clear_line(5);
            display::hint(if usb.configured {
                "USB CONNECTED"
            } else {
                "USB ENUMERATING"
            });
        }
        self.misses = 0;
    }
}

pub fn load(ram: &mut crate::image::Storage, warm: bool) -> Result<(Header, bool), u32> {
    let mut usb = Usb::new();
    let mut trace = LinkTrace::default();
    if warm {
        // The SDK already completed Reset's EP0 status stage. EP1 is idle.
        usb.configured = true;
        hw::dim_usb();
        display::line(2, "USB READY", 0);
        display::hint("WAITING FOR UPLOAD");
    } else {
        display::line(2, "USB WAIT", 0);
        display::hint("CONNECT DSPICO USB");
        card::control(1, 0, 0, 0)?;
        hw::delay(5_000);
        card::control(0x11, 0, 0, 0)?;
        card::control(4, 0, 0, 0)?;
    }
    loop {
        crate::power::poll();
        let image = match usb.poll(ram, &mut trace) {
            Err(0x57) => {
                trace.retry(&mut usb)?;
                continue;
            }
            result => result?,
        };
        trace.recovered(&usb);
        if let Some(image) = image {
            if usb.debug {
                return Ok((image, true));
            }
            // EXECUTE has completed on the wire. Quiesce without issuing
            // DEINIT from the card ISR (broken on some firmware revisions).
            hw::delay(2_000);
            card::control(5, 0, 0, 0)?;
            card::control(0x12, 0, 0, 0)?;
            return Ok((image, false));
        }
    }
}
