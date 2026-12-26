// SPDX-License-Identifier: GPL-3.0-only
//! CSND playback from immutable, physically contiguous FCRAM samples.
#[cfg(target_arch = "arm")]
use crate::hw::*;

const CHANNELS: u32 = 32;
const CLOCK: u32 = 67_027_964;
const BASE: usize = 0x1010_3000;
#[cfg(target_arch = "arm")]
const ENABLE: u16 = 1 << 15;
#[cfg(target_arch = "arm")]
const PLAY: u16 = 1 << 14;

fn channel(index: u32) -> Option<usize> {
    (index < CHANNELS).then(|| BASE + 0x400 + index as usize * 32)
}

fn gain(volume: u8) -> u16 {
    ((u32::from(volume) * 0x8000 + 127) / 255) as u16
}

fn rate(hz: u32) -> u16 {
    0u16.wrapping_sub(((CLOCK + hz / 2) / hz) as u16)
}

fn sample_bytes(start: usize, samples: u32) -> Option<usize> {
    let bytes = samples.checked_mul(2)? as usize;
    if !(0x2000_0000..0x2800_0000).contains(&start)
        || start & 3 != 0
        || bytes == 0
        || bytes & 3 != 0
        || bytes >= 0x0800_0000
        || bytes > 0x2800_0000 - start
    {
        return None;
    }
    Some(bytes)
}

#[cfg(target_arch = "arm")]
pub fn mute() {
    write16(BASE + 2, 1);
    dsb();
}

#[cfg(target_arch = "arm")]
pub fn init() {
    stop_all();
    write16(BASE + 0x800, 0);
    write16(BASE + 0x810, 0);
    master(128);
    dsb();
    write16(BASE + 2, 0xc000); // Master and resampling enabled.
}

#[cfg(target_arch = "arm")]
pub fn master(volume: u8) {
    write16(BASE, gain(volume));
}

#[cfg(target_arch = "arm")]
pub fn volume(index: u32, left: u8, right: u8) {
    if let Some(ch) = channel(index) {
        let packed = (u32::from(gain(left)) << 16) | u32::from(gain(right));
        write32(ch + 4, packed);
        write32(ch + 8, packed);
    }
}

#[cfg(target_arch = "arm")]
pub fn stop(index: u32) {
    if let Some(ch) = channel(index) {
        write16(ch, 0);
        dsb();
    }
}

#[cfg(target_arch = "arm")]
pub fn stop_all() {
    for index in 0..CHANNELS {
        write16(BASE + 0x400 + index as usize * 32, 0);
    }
    dsb();
}

#[cfg(target_arch = "arm")]
pub fn playing(index: u32) -> bool {
    channel(index).is_some_and(|ch| read16(ch) & ENABLE != 0)
}

#[cfg(target_arch = "arm")]
fn start(index: u32, addr: usize, bytes: usize, hz: u32, mix: (u8, u8), mode: u16) {
    let ch = channel(index).unwrap();
    stop(index);
    write16(ch + 2, rate(hz));
    volume(index, mix.0, mix.1);
    write32(ch + 12, addr as u32);
    write32(ch + 16, bytes as u32);
    write32(ch + 20, addr as u32);
    write32(ch + 24, 0);
    write32(ch + 28, 0);
    dmb();
    write16(ch, ENABLE | mode);
    write16(ch, ENABLE | PLAY | mode);
}

#[cfg(target_arch = "arm")]
pub fn play<const CLEAN: bool>(
    index: u32,
    addr: usize,
    samples: u32,
    hz: u32,
    mix: (u8, u8),
    repeat: bool,
) -> bool {
    let Some(bytes) = sample_bytes(addr, samples) else {
        return false;
    };
    if channel(index).is_none() || !(1024..=48_000).contains(&hz) {
        return false;
    }
    if CLEAN {
        clean(addr, bytes);
    }
    // Signed PCM16, linear interpolation, either loop or one-shot.
    let mode = 0x1040 | if repeat { 0x400 } else { 0x800 };
    start(index, addr, bytes, hz, mix, mode);
    true
}

#[cfg(target_arch = "arm")]
pub fn tone(index: u32, hz: u32, mix: (u8, u8)) -> bool {
    if !(8..=13).contains(&index) || !(32..=16_384).contains(&hz) {
        return false;
    }
    start(index, 0, 0, hz * 32, mix, 0x3003);
    true
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn dma_limits() {
        assert_eq!(sample_bytes(0x27ff_fffc, 2), Some(4));
        assert_eq!(sample_bytes(0x27ff_fffc, 4), None);
        assert_eq!(sample_bytes(0x2000_0002, 32), None);
        assert_eq!(sample_bytes(0x2000_0000, 1), None);
        assert_eq!(sample_bytes(0x2000_0000, 0x8000_0002), None);
        assert_eq!(sample_bytes(0x1800_0000, 32), None);
        assert_eq!(sample_bytes(0x2000_0000, 0x400_0000), None);
        assert_eq!(channel(31), Some(0x1010_37e0));
        assert_eq!(channel(u32::MAX), None);
    }
    #[test]
    fn channel_units() {
        assert_eq!([gain(0), gain(128), gain(255)], [0, 16448, 32768]);
        assert_eq!(rate(32728), 0xf800);
        assert_eq!(rate(48_000), 65536u32.wrapping_sub(1396) as u16);
    }
}
