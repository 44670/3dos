// SPDX-License-Identifier: GPL-3.0-only
//! DSpico USB transfers over the already initialized NTR link.
//! The loader owns cartridge power, the handshake and USB initialization.
use crate::{card::usb_settle, hw::*};

const NTR: usize = 0x1016_4000;
const CNT: usize = NTR + 4;
const FIFO: usize = NTR + 0x1c;
const BUSY: u32 = 1 << 31;
const READY: u32 = 1 << 23;
const NORMAL: u32 = 0x2818_0004;
const BLOCK: u32 = 1 << 24;
const WORD: u32 = 7 << 24;
const TX: u32 = (1 << 30) | 8;

pub type Transfer<T = ()> = Result<T, ()>;

fn wait(mask: u32, value: u32) -> Transfer {
    let start = now();
    while read32(CNT) & mask != value {
        if elapsed(start, 5_000) {
            return Err(());
        }
    }
    Ok(())
}

fn start(command: [u8; 4], size: u32, flags: u32) -> Transfer {
    wait(BUSY, 0)?;
    write16(NTR, 0x8000);
    write32(NTR + 8, u32::from_le_bytes(command));
    write32(NTR + 12, size.swap_bytes());
    write32(CNT, BUSY | NORMAL | flags);
    Ok(())
}

pub fn command(op: u8, ep: u8, arg: u8, len: u32) -> Transfer {
    start([0xe8, op, ep, arg], len, 0)?;
    wait(BUSY, 0)?;
    usb_settle();
    Ok(())
}

pub fn event() -> Transfer<u32> {
    start([0xeb, 0, 0, 0], 0, WORD)?;
    wait(READY, READY)?;
    let value = read32(FIFO);
    wait(BUSY, 0)?;
    if value == u32::MAX {
        return Err(());
    }
    Ok(value & 0x7fff_ffff)
}

pub fn send(bytes: &[u8]) -> Transfer {
    let mut packet = [0u8; 64];
    packet[..bytes.len()].copy_from_slice(bytes);
    start([0xe9, 0, 0x80, 0], bytes.len() as u32, BLOCK | TX)?;
    // Match the loader's separate E9 staging and E8 start, even for a ZLP.
    for chunk in packet.chunks_exact(4) {
        wait(READY, READY)?;
        write32(FIFO, u32::from_le_bytes(chunk.try_into().unwrap()));
    }
    for _ in 16..128 {
        wait(READY, READY)?;
        write32(FIFO, 0);
    }
    wait(BUSY, 0)?;
    usb_settle();
    command(0x10, 0x80, 0, bytes.len() as u32)
}

pub fn receive() -> Transfer<[u8; 64]> {
    let mut data = [0; 64];
    start([0xea, 0, 0, 0], 0, BLOCK)?;
    for chunk in data.chunks_exact_mut(4) {
        wait(READY, READY)?;
        chunk.copy_from_slice(&read32(FIFO).to_le_bytes());
    }
    for _ in 16..128 {
        wait(READY, READY)?;
        let _ = read32(FIFO);
    }
    wait(BUSY, 0)?;
    Ok(data)
}
