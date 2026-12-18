// SPDX-License-Identifier: GPL-2.0-or-later
//! NTRCARD transactions for the LNH DSpico protocol.
//! 2026-12-17. Adapted the linux-3ds-linux DSpico handshake for bare-metal ARM11.
//! Commands are sent most significant byte first. FIFO data is little endian.
use crate::{hw::*, mail, request};

const MCNT: usize = 0x1016_4000;
const ROMCNT: usize = MCNT + 4;
const COMMAND: usize = MCNT + 8;
const FIFO: usize = MCNT + 0x1c;
const BUSY: u32 = 1 << 31;
const WRITE: u32 = 1 << 30;
const ENABLE_SLOW: u32 = (1 << 29) | (1 << 27);
const READY: u32 = 1 << 23;
const NORMAL: u32 = ENABLE_SLOW | (24 << 16) | 4;
const LEN4: u32 = 7 << 24;
const LEN512: u32 = 1 << 24;

// Mailbox word 19 records the raw reply even when the ID check fails.
pub const ID_WORD: usize = 19;

type Result<T> = core::result::Result<T, u32>;

fn wait(mask: u32, expected: u32) -> Result<()> {
    let start = now();
    while read32(ROMCNT) & mask != expected {
        if elapsed(start, 50_000) {
            return Err(0x52);
        }
    }
    Ok(())
}

fn start(hi: u32, lo: u32, flags: u32) -> Result<()> {
    wait(BUSY, 0)?;
    write16(MCNT, 0x8000);
    write32(COMMAND, hi.swap_bytes());
    write32(COMMAND + 4, lo.swap_bytes());
    write32(ROMCNT, BUSY | flags);
    Ok(())
}

fn command(hi: u32, lo: u32, flags: u32) -> Result<()> {
    start(hi, lo, flags)?;
    wait(BUSY, 0)
}

fn word(hi: u32, lo: u32, flags: u32) -> Result<u32> {
    start(hi, lo, flags | LEN4)?;
    wait(READY, READY)?;
    let out = read32(FIFO);
    wait(BUSY, 0)?;
    Ok(out)
}

fn block(hi: u32, dest: &mut [u8; 512]) -> Result<()> {
    start(hi, 0, NORMAL | LEN512)?;
    for buf in dest.chunks_exact_mut(4) {
        wait(READY, READY)?;
        buf.copy_from_slice(&read32(FIFO).to_le_bytes());
    }
    wait(BUSY, 0)
}

fn secure(index: usize, timing: u32) -> Result<u32> {
    let hi = mail::read(mail::COMMANDS + 2 * index);
    let lo = mail::read(mail::COMMANDS + 2 * index + 1);
    command(hi, lo, timing)?;
    delay(1_100); // give RP2040 time to finish the first pass
    if index == 0 {
        word(hi, lo, timing)
    } else {
        command(hi, lo, timing)?;
        Ok(0)
    }
}

// The first and only scrambled command after changing modes. The seed
// field in our 4x command is zero. Advance KEY2 by one byte per iteration.
fn first_game_command(selector: u8) -> [u32; 2] {
    let seeds = [0xe8, 0x4d, 0x5a, 0xb1, 0x17, 0x8f, 0x99, 0xd5];
    let mut x = (0x6000u64 | seeds[(selector & 7) as usize]).reverse_bits() >> 25;
    let mut y = 0x0050_6cec_f09d_u64;
    let mut bits = 0u64;
    for _ in 0..8 {
        let a = (x >> 5) ^ (x >> 17) ^ (x >> 18) ^ (x >> 31);
        let b = (y >> 5) ^ (y >> 23) ^ (y >> 18) ^ (y >> 31);
        x = (x << 8) | (a & 255);
        y = (y << 8) | (b & 255);
        bits = (bits << 8) | ((a ^ b) & 255);
    }
    [0xfc00_0000 ^ (bits >> 32) as u32, bits as u32]
}

pub fn init() -> Result<()> {
    request(mail::POWER, mail::POWERED)?;
    if mail::read(mail::CARD_STATUS) & 1 != 0 {
        return Err(0x51);
    }
    // Release nRESET independently from the first transfer.
    write16(MCNT, 0x8000);
    write32(ROMCNT, NORMAL);
    delay(20_000);
    let mut id = 0;
    for _ in 0..40 {
        command(0x9f00_0000, 0, NORMAL)?;
        id = word(0x9000_0000, 0, NORMAL)?;
        if id != 0 && id != u32::MAX {
            break;
        }
        delay(50_000);
        crate::power::poll();
    }
    mail::write(ID_WORD, id);
    // Accept only the two IDs used by the LNH firmware.
    if id != 0x8000_00c2 && id != 0xc000_00c2 {
        return Err(0x53);
    }
    let mut header = [0u8; 512];
    block(0, &mut header)?;
    let game = u32::from_le_bytes(header[12..16].try_into().unwrap());
    let romcnt = u32::from_le_bytes(header[0x64..0x68].try_into().unwrap());
    let timing = ENABLE_SLOW | (romcnt & 0x003f_1fff);
    mail::write(mail::GAME_CODE, game);
    request(mail::PREPARE, mail::PREPARED)?;

    write32(MCNT + 16, 0);
    write32(MCNT + 20, 0);
    write16(MCNT + 24, 0);
    write16(MCNT + 26, 0);
    command(0x3c00_0000, 0, NORMAL)?;
    // Always consume both passes of the warm-up command.
    secure(0, timing)?;
    let secure_id = secure(0, timing)?;
    mail::write(ID_WORD, secure_id);
    if secure_id != id {
        return Err(0x54);
    }
    let [hi, lo] = first_game_command(header[0x13]);
    secure(1, timing)?;
    secure(2, timing)?;
    command(hi, lo, NORMAL)?;
    let game_id = game_id()?;
    mail::write(ID_WORD, game_id);
    if game_id != id {
        return Err(0x55);
    }
    Ok(())
}

pub fn game_id() -> Result<u32> {
    word(0xb800_0000, 0, NORMAL)
}

// NTR transfer completion can precede the end of the Pico's command handler.
// Leave time for USB endpoint work before sending another bus command.
pub fn usb_settle() {
    delay(20);
}

pub fn control(op: u8, ep: u8, arg: u8, size: u32) -> Result<()> {
    command(u32::from_be_bytes([0xe8, op, ep, arg]), size, NORMAL)?;
    usb_settle();
    Ok(())
}

pub fn receive(ep: u8, dest: &mut [u8; 512]) -> Result<()> {
    block(u32::from_be_bytes([0xea, 0, ep, 0]), dest)
}

pub fn send(ep: u8, data: &[u8]) -> Result<()> {
    // Stage buffer zero before BEGIN_TRANSFER, including for a status ZLP.
    // With the E9 start bit clear the physical data phase is always 512 bytes.
    if data.len() > 512 {
        return Err(0x56);
    }
    let mut buf = [0u8; 512];
    buf[..data.len()].copy_from_slice(data);
    let hi = u32::from_be_bytes([0xe9, 0, ep, 0]);
    start(hi, data.len() as u32, NORMAL | 8 | LEN512 | WRITE)?;
    for bytes in buf.chunks_exact(4) {
        wait(READY, READY)?;
        write32(FIFO, u32::from_le_bytes(bytes.try_into().unwrap()));
    }
    wait(BUSY, 0)?;
    usb_settle();
    control(0x10, ep, 0, data.len() as u32)
}

pub fn event() -> Result<u32> {
    let v = word(0xeb00_0000, 0, NORMAL)?;
    if v == u32::MAX {
        return Err(0x57);
    }
    Ok(v & 0x7fff_ffff)
}
