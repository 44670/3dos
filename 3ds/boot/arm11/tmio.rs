// SPDX-License-Identifier: GPL-3.0-only
//! TMIO3 port 0. Only the SDK links the sector writer.
use crate::hw::{delay, elapsed, now, read16, write16};
use crate::image::BLOCK;
use core::mem::MaybeUninit;

const BASE: usize = 0x1010_0000;
const STATUS: usize = 0x1c;
const BUSY: u32 = 1 << 30;
const ERRORS: u32 = 0x807f_0000;
const TIMEOUT: u32 = 1 << 22;
const RX: u32 = 1 << 24;
const TX: u32 = 1 << 25;
const END: u32 = 4;
const RESPONSE: u32 = 1;
const R1_ERRORS: u32 = 0xfdff_e008;

fn put(off: usize, value: u16) {
    write16(BASE + off, value)
}
fn pair(off: usize) -> u32 {
    read16(BASE + off) as u32 | ((read16(BASE + off + 2) as u32) << 16)
}

fn clock(div: u16) {
    put(0x24, 0);
    put(0x24, 0x100 | div);
    delay(10_000);
}

fn wait(mask: u32, set: u32) -> Result<(), u32> {
    let start = now();
    loop {
        let s = pair(STATUS);
        if s & ERRORS != 0 {
            return Err(s & ERRORS);
        }
        if s & mask == set {
            return Ok(());
        }
        if elapsed(start, 500_000) {
            return Err(0x8000_0000 | mask);
        }
    }
}

fn issue(cmd: u16, arg: u32, blocks: u16) -> Result<u32, u32> {
    put(STATUS, 0);
    put(STATUS + 2, 0x4000);
    wait(BUSY, 0)?;
    put(0x08, if blocks > 1 { 0x100 } else { 0 });
    put(0x0a, blocks);
    put(0x04, arg as u16);
    put(0x06, (arg >> 16) as u16);
    put(0, cmd);
    wait(RESPONSE, RESPONSE)?;
    Ok(pair(0x0c))
}

fn cmd(id: u16, arg: u32) -> Result<u32, u32> {
    issue(id, arg, 0).map_err(|_| 0x100 + (id as u32 & 63))
}

struct Card {
    high_capacity: bool,
    rca: u32,
    protected: bool,
}

fn init() -> Result<Card, u32> {
    put(0x20, 0xffff);
    put(0x22, 0xffff);
    put(0xe0, 0);
    delay(1_000);
    put(0xe0, 1);
    delay(1_000);
    put(0x20, 0xffff);
    put(0x22, 0xffff);
    put(0x02, 0); // SD port 0
    put(0x34, 0); // SDIO disabled
    put(0xd8, 0); // CPU mode
    put(0x100, 0x400); // clear and disable FIFO32
    put(0x26, 512);
    put(0x28, 0xc0c9); // one data line during identification
    clock(0x40); // HCLK / 256
    cmd(0x300, 0)?; // CMD0
    let hcs = match issue(0x408, 0x1aa, 0) {
        Ok(r) if r & 0xfff == 0x1aa => 1 << 30,
        Err(TIMEOUT) => 0, // SD v1
        _ => return Err(0x108),
    };
    let start = now();
    let high_capacity = loop {
        cmd(0x437, 0)?;
        let ocr = cmd(0x769, hcs | 0x00ff_8000)?;
        if ocr & 0x8000_0000 != 0 {
            if ocr & 0x0030_0000 == 0 {
                return Err(0x129);
            }
            break ocr & hcs != 0;
        }
        if elapsed(start, 1_500_000) {
            return Err(0x129);
        }
        delay(5_000);
    };
    cmd(0x602, 0)?; // CID
    let rca = cmd(0x403, 0)? & 0xffff_0000;
    if rca == 0 {
        return Err(0x103);
    }
    // TMIO omits the trailing eight bits of R2. CSD[13:12] are
    // permanent and temporary card write protection.
    let csd = cmd(0x609, rca)?;
    wait(BUSY, 0).map_err(|_| 0x109u32)?;
    clock(1); // HCLK / 4, below the default-speed limit
    if cmd(0x507, rca)? & R1_ERRORS != 0 {
        return Err(0x107);
    }
    if !high_capacity && cmd(0x410, 512)? & R1_ERRORS != 0 {
        return Err(0x110);
    }
    cmd(0x437, rca)?;
    if cmd(0x446, 2)? & R1_ERRORS != 0 {
        return Err(0x106);
    }
    put(0x28, 0x40c9); // ACMD6 succeeded, switch host to four lines
    if cmd(0x40d, rca)? & R1_ERRORS != 0 {
        return Err(0x10d);
    }
    Ok(Card {
        high_capacity,
        rca,
        protected: csd & 0x30 != 0,
    })
}

fn read_blocks(hc: bool, sector: u32, dest: &mut [MaybeUninit<u8>]) -> Result<(), u32> {
    let mut lba = sector;
    for run in dest.chunks_mut(32 * BLOCK) {
        let blocks = (run.len() / BLOCK) as u16;
        let arg = if hc {
            lba
        } else {
            lba.checked_mul(512).ok_or(0x111u32)?
        };
        let c = if blocks > 1 { 0x3c12 } else { 0x1c11 };
        if issue(c, arg, blocks)? & R1_ERRORS != 0 {
            return Err(0x111);
        }
        for sector in run.chunks_exact_mut(BLOCK) {
            wait(RX, RX)?;
            put(STATUS + 2, 0xfeff); // write zero only to RX ready
            for pair in sector.chunks_exact_mut(2) {
                let [lo, hi] = read16(BASE + 0x30).to_le_bytes();
                pair[0].write(lo);
                pair[1].write(hi);
            }
        }
        wait(BUSY | END, END)?;
        lba = lba.wrapping_add(blocks as u32);
    }
    Ok(())
}

// FatFs guarantees a writable destination spanning count full sectors.
#[unsafe(no_mangle)]
unsafe extern "C" fn sd_read(hc: u32, sector: u32, out: *mut u8, count: u32) -> u32 {
    if out.is_null() || count == 0 || count > 0x40000 || sector.checked_add(count - 1).is_none() {
        return 1;
    }
    let dst = unsafe {
        core::slice::from_raw_parts_mut(out.cast::<MaybeUninit<u8>>(), count as usize * BLOCK)
    };
    read_blocks(hc != 0, sector, dst).err().unwrap_or(0)
}

#[unsafe(no_mangle)]
extern "C" fn sd_writable() -> u32 {
    // Card present and the physical write-protect switch unlocked.
    u32::from(read16(BASE + STATUS) & 0xa0 == 0xa0)
}

fn ready(rca: u32) -> Result<(), u32> {
    let start = now();
    loop {
        let r1 = cmd(0x40d, rca)?; // CMD13 SEND_STATUS
        if r1 & R1_ERRORS != 0 {
            return Err(0x10d);
        }
        if r1 & 0x1f00 == 0x0900 {
            // TRAN and READY_FOR_DATA
            return Ok(());
        }
        if elapsed(start, 1_500_000) {
            return Err(0x10d);
        }
        delay(100);
    }
}

fn write_run(rca: u32, arg: u32, run: &[u8]) -> Result<(), u32> {
    let blocks = (run.len() / BLOCK) as u16;
    let cmd = if blocks == 1 { 0x0c18 } else { 0x2c19 }; // CMD24 / CMD25
    if issue(cmd, arg, blocks)? & R1_ERRORS != 0 {
        return Err(0x118);
    }
    for sector in run.chunks_exact(BLOCK) {
        wait(TX, TX)?;
        put(STATUS + 2, 0xfdff); // acknowledge this sector's TX request
        for bytes in sector.chunks_exact(2) {
            put(0x30, u16::from_le_bytes([bytes[0], bytes[1]]));
        }
    }
    wait(BUSY | END, END)?;
    ready(rca)
}

// FatFs retains ownership of the source until all sectors are programmed.
#[unsafe(no_mangle)]
unsafe extern "C" fn sd_write(
    hc: u32,
    mut sector: u32,
    src: *const u8,
    count: u32,
    rca: u32,
) -> u32 {
    if src.is_null() || count == 0 || count > 0x40000 || rca == 0 {
        return 1;
    }
    let Some(last) = sector.checked_add(count - 1) else {
        return 1;
    };
    if hc == 0 && last.checked_mul(512).is_none() {
        return 1;
    }
    let bytes = unsafe { core::slice::from_raw_parts(src, count as usize * BLOCK) };
    for run in bytes.chunks(32 * BLOCK) {
        if sd_writable() == 0 {
            return 1;
        }
        let arg = if hc != 0 { sector } else { sector * 512 };
        if let Err(error) = write_run(rca, arg, run) {
            // A failed multi-block command may never reach its auto-stop.
            // Do not retry an ambiguous write or report recovery as success.
            if run.len() > BLOCK {
                put(0x08, 1); // abort and request STOP_TRANSMISSION
            }
            let _ = ready(rca);
            return error;
        }
        sector = sector.wrapping_add((run.len() / BLOCK) as u32);
    }
    0
}

// FatFs has one volume. The loader uses a dedicated file that
// never escapes its callback. The SDK can retain the volume for game files.
use core::ffi::{CStr, c_char};

unsafe extern "C" {
    fn d3_volume_begin(hc: u32, rca: u32, protected: u32) -> u32;
    fn d3_volume_open(path: *const c_char, size: *mut u32) -> u32;
    fn d3_volume_read(to: *mut u8, size: u32) -> u32;
    fn d3_volume_seek(offset: u32) -> u32;
    fn d3_volume_close() -> u32;
    fn d3_volume_unmount() -> u32;
}

pub(crate) const CLOSE_FAILED: u32 = 0x36;
pub(crate) const UNMOUNT_FAILED: u32 = 0x37;
pub(crate) const STILL_BUSY: u32 = 0x38;
pub(crate) struct Volume(());
// Base is where a program stored inside another file begins.
pub(crate) struct File {
    pub base: u32,
}

impl File {
    // FatFs follows the cluster chain without reading skipped data sectors.
    pub fn seek_payload(&mut self) -> Result<(), u32> {
        self.seek(crate::image::HEADER_SIZE)
    }

    pub fn seek(&mut self, offset: u32) -> Result<(), u32> {
        let position = self.base.checked_add(offset).ok_or(0x33u32)?;
        if unsafe { d3_volume_seek(position) } == 0 {
            Ok(())
        } else {
            Err(0x33)
        }
    }

    /// Stream directly to the validated destinations. Only sector padding
    /// goes through a temporary buffer. CRC includes the exact file bytes.
    pub fn read_image(
        &mut self,
        header: &crate::image::Header,
        mut load: impl FnMut(&mut Self, &crate::image::Segment, u32) -> Result<u32, u32>,
    ) -> Result<(), u32> {
        use crate::image::{BLOCK, HEADER_SIZE, crc32};
        self.seek_payload()?;
        let mut position = HEADER_SIZE;
        let mut crc = 0;
        for seg in header.files() {
            let skip = (seg.offset - position) as usize;
            if skip != 0 {
                let mut padding = [0; BLOCK];
                self.read_exact(&mut padding[..skip], 0x33)?;
                if padding[..skip].iter().any(|&v| v != 0) {
                    return Err(0x34);
                }
                crc = crc32(crc, &padding[..skip]);
            }
            crc = load(self, seg, crc)?;
            position = seg.offset + seg.file_size;
        }
        if crc != header.crc {
            return Err(0x34);
        }
        Ok(())
    }

    pub fn read_exact(&mut self, dest: &mut [u8], code: u32) -> Result<(), u32> {
        if unsafe { d3_volume_read(dest.as_mut_ptr(), dest.len() as u32) } == 0 {
            Ok(())
        } else {
            Err(code)
        }
    }
}

impl Volume {
    pub fn mount() -> Result<Self, (u32, u32)> {
        let card = init().map_err(stop_after_error)?;
        let mounted =
            unsafe { d3_volume_begin(card.high_capacity as u32, card.rca, card.protected as u32) };
        if mounted != 0 {
            // Even a failed immediate mount can register a volume.
            return Volume(()).finish(Err(0x200 + mounted));
        }
        Ok(Volume(()))
    }

    pub fn finish<T>(self, result: Result<T, u32>) -> Result<T, (u32, u32)> {
        // SDK owners close and sync their files before detaching.
        let unmounted = unsafe { d3_volume_unmount() };
        let idle = wait(BUSY, 0);
        let result = if unmounted != 0 {
            Err(UNMOUNT_FAILED)
        } else if result.is_ok() && idle.is_err() {
            Err(STILL_BUSY)
        } else {
            result
        };
        match result {
            Ok(value) => {
                stop_clock();
                Ok(value)
            }
            Err(code) => Err(stop_after_error(code)),
        }
    }

    pub fn open<T>(
        &mut self,
        path: &CStr,
        read: impl FnOnce(&mut File, u32) -> Result<T, u32>,
    ) -> Result<T, u32> {
        let mut size = 0;
        let result = unsafe { d3_volume_open(path.as_ptr(), &mut size) };
        match result {
            0 => (),
            4 | 5 => return Err(4),
            other => return Err(0x200 + other),
        }
        let result = read(&mut File { base: 0 }, size);
        // Always close even when validation failed or a sector read was short.
        if unsafe { d3_volume_close() } != 0 {
            return Err(CLOSE_FAILED);
        }
        result
    }
}

pub(crate) fn with_volume<T>(
    action: impl FnOnce(&mut Volume) -> Result<T, u32>,
) -> Result<T, (u32, u32)> {
    let mut volume = Volume::mount()?;
    let result = action(&mut volume);
    volume.finish(result)
}

fn stop_after_error(code: u32) -> (u32, u32) {
    // A controller reset clears the status used in boot diagnostics.
    let status = pair(STATUS);
    put(0xe0, 0);
    delay(1_000);
    put(0xe0, 1);
    stop_clock();
    (code, status)
}

fn stop_clock() {
    put(0x24, 0);
    unsafe { core::arch::asm!("mcr p15, 0, {}, c7, c10, 4", in(reg) 0u32,options(nostack)) };
}
