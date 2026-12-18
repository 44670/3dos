// SPDX-License-Identifier: MIT OR GPL-3.0-only
//! Clipped CPU drawing in logical top-left coordinates.

/// Rows run left to right, starting at the top.
pub type Canvas<'a> = Surface<'a, false>;

/// Columns run bottom to top, starting at the left.
pub type RotatedCanvas<'a> = Surface<'a, true>;

/// A borrowed RGB565 framebuffer. The layout is chosen at compile time.
pub struct Surface<'a, const ROTATED: bool> {
    pixels: &'a mut [u16],
    width: i32,
    height: i32,
    stride: usize,
}

impl<'a, const ROTATED: bool> Surface<'a, ROTATED> {
    /// Stride is measured in u16 pixels. Each row or column includes its padding.
    pub fn new(pixels: &'a mut [u16], width: u16, height: u16, stride: usize) -> Option<Self> {
        let (length, count) = if ROTATED {
            (height, width)
        } else {
            (width, height)
        };
        if length == 0 || count == 0 || stride < usize::from(length) {
            return None;
        }
        let used = stride.checked_mul(usize::from(count))?;
        Some(Self {
            pixels: pixels.get_mut(..used)?,
            width: i32::from(width),
            height: i32::from(height),
            stride,
        })
    }

    pub fn clear(&mut self, color: u16) {
        self.fill(0, 0, self.width, self.height, color);
    }

    #[inline]
    pub fn pixel(&mut self, x: i32, y: i32, color: u16) {
        if (0..self.width).contains(&x) && (0..self.height).contains(&y) {
            let offset = if ROTATED {
                x as usize * self.stride + (self.height - 1 - y) as usize
            } else {
                y as usize * self.stride + x as usize
            };
            self.pixels[offset] = color;
        }
    }

    pub fn fill(&mut self, x: i32, y: i32, w: i32, h: i32, color: u16) {
        let x0 = x.max(0);
        let x1 = x.saturating_add(w).min(self.width);
        let y0 = y.max(0);
        let y1 = y.saturating_add(h).min(self.height);
        if x0 >= x1 || y0 >= y1 {
            return;
        }
        let (first, last, lo, hi) = if ROTATED {
            (x0, x1, self.height - y1, self.height - y0)
        } else {
            (y0, y1, x0, x1)
        };
        let strips = &mut self.pixels[first as usize * self.stride..last as usize * self.stride];
        if lo == 0 && hi as usize == self.stride {
            strips.fill(color);
        } else {
            for strip in strips.chunks_exact_mut(self.stride) {
                strip[lo as usize..hi as usize].fill(color);
            }
        }
    }

    pub fn rect(&mut self, x: i32, y: i32, w: i32, h: i32, color: u16) {
        if w <= 0 || h <= 0 {
            return;
        }
        self.fill(x, y, w, 1, color);
        self.fill(x, y.saturating_add(h - 1), w, 1, color);
        self.fill(x, y, 1, h, color);
        self.fill(x.saturating_add(w - 1), y, 1, h, color);
    }

    pub fn circle(&mut self, x: i32, y: i32, radius: i32, color: u16) {
        if radius < 0 {
            return;
        }
        let left = x.saturating_sub(radius).max(0);
        let right = x.saturating_add(radius).min(self.width - 1);
        let squared = (radius as u64).pow(2);
        for col in left..=right {
            let dx = col.abs_diff(x) as u64;
            let dy = (squared - dx * dx).isqrt() as i32;
            let top = y.saturating_sub(dy).max(0);
            let bottom = y.saturating_add(dy).min(self.height - 1);
            if top <= bottom {
                self.fill(col, top, 1, bottom - top + 1, color);
            }
        }
    }

    pub fn line(&mut self, x0: i32, y0: i32, x1: i32, y1: i32, color: u16) {
        // Start the integer rasterizer at the first visible major-axis step.
        // Even an INT_MIN to INT_MAX diagonal is bounded by the longer side.
        let steep = x0.abs_diff(x1) < y0.abs_diff(y1);
        let ((mut a, mut b), (mut c, mut d), limit) = if steep {
            ((y0, x0), (y1, x1), self.height)
        } else {
            ((x0, y0), (x1, y1), self.width)
        };
        if a > c {
            core::mem::swap(&mut a, &mut c);
            core::mem::swap(&mut b, &mut d);
        }
        let first = a.max(0);
        let last = c.min(limit - 1);
        if first > last {
            return;
        }
        if a == c {
            self.pixel(x0, y0, color);
            return;
        }
        let span = a.abs_diff(c) as u64;
        let rise = b.abs_diff(d) as u64;
        let sign = if b > d { -1i64 } else { 1 };
        let skip = a.abs_diff(first) as u64 * rise + span / 2;
        let mut minor = i64::from(b) + (skip / span) as i64 * sign;
        let mut error = skip % span;
        for major in first..=last {
            if steep {
                self.pixel(minor as i32, major, color);
            } else {
                self.pixel(major, minor as i32, color);
            }
            error += rise;
            if error >= span {
                minor += sign;
                error -= span;
            }
        }
    }

    /// Draw a packed row-major image. A key of -1 makes all pixels opaque.
    /// Invalid dimensions, short input and invalid color keys leave the destination unchanged.
    pub fn blit(&mut self, x: i32, y: i32, w: i32, h: i32, src: &[u16], key: i32) {
        if w <= 0
            || h <= 0
            || !(-1..=65535).contains(&key)
            || (w as usize)
                .checked_mul(h as usize)
                .is_none_or(|n| n > src.len())
        {
            return;
        }
        let x0 = x.max(0);
        let x1 = x.saturating_add(w).min(self.width);
        let y0 = y.max(0);
        let y1 = y.saturating_add(h).min(self.height);
        if x0 >= x1 || y0 >= y1 {
            return;
        }
        if !ROTATED {
            let len = (x1 - x0) as usize;
            for row in y0..y1 {
                let start = (row - y) as usize * w as usize + (x0 - x) as usize;
                let dest = row as usize * self.stride + x0 as usize;
                let source_row = &src[start..start + len];
                let dest_row = &mut self.pixels[dest..dest + len];
                if key == -1 {
                    dest_row.copy_from_slice(source_row);
                } else {
                    for (dest, &color) in dest_row.iter_mut().zip(source_row) {
                        if i32::from(color) != key {
                            *dest = color;
                        }
                    }
                }
            }
            return;
        }
        for col in x0..x1 {
            let start = (y0 - y) as usize * w as usize + (col - x) as usize;
            let end = col as usize * self.stride + self.height as usize;
            let dest = &mut self.pixels[end - y1 as usize..end - y0 as usize];
            for (n, px) in dest.iter_mut().rev().enumerate() {
                let color = src[start + n * w as usize];
                if i32::from(color) != key {
                    *px = color;
                }
            }
        }
    }

    /// The glyph provider returns five columns per byte, bit zero at the top.
    pub fn text(
        &mut self,
        left: i32,
        mut y: i32,
        scale: u32,
        color: u16,
        text: &[u8],
        glyph: impl Fn(u8) -> [u8; 5],
    ) {
        if !(1..=32).contains(&scale) {
            return;
        }
        let s = scale as i32;
        let mut x = left;
        for &ch in text {
            if ch == b'\n' {
                x = left;
                y = y.saturating_add(8 * s);
                continue;
            }
            if ch == b'\r' {
                x = left;
                continue;
            }
            if x > -5 * s && x < self.width && y > -7 * s && y < self.height {
                for (i, mut bits) in glyph(ch).into_iter().enumerate() {
                    while bits != 0 {
                        let row = bits.trailing_zeros() as i32;
                        self.fill(x + i as i32 * s, y + row * s, s, s, color);
                        bits &= bits - 1;
                    }
                }
            }
            x = x.saturating_add(6 * s);
        }
    }
}

#[cfg(test)]
mod tests;
