// SPDX-License-Identifier: GPL-3.0-only
//! Convert a packed RGB565 image to the 3DS LCD's rotated layout.

pub const HEIGHT: usize = 240;

pub fn copy(dest: &mut [u16], src: &[u16]) -> bool {
    match dest.len() / HEIGHT {
        320 => rotate::<320>(dest, src),
        400 => rotate::<400>(dest, src),
        800 => rotate::<800>(dest, src),
        _ => false,
    }
}

// Keep all source offsets constant inside the tile loop on ARM11.
fn rotate<const WIDTH: usize>(dest: &mut [u16], src: &[u16]) -> bool {
    const { assert!(WIDTH.is_multiple_of(2) && HEIGHT.is_multiple_of(8)) }
    if dest.len() != WIDTH * HEIGHT || src.len() != dest.len() {
        return false;
    }
    let from = src.as_ptr().cast::<u32>();
    let to = dest.as_mut_ptr().cast::<u32>();
    if !cfg!(target_endian = "little") || !from.is_aligned() || !to.is_aligned() {
        for (x, column) in dest.chunks_exact_mut(HEIGHT).enumerate() {
            for (y, pixel) in column.iter_mut().rev().enumerate() {
                *pixel = src[y * WIDTH + x];
            }
        }
        return true;
    }

    // Eight source rows occupy at most 12.5 KiB. Each 2 x 8 tile reads
    // adjacent horizontal pairs and writes four words to each LCD column.
    let stride = WIDTH / 2;
    for y in (0..HEIGHT).step_by(8) {
        for pair in 0..stride {
            // Both slices are disjoint, word aligned and exactly width * 240
            // pixels. All widths are even and 240 is a multiple of eight.
            // The last read is on row y+7. Each output pair of columns spans
            // HEIGHT words, with the second column starting halfway through.
            unsafe {
                let input = from.add(y * stride + pair);
                let output = to.add(pair * HEIGHT + (HEIGHT - 8 - y) / 2);
                for i in 0..4 {
                    let lower = input.add((7 - i * 2) * stride).read();
                    let upper = input.add((6 - i * 2) * stride).read();
                    output.add(i).write((lower & 0xffff) | (upper << 16));
                    output
                        .add(i + HEIGHT / 2)
                        .write((lower >> 16) | (upper & 0xffff_0000));
                }
            }
        }
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn aligned_and_halfword_frames_match_the_lcd_layout() {
        for w in [320, 400, 800] {
            let n = w * HEIGHT;
            let data: Vec<u16> = (0..n + 1)
                .map(|i| (i ^ ((i >> 16) * 0x4df3)) as u16)
                .collect();
            for src in [&data[..n], &data[1..]] {
                for offset in [1, 2] {
                    let mut dst = vec![0xa5a5; n + 4];
                    assert!(copy(&mut dst[offset..offset + n], src));
                    for x in 0..w {
                        for y in 0..HEIGHT {
                            assert_eq!(dst[offset + x * HEIGHT + HEIGHT - 1 - y], src[y * w + x]);
                        }
                    }
                    assert!(
                        dst[..offset]
                            .iter()
                            .chain(&dst[offset + n..])
                            .all(|&p| p == 0xa5a5)
                    );
                }
            }
        }
    }

    #[test]
    fn mismatched_frames_leave_destination_intact() {
        let n = 400 * HEIGHT;
        let src = vec![0x3456; n + 1];
        let mut dst = vec![0x1234; n + 1];
        for (a, b) in [
            (0, 0),
            (n, n - 1),
            (n, n + 1),
            (n + 1, n + 1),
            (n - HEIGHT, n - HEIGHT),
        ] {
            assert!(!copy(&mut dst[..a], &src[..b]));
        }
        assert!(dst.iter().all(|&p| p == 0x1234));
    }
}
