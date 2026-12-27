// SPDX-License-Identifier: GPL-3.0-only
//! Temporary lower screen for synchronous saves. Preserve all visible buffers.
use super::{BOTTOM_WIDTH, Canvas, EYE_BYTES, HEIGHT, PDC, RIGHT, SCAN_LIMIT_US, TopMode, latched};
use crate::{ffi, font, fs::Error, hw::*};

#[repr(C, align(32))]
struct Page([u16; BOTTOM_WIDTH * HEIGHT]);
const _: () = assert!(size_of::<Page>() <= EYE_BYTES);

// Linked only by games using the save writer. Keep the picture alive even
// if the application is interrupted while the LCD is scanning it.
#[unsafe(link_section = ".bss.d3_private.save_screen")]
static mut NOTICE: Page = Page([0; BOTTOM_WIDTH * HEIGHT]);

#[inline(never)]
fn draw(creating: bool, page: *mut Page) -> u32 {
    let mut c = Canvas::new(
        unsafe { &mut (*page).0 },
        BOTTOM_WIDTH as u16,
        HEIGHT as u16,
        HEIGHT,
    )
    .unwrap();
    const INK: u16 = 0x1106;
    const GOLD: u16 = 0xfe49;
    const PAPER: u16 = 0xffde;
    c.clear(INK);
    // Memory card with a clipped corner, contacts and a down arrow.
    c.fill(138, 44, 44, 52, GOLD);
    for row in 0..10 {
        c.fill(138, 44 + row, 10 - row, 1, INK);
    }
    for x in (150..178).step_by(6) {
        c.fill(x, 48, 3, 8, INK);
    }
    c.fill(141, 61, 38, 32, INK);
    c.fill(157, 66, 6, 15, GOLD);
    for row in 0..11 {
        c.fill(149 + row, 77 + row, 22 - 2 * row, 1, GOLD);
    }
    let mut line = |y, color, text: &[u8]| {
        c.text(161 - 6 * text.len() as i32, y, 2, color, text, font::glyph);
    };
    line(
        117,
        PAPER,
        if creating {
            b"Creating save file"
        } else {
            b"Updating save file"
        },
    );
    line(159, GOLD, b"Please do not power off.");
    clean(page.addr(), size_of::<Page>());
    page.addr() as u32
}

fn select(slot: usize) -> bool {
    for p in PDC {
        write32(p + 0x78, 0x70000 | slot as u32);
    }
    dsb();
    let start = now();
    while !latched(slot) {
        if elapsed(start, SCAN_LIMIT_US) {
            return false;
        }
    }
    dsb();
    true
}

const PAGES: [usize; 3] = [PDC[0] + 0x68, PDC[0] + 0x94, PDC[1] + 0x68];

pub(crate) struct Notice {
    slot: usize,
    previous: [u32; 3],
}

impl Notice {
    pub(crate) fn show(creating: bool) -> Result<Self, Error> {
        Self::show_on::<false>(creating)
    }

    pub(crate) fn show_2d(creating: bool) -> Result<Self, Error> {
        Self::show_on::<true>(creating)
    }

    // Specialize the choice so the mono writer never references NOTICE.
    fn show_on<const MONO: bool>(creating: bool) -> Result<Self, Error> {
        let slot = ffi::video(|v| {
            if v.borrowed || (MONO && v.mode != TopMode::Mono) {
                return Err(Error::Busy);
            }
            let start = now();
            while !v.ready() || !latched(v.back ^ 1) {
                if elapsed(start, SCAN_LIMIT_US) {
                    return Err(Error::Busy);
                }
            }
            Ok(v.back)
        })?;
        let notice = Self {
            slot,
            previous: PAGES.map(|reg| read32(reg + slot * 4)),
        };
        // Keep both eyes on the current game image, including VRAM scanout.
        // Mono never exposes the right-eye buffer. Its storage remains
        // reserved even on a failed swap until Video::ready permits reuse.
        let page = if MONO {
            TopMode::Stereo.address(RIGHT, slot) as *mut Page
        } else {
            &raw mut NOTICE
        };
        let lower = draw(creating, page);
        for reg in &PAGES[..2] {
            write32(reg + slot * 4, read32(reg + (slot ^ 1) * 4));
        }
        write32(PAGES[2] + slot * 4, lower);
        dsb();
        if !select(slot) {
            return Err(Error::Busy);
        }
        Ok(notice)
    }
}

impl Drop for Notice {
    fn drop(&mut self) {
        if !select(self.slot ^ 1) {
            // Keep the scanout buffer alive. The next presentation must
            // wait for the requested latch and rebind the temporary slot.
            ffi::video(|v| {
                v.pending = true;
                v.vram_pages |= 1 << self.slot;
            });
            return;
        }
        for (reg, address) in PAGES.into_iter().zip(self.previous) {
            write32(reg + self.slot * 4, address);
        }
        dsb();
    }
}
