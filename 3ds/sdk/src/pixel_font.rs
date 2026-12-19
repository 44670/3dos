// SPDX-License-Identifier: GPL-3.0-only
//! Optional 12-pixel CJK text. The packed glyphs retain the SIL OFL 1.1.
//! See vendor/fusion-pixel/NOTICES.txt for the complete font notices.

use three_dos_core::RotatedCanvas;

const DATA: &[u8] = include_bytes!("../../../vendor/fusion-pixel/mono12.bin");
pub const HEIGHT: usize = 12;

/// Rows run from top to bottom, with bit 11 at the left edge.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
pub struct Glyph {
    pub advance: u8,
    pub rows: [u16; HEIGHT],
}

fn triple(bytes: &[u8]) -> u32 {
    u32::from_be_bytes([0, bytes[0], bytes[1], bytes[2]])
}

fn lookup(ch: char) -> Option<Glyph> {
    let (records, _) = DATA.as_chunks::<21>();
    let index = records
        .binary_search_by_key(&(ch as u32), |record| triple(record) >> 1)
        .ok()?;
    let record = &records[index];
    let mut rows = [0; HEIGHT];
    for (pair, source) in rows.chunks_exact_mut(2).zip(record[3..].chunks_exact(3)) {
        let bits = triple(source);
        pair[0] = (bits >> 12) as u16;
        pair[1] = (bits & 0xfff) as u16;
    }
    Some(Glyph {
        advance: if record[2] & 1 == 0 { 6 } else { 12 },
        rows,
    })
}

/// Look up one Unicode scalar without allocating or touching the SD card.
pub fn glyph(ch: char) -> Option<Glyph> {
    #[cfg(target_arch = "arm")]
    crate::hw::core0();
    lookup(ch)
}

fn render(
    canvas: &mut RotatedCanvas<'_>,
    left: i32,
    mut y: i32,
    scale: i32,
    color: u16,
    text: &str,
) {
    let mut x = left;
    for ch in text.chars() {
        if matches!(ch, '\n' | '\r') {
            x = left;
            if ch == '\n' {
                y = y.saturating_add(HEIGHT as i32 * scale);
            }
            continue;
        }
        let glyph = lookup(ch).unwrap_or(Glyph {
            advance: 12,
            rows: [
                0xfff, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0x801, 0xfff,
            ],
        });
        for (row, mut bits) in glyph.rows.into_iter().enumerate() {
            while bits != 0 {
                let col = 11 - bits.trailing_zeros() as i32;
                let px = x.saturating_add(col * scale);
                let py = y.saturating_add(row as i32 * scale);
                if scale == 1 {
                    canvas.pixel(px, py, color);
                } else {
                    canvas.fill(px, py, scale, scale, color);
                }
                bits &= bits - 1;
            }
        }
        x = x.saturating_add(i32::from(glyph.advance) * scale);
    }
}

/// Draw UTF-8 on the selected back page. Unsupported characters get a box.
#[cfg(target_arch = "arm")]
pub fn draw(screen: u32, x: i32, y: i32, scale: u32, color: u16, text: &str) -> bool {
    crate::hw::core0();
    if !(1..=32).contains(&scale) {
        return false;
    }
    crate::ffi::draw(screen, |canvas| {
        render(canvas, x, y, scale as i32, color, text)
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn packed_records_are_ordered_and_fit_their_cells() {
        let (records, tail) = DATA.as_chunks::<21>();
        assert!(tail.is_empty());
        assert_eq!(records.len(), 26755);
        let mut last = 0;
        for record in records {
            let code = triple(record) >> 1;
            assert!(code > last);
            last = code;
            let g = glyph(char::from_u32(code).unwrap()).unwrap();
            assert!(g.rows.iter().all(|row| row & (0xfff >> g.advance) == 0));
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
}
