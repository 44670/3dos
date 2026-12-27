// SPDX-License-Identifier: GPL-3.0-only
//! Direct resident lookup for the optional indexed Mono 12 library.
//! The original glyphs retain the SIL OFL 1.1. See vendor/fusion-pixel/NOTICES.txt.
use super::{Glyph, Record, unpack, width};

#[repr(align(4))]
struct Aligned<const N: usize>([u8; N]);

macro_rules! aligned_records {
    ($path:literal, $width:literal) => {{
        const SIZE: usize = include_bytes!(concat!(env!("OUT_DIR"), $path)).len();
        static TABLE: Aligned<SIZE> = Aligned(*include_bytes!(concat!(env!("OUT_DIR"), $path)));
        TABLE.0.as_chunks::<$width>().0
    }};
}

const PAGES: &[[u8; 2]] = aligned_records!("/pages12.bin", 2);
const GROUPS: &[[u8; 4]] = aligned_records!("/groups12.bin", 4);
const BITMAPS: &[[u8; 16]] = aligned_records!("/indexed12.bin", 16);
const FULL: &[Record] = aligned_records!("/full12.bin", 21);

fn bitmap(code: u32) -> Option<&'static [u8; 16]> {
    let page = u16::from_le_bytes(*PAGES.get((code >> 8) as usize)?);
    let group = u32::from_le_bytes(GROUPS[usize::from(page) + ((code >> 4) & 15) as usize]);
    let mask = group >> 16;
    let bit = 1 << (code & 15);
    if mask & bit == 0 {
        return None;
    }
    let rank = (mask & (bit - 1)).count_ones();
    Some(&BITMAPS[((group & 0xffff) + rank) as usize])
}

pub(super) fn advance(code: u32) -> Option<u8> {
    bitmap(code).map(|bytes| width(code, bytes[15] & 2 != 0))
}

pub(super) fn glyph(code: u32) -> Option<Glyph> {
    let words = bitmap(code)?.as_chunks::<4>().0;
    let last = u32::from_le_bytes(words[3]);
    if last & (1 << 31) != 0 {
        return Some(unpack(&FULL[u32::from_le_bytes(words[0]) as usize]));
    }
    let mut rows = [0; 12];
    let first = |word: u32| ((word << 1) & 0xffe) as u16;
    let second = |word: u32| ((word >> 10) & 0xffe) as u16;
    for (i, chunk) in rows[1..10].chunks_exact_mut(3).enumerate() {
        let word = u32::from_le_bytes(words[i]);
        chunk[0] = first(word);
        chunk[1] = second(word);
        chunk[2] = ((word >> 20) & 0xffc | (last >> (21 + i)) & 2) as u16;
    }
    rows[10] = first(last);
    rows[11] = second(last);
    Some(Glyph {
        advance: width(code, last & (1 << 25) != 0),
        rows,
    })
}

#[cfg(test)]
#[test]
fn index_matches_all_original_bitmaps_and_gaps() {
    let mut records = super::RECORDS.iter().peekable();
    for code in 0..=char::MAX as u32 {
        let expected = records
            .next_if(|r| super::triple(*r) >> 1 == code)
            .map(unpack);
        assert_eq!(advance(code), expected.map(|g| g.advance), "U+{code:04X}");
        assert_eq!(glyph(code), expected, "U+{code:04X}");
    }
    assert!(records.next().is_none());
    let bytes = size_of_val(PAGES) + size_of_val(GROUPS) + size_of_val(BITMAPS) + size_of_val(FULL);
    assert!(bytes < super::DATA.len());
}
