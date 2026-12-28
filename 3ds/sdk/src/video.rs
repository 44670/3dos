// SPDX-License-Identifier: GPL-3.0-only
//! RGB565 scanout from CPU pages in FCRAM or application pages in VRAM.
use crate::{ffi, hw::*, panel};
pub(crate) use three_dos_core::RotatedCanvas as Canvas;

pub use crate::rotate::HEIGHT;
pub const BOTTOM_WIDTH: usize = 320;
const TOP: u32 = 0;
const BOTTOM: u32 = 1;
const RIGHT: u32 = 2;
const PDC: [usize; 2] = [0x1040_0400, 0x1040_0500];
const BOTTOM_BYTES: usize = BOTTOM_WIDTH * HEIGHT * 2;
const EYE_BYTES: usize = 400 * HEIGHT * 2;
const PAGE: usize = BOTTOM_BYTES + 2 * EYE_BYTES;
// DMA size 3 is VRAM-only. The format belongs to the controller, so it
// must also work with the outgoing page during an FCRAM/VRAM handoff.
const LCD_BURST: u32 = 1 << 8;
const FORMAT_MASK: u32 = 0x377;
const BLANK: [usize; 2] = [0x1020_2204, 0x1020_2a04];
const RGB565: u32 = 2;
const DOUBLE_COLUMNS: u32 = 1 << 6;
const INTERLEAVE_AB: u32 = 1 << 5;
// Both LCDs normally wrap in about 16.7 ms. Allow for the panel timings
// and timer granularity before assuming a whole refresh has passed.
const SCAN_LIMIT_US: u32 = 18_000;

#[path = "save_screen.rs"]
pub(crate) mod save_screen;

unsafe extern "C" {
    static mut __d3_framebuffers: [u8; 2 * PAGE];
}

// Put the bottom screen first. In mono mode only the unused right eye
// follows the visible pixels, so one contiguous clean covers both screens.
fn page_base(page: usize) -> usize {
    (&raw mut __d3_framebuffers).addr() + page * PAGE
}

// +0x78 reads the request immediately. Bit 4 at +0x7c reports
// the latched slot. The controllers latch at different times.
fn latched(slot: usize) -> bool {
    PDC.iter()
        .all(|p| (read32(p + 0x7c) >> 4) & 1 == slot as u32)
}

#[repr(u32)]
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum TopMode {
    Mono = 0,
    Wide = 1,
    Stereo = 2,
}

impl TopMode {
    pub const fn width(self) -> usize {
        match self {
            Self::Wide => 800,
            _ => 400,
        }
    }

    fn width_of(self, screen: u32) -> usize {
        match screen {
            TOP => self.width(),
            BOTTOM => BOTTOM_WIDTH,
            RIGHT if self == Self::Stereo => 400,
            _ => 0,
        }
    }

    fn address(self, screen: u32, page: usize) -> usize {
        let offset = match screen {
            BOTTOM => 0,
            TOP => BOTTOM_BYTES,
            RIGHT if self == Self::Stereo => BOTTOM_BYTES + EYE_BYTES,
            _ => return 0,
        };
        page_base(page) + offset
    }

    fn top_bytes(self) -> usize {
        if self == Self::Mono {
            EYE_BYTES
        } else {
            2 * EYE_BYTES
        }
    }

    fn apply(self) {
        let pdc = PDC[0];
        let mode = match self {
            Self::Mono => DOUBLE_COLUMNS,
            Self::Wide => 0,
            Self::Stereo => INTERLEAVE_AB,
        };
        top_timing(self == Self::Wide, self == Self::Stereo);
        let format = (read32(pdc + 0x70) & !FORMAT_MASK) | LCD_BURST | RGB565 | mode;
        write32(pdc + 0x70, format);
        write32(pdc + 0x90, (HEIGHT * 2) as u32);
        for page in 0..2 {
            let second = if self == Self::Stereo { RIGHT } else { TOP };
            write32(pdc + 0x68 + page * 4, self.address(TOP, page) as u32);
            write32(pdc + 0x94 + page * 4, self.address(second, page) as u32);
        }
        dsb();
    }
}

pub(crate) struct Video {
    back: usize,
    mode: TopMode,
    panel: Option<panel::Panel>,
    slider_on: bool,
    borrowed: bool,
    vram_pages: u8,
    pending: bool,
    half_rate: bool,
    last_scan: Option<u32>,
}

impl Video {
    pub fn init() -> Self {
        let mut v = Self {
            back: 1,
            mode: TopMode::Mono,
            panel: None,
            slider_on: false,
            borrowed: false,
            vram_pages: 0,
            pending: false,
            half_rate: false,
            last_scan: None,
        };
        v.bind();
        v
    }

    fn bind(&mut self) {
        self.vram_pages = 0;
        self.pending = false;
        self.last_scan = None;
        for port in BLANK {
            write32(port, 1 << 24);
        }
        // This space is outside the 3DOX BSS. Initialize the two active
        // screen pairs before the display controllers can read them.
        for page in 0..2 {
            let base = page_base(page);
            let bytes = BOTTOM_BYTES + self.mode.top_bytes();
            unsafe { core::ptr::write_bytes(base as *mut u8, 0, bytes) };
            clean(base, bytes);
        }
        self.mode.apply();
        let port = PDC[1];
        write32(
            port + 0x70,
            (read32(port + 0x70) & !FORMAT_MASK) | LCD_BURST | RGB565,
        );
        write32(port + 0x90, (HEIGHT * 2) as u32);
        write32(port + 0x68, self.mode.address(BOTTOM, 0) as u32);
        write32(port + 0x6c, self.mode.address(BOTTOM, 1) as u32);
        for pdc in PDC {
            write32(pdc + 0x78, (self.back ^ 1) as u32);
        }
        dsb();
        wait_scanout();
        if self.mode == TopMode::Stereo && !self.enable_barrier() {
            self.mode = TopMode::Mono;
            self.mode.apply();
        }
        for port in BLANK {
            write32(port, 0);
        }
        dsb();
    }

    fn enable_barrier(&self) -> bool {
        self.panel.is_some_and(panel::enable)
    }

    fn panel_kind(&mut self) -> Option<panel::Panel> {
        if self.panel.is_none() {
            self.panel = panel::probe();
        }
        self.panel
    }

    fn supports_wide(&mut self) -> bool {
        matches!(
            self.panel_kind(),
            Some(panel::Panel::Old | panel::Panel::New)
        )
    }

    fn set_mode(&mut self, mode: TopMode) -> bool {
        if self.borrowed || !self.ready() || crate::events::exiting() {
            return false;
        }
        if self.mode == mode {
            return true;
        }
        if mode != TopMode::Mono && !self.supports_wide() {
            return false;
        }
        self.last_scan = None;
        write32(BLANK[0], 1 << 24);
        let old = self.mode;
        if old == TopMode::Stereo {
            panel::stop();
        }
        self.mode = mode;
        for page in 0..2 {
            let base = mode.address(TOP, page);
            unsafe { core::ptr::write_bytes(base as *mut u8, 0, mode.top_bytes()) };
            clean(base, mode.top_bytes());
        }
        mode.apply();
        write32(PDC[0] + 0x78, 0x70000 | (self.back ^ 1) as u32);
        dsb();
        let ok = wait_scanout() && (mode != TopMode::Stereo || self.enable_barrier());
        if !ok {
            // An explicit request for mono must always stop the barrier.
            self.mode = if mode == TopMode::Mono { mode } else { old };
            self.mode.apply();
            if self.mode == TopMode::Stereo && !self.enable_barrier() {
                self.mode = TopMode::Mono;
                self.mode.apply();
            }
        }
        write32(BLANK[0], 0);
        dsb();
        ok
    }

    pub fn width(&self, screen: u32) -> usize {
        self.mode.width_of(screen)
    }

    pub fn back_ptr(&mut self, screen: u32) -> *mut u16 {
        if self.borrowed || !self.ready() {
            return core::ptr::null_mut();
        }
        self.mode.address(screen, self.back) as *mut u16
    }

    pub fn back_pixels(&mut self, screen: u32) -> Option<&mut [u16]> {
        let width = self.width(screen);
        let ptr = self.back_ptr(screen);
        if ptr.is_null() || width == 0 {
            return None;
        }
        // Only the inactive page is borrowed and a draw cannot swap it.
        Some(unsafe { core::slice::from_raw_parts_mut(ptr, width * HEIGHT) })
    }

    pub fn canvas(&mut self, screen: u32) -> Option<Canvas<'_>> {
        let width = self.width(screen);
        Canvas::new(
            self.back_pixels(screen)?,
            width as u16,
            HEIGHT as u16,
            HEIGHT,
        )
    }

    pub fn begin(&mut self, top: u16, bottom: u16) {
        for (screen, color) in [(TOP, top), (BOTTOM, bottom), (RIGHT, top)] {
            if let Some(pixels) = self.back_pixels(screen) {
                pixels.fill(color);
            }
        }
    }

    pub fn present(&mut self) -> bool {
        self.swap(None, true)
    }

    fn ready(&mut self) -> bool {
        if self.pending {
            if !latched(self.back ^ 1) {
                return false;
            }
            dsb();
            self.pending = false;
            self.last_scan = self.half_rate.then(now);
        }
        true
    }

    // Measure from the last observed latch. At interval two the next
    // queue request belongs after the intervening refresh.
    fn due(&self) -> bool {
        self.last_scan
            .is_none_or(|last| elapsed(last, SCAN_LIMIT_US))
    }

    pub(crate) fn present_vram(
        &mut self,
        top: usize,
        right: usize,
        bottom: usize,
        wait: bool,
    ) -> bool {
        use crate::gpu::vram;
        if !vram(top, self.mode.width() * HEIGHT * 2)
            || (self.mode == TopMode::Stereo && !vram(right, EYE_BYTES))
            || (self.mode != TopMode::Stereo && right != 0)
            || (bottom != 0 && !vram(bottom, BOTTOM_BYTES))
        {
            return false;
        }
        self.swap(Some([top, right, bottom]), wait)
    }

    fn swap(&mut self, pages: Option<[usize; 3]>, wait: bool) -> bool {
        if self.borrowed || !self.ready() || (!wait && !self.due()) {
            return false;
        }
        if self.mode == TopMode::Stereo && self.panel == Some(panel::Panel::New) && panel::failed()
        {
            panel::stop();
            self.mode = TopMode::Mono;
            self.mode.apply();
        }
        // Only publish CPU-owned pages. Both displays swap together and only
        // the inactive slot may change addresses before the next latch.
        if pages.is_none() {
            clean(page_base(self.back), BOTTOM_BYTES + self.mode.top_bytes());
        } else if pages.is_some_and(|p| p[2] == 0) {
            clean(page_base(self.back), BOTTOM_BYTES);
        }
        if pages.is_some() || self.vram_pages != 0 {
            let i = self.back * 4;
            let [top, right, bottom] = pages.unwrap_or_else(|| {
                [
                    self.mode.address(TOP, self.back),
                    self.mode.address(RIGHT, self.back),
                    0,
                ]
            });
            let second = if self.mode == TopMode::Stereo {
                right
            } else {
                top
            };
            let lower = if bottom != 0 {
                bottom
            } else {
                page_base(self.back)
            };
            // A fixed pair of VRAM pages only needs the swap request after
            // both slots have been bound. Recheck after mode changes.
            for (reg, addr) in [
                (PDC[0] + 0x68 + i, top),
                (PDC[0] + 0x94 + i, second),
                (PDC[1] + 0x68 + i, lower),
            ] {
                if read32(reg) != addr as u32 {
                    write32(reg, addr as u32);
                }
            }
            self.vram_pages &= !(1 << self.back);
            self.vram_pages |= u8::from(pages.is_some()) << self.back;
        }
        // Publish after the intervening refresh. Rendering and cache work
        // count toward it, so a late frame can queue immediately.
        if wait {
            while !self.due() {}
        }
        for port in PDC {
            write32(port + 0x78, 0x70000 | self.back as u32);
        }
        dsb();
        self.back ^= 1;
        self.pending = !wait;
        let ok = !wait || wait_scanout();
        self.last_scan = (wait && ok && self.half_rate).then(now);
        ok
    }
}

/// Select one or two refreshes between swaps. The first swap after a
/// change targets the next refresh. Async swaps never wait.
#[unsafe(export_name = "d3_3ds_set_swap_interval")]
pub extern "C" fn set_swap_interval(interval: u32) -> bool {
    ffi::video(|v| {
        if !matches!(interval, 1 | 2) || v.borrowed || !v.ready() {
            return false;
        }
        if v.half_rate != (interval == 2) {
            v.half_rate = interval == 2;
            v.last_scan = None;
        }
        true
    })
}

/// Can the next swap queue now? Check the previous latch and the interval
/// separately so the application can draw and mix audio between them.
#[unsafe(export_name = "d3_3ds_present_due")]
pub extern "C" fn present_due() -> bool {
    ffi::video(|v| !v.borrowed && v.ready() && v.due())
}

/// Check both LCDs before recycling pages from a queued presentation.
#[unsafe(export_name = "d3_3ds_present_ready")]
pub extern "C" fn present_ready() -> bool {
    ffi::video(Video::ready)
}

/// Seed both back buffers from the last CPU frame before drawing an overlay.
/// Skip the unused right eye in mono mode. Never read GPU-owned VRAM.
#[unsafe(export_name = "d3_3ds_copy_front_to_back")]
pub extern "C" fn copy_front_to_back() -> bool {
    ffi::video(|v| {
        let front = v.back ^ 1;
        if v.borrowed || !v.ready() || v.vram_pages & (1 << front) != 0 {
            return false;
        }
        // The two slots are disjoint. Both LCDs have latched the front
        // slot and only core 0 can change the back slot or the top mode.
        unsafe {
            core::ptr::copy_nonoverlapping(
                page_base(front) as *const u8,
                page_base(v.back) as *mut u8,
                BOTTOM_BYTES + v.mode.top_bytes(),
            );
        }
        true
    })
}

/// Submit the CPU pages (all null) or the same VRAM pages as gpu::present.
/// # Safety
/// Keep both sets of pages intact until present_ready returns true.
#[unsafe(export_name = "d3_3ds_present_async")]
pub unsafe extern "C" fn present_async(
    top: *const u16,
    right: *const u16,
    bottom: *const u16,
) -> bool {
    ffi::video(|v| {
        if top.is_null() && right.is_null() && bottom.is_null() {
            v.swap(None, false)
        } else {
            v.present_vram(top.addr(), right.addr(), bottom.addr(), false)
        }
    })
}

/// Restore the cold boot ABI before handing ownership to a different image.
pub(crate) fn boot_display() {
    panel::stop();
    top_timing(false, false);
    for (port, first, format) in [
        (PDC[0], 0x1830_0000, 0x80341),
        (PDC[1], 0x1834_6500, 0x80301),
    ] {
        write32(port + 0x68, first);
        write32(port + 0x6c, first + 0x10_0000);
        if port == PDC[0] {
            write32(port + 0x94, first);
            write32(port + 0x98, first + 0x10_0000);
        }
        write32(port + 0x70, format);
        write32(port + 0x90, 720);
        write32(port + 0x78, 0);
    }
    dsb();
}

// A custom 3DOX may use the entire application slot. In that case the
// menu releases its display pages before loading and rebinds on failure.
pub(crate) struct ReleasedPages(());

impl ReleasedPages {
    pub fn before_load(end: usize) -> Result<Option<Self>, ()> {
        if end <= page_base(0) {
            return Ok(None);
        }
        if ffi::video(|v| v.borrowed) {
            return Err(());
        }
        let released = Self(());
        boot_display();
        if !wait_scanout() {
            return Err(());
        }
        Ok(Some(released))
    }
}

impl Drop for ReleasedPages {
    fn drop(&mut self) {
        ffi::video(|v| v.bind());
    }
}

/// Write-back FCRAM pages in native column order. Pixel (x,y) is at x * 240 + 239 - y.
/// In stereo the top slice is the left eye. Each eye has 400 columns.
pub struct Framebuffers<'a> {
    pub top: &'a mut [u16],
    pub right: Option<&'a mut [u16]>,
    pub bottom: &'a mut [u16],
}

/// Switch the panel and clear both top pages. Fails on unsupported panels.
pub fn set_top_mode(mode: TopMode) -> bool {
    ffi::video(|v| v.set_mode(mode))
}

pub fn top_mode() -> TopMode {
    ffi::video(|v| v.mode)
}

/// Query the physical panel without switching modes or enabling the barrier.
#[unsafe(export_name = "d3_3ds_is_800_240_supported")]
pub extern "C" fn is_800_240_supported() -> bool {
    ffi::video(Video::supports_wide)
}

/// Depth in percent with nominal endpoints. A 2DS has a fixed value of zero.
/// A failed MCU read leaves the decision to the caller.
pub fn get_3d_slider() -> Option<u8> {
    ffi::video(|v| {
        if v.panel_kind()? == panel::Panel::Mono {
            return Some(0);
        }
        let raw = panel::slider()?;
        // Preserve the last state across the mechanical detent. Keep a
        // positive depth down to 33 on the return trip.
        if raw <= 32 {
            v.slider_on = false;
        } else if raw >= 48 {
            v.slider_on = true;
        }
        Some(if v.slider_on {
            (raw - 32).div_ceil(2).min(100)
        } else {
            0
        })
    })
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_get_3d_slider() -> i32 {
    get_3d_slider().map_or(-1, i32::from)
}

/// New 3DS stereo starts at this narrower, fixed viewing position.
pub const BARRIER_FIXED: u32 = crate::barrier::FIXED_POSITION;

/// Request position 0..=11 or BARRIER_FIXED at the next polarity pair.
/// Returns false for invalid positions or without active New 3DS stereo.
pub fn set_barrier_position(position: u32) -> bool {
    ffi::video(|v| {
        v.mode == TopMode::Stereo
            && v.panel == Some(panel::Panel::New)
            && panel::set_position(position)
    })
}

/// Copy a complete packed, row-major RGB565 image to a native LCD page.
/// Both slices must hold exactly 320, 400 or 800 columns of 240 pixels.
/// A length mismatch leaves the destination untouched.
pub fn copy_rgb565(dest: &mut [u16], rows: &[u16]) -> bool {
    core0();
    crate::rotate::copy(dest, rows)
}

/// Borrow all writable screens for one render pass. No clear or flip is implicit.
/// Nested borrows panic. Mode changes and presentation fail during the borrow.
pub fn with_framebuffers<R>(draw: impl FnOnce(Framebuffers<'_>) -> R) -> R {
    let (mode, page) = ffi::video(|v| {
        assert!(!v.borrowed, "Framebuffers already borrowed");
        assert!(v.ready(), "Presentation pending");
        v.borrowed = true;
        (v.mode, v.back)
    });
    // No mutable borrow of the runtime crosses the user callback. The three
    // known ranges are disjoint. The callback cannot return a borrowed slice.
    let buffer = |screen| unsafe {
        core::slice::from_raw_parts_mut(
            mode.address(screen, page) as *mut u16,
            mode.width_of(screen) * HEIGHT,
        )
    };
    let result = draw(Framebuffers {
        top: buffer(TOP),
        right: (mode == TopMode::Stereo).then(|| buffer(RIGHT)),
        bottom: buffer(BOTTOM),
    });
    ffi::video(|v| v.borrowed = false);
    result
}

/// Clean the inactive FCRAM pages, swap and wait for both display controllers.
pub fn present() -> bool {
    ffi::d3_present()
}

fn wait_scanout() -> bool {
    let start = now();
    if wait_for_wrap(start) {
        return true;
    }
    // A USB screenshot may suspend us across many refreshes, with the
    // resumed scanline beyond the last sample. Observe one new period.
    #[cfg(feature = "usb-debug")]
    if crate::debug::active() && elapsed(start, 36_000) {
        return wait_for_wrap(now());
    }
    false
}

fn wait_for_wrap(start: u32) -> bool {
    let mut previous = PDC.map(|p| read32(p + 0x54));
    let mut crossed = 0;
    loop {
        for (i, pdc) in PDC.into_iter().enumerate() {
            let line = read32(pdc + 0x54);
            if line < previous[i] {
                crossed |= 1 << i;
            }
            previous[i] = line;
        }
        if crossed == 3 {
            return true;
        }
        if elapsed(start, SCAN_LIMIT_US) {
            return false;
        }
    }
}
