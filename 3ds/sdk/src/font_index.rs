// SPDX-License-Identifier: GPL-3.0-only
//! Direct resident lookup for the optional indexed Mono 12 library.
//! The original glyphs retain the SIL OFL 1.1. See vendor/fusion-pixel/NOTICES.txt.
#[cfg(test)]
use super::unpack;
use super::{Glyph, width};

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
const BITMAPS: &[[u8; 6]] = aligned_records!("/indexed12.bin", 6);
const STRIPS: &[[u8; 6]] = aligned_records!("/strips12.bin", 6);

fn bitmap(code: u32) -> Option<&'static [u8; 6]> {
    let page = u16::from_le_bytes(*PAGES.get((code >> 8) as usize)?);
    let group = u32::from_le_bytes(GROUPS[usize::from(page) + ((code >> 4) & 15) as usize]);
    let mask = group >> 16;
    let bit = 1 << (code & 15);
    if mask & bit == 0 {
        return None;
    }
    // ARM11 has no popcount. Most glyphs belong to complete groups.
    let rank = if mask == 0xffff {
        code & 15
    } else {
        (mask & (bit - 1)).count_ones()
    };
    Some(&BITMAPS[((group & 0xffff) + rank) as usize])
}

pub(super) fn advance(code: u32) -> Option<u8> {
    bitmap(code).map(|bytes| width(code, bytes[1] & 0x80 != 0))
}

fn words(bytes: &[u8; 6]) -> [u16; 3] {
    // Keep the two-byte alignment visible to the ARM backend.
    let words = bytes.as_chunks::<2>().0;
    core::array::from_fn(|i| u16::from_le_bytes(words[i]))
}

pub(super) fn glyph(code: u32) -> Option<Glyph> {
    // The first two references carry the width and orientation flags.
    let refs = words(bitmap(code)?);
    let strips = refs.map(|id| words(&STRIPS[usize::from(id & 0x7fff)]));
    let mut rows = [0; 12];
    if refs[1] & 0x8000 != 0 {
        let [right, middle, left] = strips;
        for (band, chunk) in rows.chunks_exact_mut(4).enumerate() {
            for (i, row) in chunk.iter_mut().enumerate() {
                let shift = i * 4;
                *row = ((right[band] >> shift) & 15)
                    | (((middle[band] >> shift) & 15) << 4)
                    | (((left[band] >> shift) & 15) << 8);
            }
        }
    } else {
        for ([a, b, c], chunk) in strips.into_iter().zip(rows.chunks_exact_mut(4)) {
            chunk[0] = a & 0xfff;
            chunk[1] = b & 0xfff;
            chunk[2] = c & 0xfff;
            chunk[3] = a >> 12 | ((b >> 8) & 0xf0) | ((c >> 4) & 0xf00);
        }
    }
    Some(Glyph {
        advance: width(code, refs[0] & 0x8000 != 0),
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
    let bytes =
        size_of_val(PAGES) + size_of_val(GROUPS) + size_of_val(BITMAPS) + size_of_val(STRIPS);
    assert!(bytes < super::DATA.len());
}
