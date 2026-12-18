// SPDX-License-Identifier: MIT OR GPL-3.0-only
extern crate std;
use super::{Canvas, RotatedCanvas, Surface};
use std::vec;
const HEIGHT: usize = 240;
const BOTTOM: usize = 320;
const TOP: usize = 400;

fn column_canvas(pixels: &mut [u16]) -> RotatedCanvas<'_> {
    let width = (pixels.len() / HEIGHT) as u16;
    RotatedCanvas::new(pixels, width, HEIGHT as u16, HEIGHT).unwrap()
}

fn at(x: usize, y: usize) -> usize {
    (x + 1) * HEIGHT - y - 1
}

#[test]
fn raster_is_rotated_bounded_and_clipped() {
    for w in [TOP, BOTTOM] {
        let mut pixels = vec![0; w * HEIGHT + 2];
        let mut c = column_canvas(&mut pixels[1..=w * HEIGHT]);
        c.fill(-3, -3, 4, 4, 1);
        c.rect(-1, -1, w as i32 + 1, 241, 2);
        c.line(i32::MIN, 120, i32::MAX, 120, 3);
        c.pixel(i32::MAX, 0, 4);
        assert_eq!(c.pixels[at(0, 0)], 1);
        assert_eq!(c.pixels[at(1, 0)], 0);
        assert_eq!(c.pixels[at(w - 1, 0)], 2);
        assert!(c.pixels.chunks_exact(HEIGHT).all(|col| col[119] == 3));
        assert_eq!(*c.pixels.first().unwrap(), 2);
        assert_eq!(pixels[0] | pixels[w * HEIGHT + 1], 0);
    }
}

#[test]
fn lines_reverse_consistently_even_across_the_i32_range() {
    let mut a = vec![0; HEIGHT * BOTTOM];
    let mut b = a.clone();
    for (x, y, u, v) in [
        (1, 20, 13, 8),
        (-400, 0, 900, 420),
        (9, 11, 9, 11),
        (0, 240, 0, -1),
        (i32::MIN, i32::MIN, i32::MAX, i32::MAX),
        (i32::MAX, 0, i32::MIN, 240),
    ] {
        a.fill(0);
        b.fill(0);
        column_canvas(&mut a).line(x, y, u, v, 7);
        column_canvas(&mut b).line(u, v, x, y, 7);
        assert!(a == b);
        assert!(a.contains(&7));
    }
}

#[test]
fn sprite_stride_color_key_and_edge_cropping() {
    let mut pixels = vec![9; HEIGHT * BOTTOM];
    let mut c = column_canvas(&mut pixels);
    c.blit(-1, -1, 3, 3, &[0, 1, 2, 3, 4, 5, 6, 7, 8], 5);
    assert_eq!(
        [
            c.pixels[at(0, 0)],
            c.pixels[at(1, 0)],
            c.pixels[at(0, 1)],
            c.pixels[at(1, 1)]
        ],
        [4, 9, 7, 8]
    );
    c.blit(319, 239, 2, 2, &[3, 4, 5, 6], -1);
    assert_eq!(c.pixels[at(319, 239)], 3);
}

#[test]
fn clipped_circles_and_scaled_ascii() {
    let mut pixels = vec![0; HEIGHT * TOP];
    let mut c = column_canvas(&mut pixels);
    c.circle(0, 0, 3, 3);
    assert_eq!(c.pixels[at(2, 2)], 3);
    assert_eq!(c.pixels[at(3, 2)], 0);
    c.circle(0, 0, i32::MAX, 1);
    assert!(c.pixels.iter().all(|&p| p == 1));
    c.circle(i32::MIN, 0, i32::MAX, 0);
    let glyph = |ch| if ch == b'A' { [2; 5] } else { [1; 5] };
    c.text(i32::MAX, i32::MAX, 1, 0, b"test\n", glyph);
    c.text(2, 2, 0, 0, b"abc", glyph);
    c.text(2, 2, 33, 0, b"abc", glyph);
    c.text(0, 0, 2, 4, b"A\nB", glyph);
    assert_eq!(c.pixels[at(0, 2)], 4);
    assert_eq!(c.pixels[at(1, 3)], 4);
    assert_eq!(c.pixels[at(0, 16)], 4);
    assert!(!c.pixels.contains(&0));
}

#[test]
fn invalid_buffers_and_short_sprites_are_rejected() {
    let mut pixels = [5; 24];
    assert!(Canvas::new(&mut pixels, 0, 4, 6).is_none());
    assert!(Canvas::new(&mut pixels, 5, 4, 4).is_none());
    assert!(Canvas::new(&mut pixels, 6, 4, 7).is_none());
    assert!(RotatedCanvas::new(&mut pixels, 4, 6, 4).is_none());
    assert!(RotatedCanvas::new(&mut pixels, 4, 1, usize::MAX).is_none());
    let mut screen = Canvas::new(&mut pixels, 5, 4, 6).unwrap();
    screen.blit(0, 0, 2, 2, &[1, 2, 3], -1);
    screen.blit(0, 0, i32::MAX, i32::MAX, &[1], -1);
    screen.blit(0, 0, 1, 1, &[1], 65536);
    assert_eq!(pixels, [5; 24]);
}

#[test]
fn layouts_match_without_touching_padding() {
    fn scene<const ROTATED: bool>(c: &mut Surface<'_, ROTATED>) {
        c.clear(0x1111);
        c.fill(1, -7, 13, 12, 0x2222);
        c.rect(7, 9, 22, 14, 0x3333);
        c.circle(5, 17, 6, 0x4444);
        c.line(-1, 1, 43, 38, 0x5555);
        c.line(1, -50, 29, 56, 0x6666);
        c.text(7, 4, 2, 0x7777, b"XY", |ch| [ch & 0x7f; 5]);
        c.pixel(1, 3, 0x1234);
        c.blit(-1, 3, 3, 2, &[1, 2, 3, 4, 5, 6], 3);
        c.blit(35, 20, 3, 2, &[6, 5, 4, 3, 2, 1], -1);
    }
    const W: usize = 37;
    const H: usize = 22;
    let mut rows = [0xface; 40 * H + 1];
    let mut columns = [0xface; 24 * W + 1];
    scene(&mut Canvas::new(&mut rows, W as u16, H as u16, 40).unwrap());
    scene(&mut RotatedCanvas::new(&mut columns, W as u16, H as u16, 24).unwrap());
    for y in 0..H {
        for x in 0..W {
            assert_eq!(rows[y * 40 + x], columns[x * 24 + H - 1 - y]);
        }
    }
    assert!(rows.chunks_exact(40).all(|row| row[W..] == [0xface; 3]));
    assert!(columns.chunks_exact(24).all(|col| col[H..] == [0xface; 2]));
    assert_eq!(rows[40 * H], 0xface);
    assert_eq!(columns[24 * W], 0xface);
    assert_eq!(&rows[120..122], &[2, 0x1234]);
    assert_eq!(&rows[875..877], &[3, 2]);
}
