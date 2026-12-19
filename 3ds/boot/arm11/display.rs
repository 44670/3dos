// SPDX-License-Identifier: GPL-3.0-only
//! Minimal diagnostics on Luma's rotated BGR8 screen buffers.
use crate::{font::glyph, mail};
use core::ptr::write_volatile;

pub fn framebuffer(slot: usize) -> u32 {
    let addr = mail::read(slot);
    if (0x1800_0000..=0x1860_0000 - 400 * 240 * 3).contains(&addr) {
        addr
    } else {
        0
    }
}

fn text(fb: usize, x: usize, y: usize, s: &[u8], color: [u8; 3]) {
    for (i, &c) in s.iter().enumerate() {
        for (col, bits) in glyph(c).into_iter().chain([0]).enumerate() {
            for row in 0..7 {
                let pix = if bits & (1 << row) != 0 {
                    color
                } else {
                    [0; 3]
                };
                for dx in 0..2 {
                    let off = (x + i * 12 + col * 2 + dx) * 240 + 239 - y - row * 2;
                    for dy in 0..2 {
                        for (k, b) in pix.iter().enumerate() {
                            unsafe { write_volatile((fb + (off - dy) * 3 + k) as *mut u8, *b) };
                        }
                    }
                }
            }
        }
    }
}

fn frames(slots: [usize; 2], mut draw: impl FnMut(usize)) {
    let mut last = 0;
    for slot in slots {
        let fb = framebuffer(slot);
        if fb != 0 && fb != last {
            draw(fb as usize);
        }
        last = fb;
    }
}

pub fn init(usb: bool) {
    frames([mail::TOP_A, mail::TOP_B], |fb| {
        unsafe {
            core::ptr::write_bytes(fb as *mut u8, 0, 400 * 240 * 3);
        }
        text(fb, 16, 21, b"3DOS  /  ARM11 BOOT", [234, 214, 75]);
    });
    frames([mail::BOTTOM_A, mail::BOTTOM_B], |fb| {
        unsafe {
            core::ptr::write_bytes(fb as *mut u8, 0, 320 * 240 * 3);
        }
        if usb {
            text(fb, 16, 42, b"DSPICO USB", [234, 214, 75]);
            text(fb, 16, 68, b"VID CAFE  PID 3D05", [255; 3]);
        } else {
            text(fb, 16, 42, b"MENU PATH", [234, 214, 75]);
            text(fb, 16, 68, b"/3DOS/MENU.3DOX", [255; 3]);
        }
        text(fb, 16, 118, b"LOADER", [234, 214, 75]);
    });
    if !usb {
        hint("CHECKING SD");
    }
}

pub fn hint(message: &str) {
    let mut buf = [b' '; 24];
    for (dst, c) in buf.iter_mut().zip(message.bytes()) {
        *dst = c;
    }
    frames([mail::BOTTOM_A, mail::BOTTOM_B], |fb| {
        text(fb, 16, 144, &buf, [255; 3])
    });
}

pub fn progress(done: u32, total: u32) {
    let filled = (288u64 * done as u64 / u64::from(total.max(1))) as usize;
    frames([mail::BOTTOM_A, mail::BOTTOM_B], |fb| {
        for x in 0..288 {
            let rgb = if x < filled {
                [234, 214, 75]
            } else {
                [50, 46, 43]
            };
            for y in 182..188 {
                let address = fb + ((x + 16) * 240 + 239 - y) * 3;
                for (k, c) in rgb.into_iter().enumerate() {
                    unsafe {
                        write_volatile((address + k) as *mut u8, c);
                    }
                }
            }
        }
    });
}

pub fn line(slot: usize, title: &str, value: u32) {
    let mut buf = [b' '; 30];
    for (d, c) in buf[..21].iter_mut().zip(title.bytes()) {
        *d = c;
    }
    for i in 0..8 {
        buf[29 - i] = b"0123456789ABCDEF"[((value >> (i * 4)) & 15) as usize];
    }
    frames([mail::TOP_A, mail::TOP_B], |fb| {
        text(
            fb,
            16,
            59 + slot.min(5) * 30,
            &buf,
            if slot == 5 { [85, 120, 255] } else { [255; 3] },
        );
    });
}

pub fn clear_line(slot: usize) {
    frames([mail::TOP_A, mail::TOP_B], |fb| {
        text(fb, 16, 59 + slot.min(5) * 30, &[b' '; 30], [0; 3]);
    });
}

/// Select the chainloader's BGR8 buffers even after wide or stereo scanout.
fn show() {
    use crate::hw::write32;
    crate::hw::top_timing(false, false);
    for (pdc, a, b, format) in [
        (0x1040_0400, mail::TOP_A, mail::TOP_B, 0x80341),
        (0x1040_0500, mail::BOTTOM_A, mail::BOTTOM_B, 0x80301),
    ] {
        let first = framebuffer(a);
        let second = framebuffer(b);
        if first == 0 {
            continue;
        }
        let next = if second == 0 { first } else { second };
        write32(pdc + 0x68, first);
        write32(pdc + 0x6c, next);
        if a == mail::TOP_A {
            write32(pdc + 0x94, first);
            write32(pdc + 0x98, next);
        }
        write32(pdc + 0x70, format);
        write32(pdc + 0x90, 720);
        write32(pdc + 0x78, 0);
    }
    write32(0x1020_2204, 0);
    write32(0x1020_2a04, 0);
}

pub fn restore() {
    init(true);
    show();
}

pub fn power_message(failed: bool) {
    let error = failed.then_some(b"SD sync unconfirmed".as_slice());
    status_message(error);
}

#[allow(dead_code)]
pub fn exit_error(clean: bool) {
    status_message(Some(if clean {
        b"Cannot load menu.3dox"
    } else {
        b"SD sync unconfirmed"
    }));
}

fn status_message(error: Option<&[u8]>) {
    for (slots, width) in [
        ([mail::TOP_A, mail::TOP_B], 400),
        ([mail::BOTTOM_A, mail::BOTTOM_B], 320),
    ] {
        frames(slots, |fb| {
            unsafe { core::ptr::write_bytes(fb as *mut u8, 0, width * 240 * 3) };
            let centered =
                |y, msg: &[u8], color| text(fb, (width - 12 * msg.len()) / 2, y, msg, color);
            if let Some(message) = error {
                centered(99, message, [85, 120, 255]);
                centered(127, b"Press POWER to turn off", [255; 3]);
            } else {
                centered(113, b"Shutting down...", [255; 3]);
            }
        });
    }
    crate::hw::dsb();
    show();
}
