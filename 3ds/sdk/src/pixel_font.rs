// SPDX-License-Identifier: GPL-3.0-only
//! Optional 12-pixel CJK text. The packed glyphs retain the SIL OFL 1.1.
//! See vendor/fusion-pixel/NOTICES.txt for the complete font notices.

use three_dos_core::RotatedCanvas;

const DATA: &[u8] = include_bytes!("../../../vendor/fusion-pixel/mono12.bin");
pub const HEIGHT: usize = 12;

#[cfg(feature = "indexed-font")]
#[path = "font_index.rs"]
mod indexed;
#[path = "font_sd.rs"]
mod sd;

/// Rows run from top to bottom, with bit 11 at the left edge.
#[repr(C)]
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Glyph {
    pub advance: u8,
    pub rows: [u16; HEIGHT],
}

const MISSING: Glyph = Glyph {
    advance: 12,
    rows: [
        0xfff, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0xfff,
    ],
};

const fn triple(bytes: &[u8]) -> u32 {
    u32::from_be_bytes([0, bytes[0], bytes[1], bytes[2]])
}

type Record = [u8; 21];
const RECORDS: &[Record] = DATA.as_chunks::<21>().0;

fn find(records: &[Record], code: u32) -> Option<&Record> {
    let index = records
        .binary_search_by_key(&code, |record| triple(record) >> 1)
        .ok()?;
    Some(&records[index])
}

fn advance(record: &Record) -> u8 {
    width(triple(record) >> 1, record[2] & 1 != 0)
}

fn width(code: u32, wide: bool) -> u8 {
    match code {
        0x302a..=0x302d | 0x3099..=0x309a => 0,
        _ if !wide => 6,
        _ => 12,
    }
}

fn unpack(record: &Record) -> Glyph {
    let mut rows = [0; HEIGHT];
    for (pair, source) in rows.chunks_exact_mut(2).zip(record[3..].chunks_exact(3)) {
        let bits = triple(source);
        pair[0] = (bits >> 12) as u16;
        pair[1] = (bits & 0xfff) as u16;
    }
    Glyph {
        advance: advance(record),
        rows,
    }
}

/// Look up one Unicode scalar without allocating or touching the SD card.
pub fn glyph(ch: char) -> Option<Glyph> {
    #[cfg(target_arch = "arm")]
    crate::hw::core0();
    resident_glyph(ch as u32)
}

#[cfg(feature = "indexed-font")]
use indexed::{advance as resident_advance, glyph as resident_glyph};

#[cfg(not(feature = "indexed-font"))]
fn resident_glyph(code: u32) -> Option<Glyph> {
    find(RECORDS, code).map(unpack)
}

#[cfg(not(feature = "indexed-font"))]
fn resident_advance(code: u32) -> Option<u8> {
    find(RECORDS, code).map(advance)
}

/// Return the widest line and total line height in pixels. Empty text is 0 x 0.
pub fn measure(text: &str, scale: u32) -> Option<(u32, u32)> {
    #[cfg(target_arch = "arm")]
    crate::hw::core0();
    if !(1..=32).contains(&scale) {
        return None;
    }
    let (mut width, mut line) = (0u32, 0u32);
    let mut lines = u32::from(!text.is_empty());
    for ch in text.chars() {
        if matches!(ch, '\n' | '\r') {
            line = 0;
            lines += u32::from(ch == '\n');
        } else {
            let step = resident_advance(ch as u32).unwrap_or(MISSING.advance);
            line = line.checked_add(u32::from(step) * scale)?;
            width = width.max(line);
        }
    }
    Some((width, lines.checked_mul(HEIGHT as u32 * scale)?))
}

fn paint(canvas: &mut RotatedCanvas<'_>, x: i32, y: i32, scale: i32, color: u16, glyph: &Glyph) {
    // The LCD stores each column bottom to top. Skip empty columns.
    let columns = glyph.rows.iter().fold(0, |mask, row| mask | row);
    for col in 0..12 {
        let bit = 0x800 >> col;
        if columns & bit == 0 {
            continue;
        }
        let px = x.saturating_add(col * scale);
        for (row, bits) in glyph.rows.iter().enumerate().rev() {
            if bits & bit == 0 {
                continue;
            }
            let py = y.saturating_add(row as i32 * scale);
            if scale == 1 {
                canvas.pixel(px, py, color);
            } else {
                canvas.fill(px, py, scale, scale, color);
            }
        }
    }
}

fn render(
    canvas: &mut RotatedCanvas<'_>,
    left: i32,
    mut y: i32,
    scale: i32,
    color: u16,
    text: &str,
) {
    let (mut x, mut base) = (left, left);
    for ch in text.chars() {
        if matches!(ch, '\n' | '\r') {
            x = left;
            base = left;
            if ch == '\n' {
                y = y.saturating_add(HEIGHT as i32 * scale);
            }
            continue;
        }
        let glyph = resident_glyph(ch as u32).unwrap_or(MISSING);
        if glyph.advance != 0 {
            base = x;
            x = x.saturating_add(i32::from(glyph.advance) * scale);
        }
        paint(canvas, base, y, scale, color, &glyph);
    }
}

/// Draw UTF-8 on the selected back page. Unsupported characters get a box.
#[cfg(target_arch = "arm")]
pub fn draw(screen: u32, x: i32, y: i32, scale: u32, color: u16, text: &str) -> bool {
    crate::hw::core0();
    (1..=32).contains(&scale)
        && crate::ffi::draw(screen, |canvas| {
            render(canvas, x, y, scale as i32, color, text)
        })
}

/// Draw a caller-owned glyph without linking the font table.
#[cfg(target_arch = "arm")]
pub fn draw_glyph(screen: u32, x: i32, y: i32, scale: u32, color: u16, glyph: &Glyph) -> bool {
    crate::hw::core0();
    (1..=32).contains(&scale)
        && crate::ffi::draw(screen, |canvas| {
            paint(canvas, x, y, scale as i32, color, glyph)
        })
}

#[cfg(target_arch = "arm")]
pub fn draw_codepoint(screen: u32, x: i32, y: i32, scale: u32, color: u16, ch: char) -> bool {
    crate::hw::core0();
    draw_glyph(screen, x, y, scale, color, &glyph(ch).unwrap_or(MISSING))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn packed_records_are_ordered_and_fit_their_cells() {
        let (records, tail) = DATA.as_chunks::<21>();
        assert!(tail.is_empty());
        assert_eq!(records.len(), 37939);
        let mut last = 0;
        for record in records {
            let code = triple(record) >> 1;
            assert!(code > last);
            last = code;
            let g = glyph(char::from_u32(code).unwrap()).unwrap();
            assert!(matches!(g.advance, 0 | 6 | 12));
            assert!(
                g.rows
                    .iter()
                    .all(|row| *row < 4096 && (g.advance != 6 || row & 63 == 0))
            );
        }
        assert_eq!(glyph('A').unwrap().advance, 6);
        assert_eq!(
            glyph('\u{4e2d}').unwrap().rows,
            [0, 64, 64, 4094, 2114, 2114, 2114, 4094, 64, 64, 64, 64]
        );
        assert_eq!(glyph('\u{30021}').unwrap().advance, 12);
        assert_eq!(glyph('\u{10ffff}'), None);
    }

    #[test]
    fn mixed_width_clipping_and_fallback() {
        let mut pixels = [0u16; 18 * 24];
        let mut canvas = RotatedCanvas::new(&mut pixels, 18, 24, 24).unwrap();
        render(&mut canvas, 0, 0, 1, 2, "A\u{4e2d}\r\n\u{10ffff}");
        render(&mut canvas, i32::MAX, i32::MIN, 32, 3, "A\nB");
        render(&mut canvas, -23, -23, 2, 4, "\u{10ffff}");
        assert_eq!(pixels[23], 4);
        assert_eq!(pixels[2 * 24 + 21], 2);
        assert_eq!(pixels[6 * 24 + 20], 2);
        assert_eq!(pixels[17 * 24 + 20], 0);
        assert_eq!(pixels[11], 2);
        assert!(!pixels.contains(&3));
    }

    #[test]
    fn cjk_coverage_and_measurement() {
        for code in 0xac00..=0xd7a3 {
            let glyph = glyph(char::from_u32(code).unwrap()).unwrap();
            assert_eq!(glyph.advance, 12);
            assert_ne!(glyph.rows, [0; 12]);
        }
        for ch in "简体中文繁體日本語かなカナ한글\u{30021}\u{3031}\u{3032}".chars() {
            assert_eq!(glyph(ch).unwrap().advance, 12);
        }
        assert_eq!(measure("A中한\r\nか\u{3099}", 2), Some((60, 48)));
        assert_eq!(measure("한글\rA\n", 1), Some((24, 24)));
        assert_eq!(measure("\u{10ffff}", 32), Some((384, 384)));
        assert_eq!(measure("", 1), Some((0, 0)));
        assert_eq!(measure("A", 33), None);
        let mut pixels = [0u16; 12 * 12];
        let mut canvas = RotatedCanvas::new(&mut pixels, 12, 12, 12).unwrap();
        render(&mut canvas, 0, 0, 1, 1, "か\u{3099}");
        for (y, (base, mark)) in glyph('か')
            .unwrap()
            .rows
            .iter()
            .zip(glyph('\u{3099}').unwrap().rows)
            .enumerate()
        {
            for x in 0..12 {
                assert_eq!(pixels[x * 12 + 11 - y], ((base | mark) >> (11 - x)) & 1);
            }
        }
    }
}
