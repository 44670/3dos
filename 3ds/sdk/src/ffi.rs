// SPDX-License-Identifier: GPL-3.0-only
//! C ABI. All user-visible paths check the calling core, including invalid calls.
use core::{
    ffi::{CStr, c_char},
    mem::MaybeUninit,
};

use crate::{
    Input, audio,
    codec::Codec,
    events, font, hw,
    input::{Calibration, InputState},
    pixel_font, sticks,
    video::{Canvas, Video},
};

struct Runtime {
    source: u32,
    menu_focus: [u8; crate::fs::MAX_PATH + 1],
    program: [u8; crate::fs::MAX_PATH + 1],
    #[cfg(feature = "usb-debug")]
    image_size: u32,
    video: Video,
    input: InputState,
    load_sticks: bool,
    extra: Option<crate::extra::Extra>,
    codec: Codec,
}

#[unsafe(link_section = ".bss.d3_private")]
static mut STATE: MaybeUninit<Runtime> = MaybeUninit::uninit();

#[inline(always)]
fn access<T>(call: impl FnOnce(&mut Runtime) -> T) -> T {
    hw::core0();
    // Only crt0 enters main, after initialization. The debug IRQ owns separate
    // state. There are no callbacks or context switches within the borrow.
    let ptr = &raw mut STATE;
    let state = unsafe { (*ptr).assume_init_mut() };
    call(state)
}

#[unsafe(no_mangle)]
extern "C" fn __d3_init(entry: u32, source: u32, _size: u32, _crc: u32, argc: usize) {
    hw::core0();
    crate::performance::init();
    hw::start_timer(); // Bound the CPU1 wake before mapping AXI WRAM.
    unsafe { hw::enable_mmu(entry != 0) };
    audio::mute();
    #[cfg(feature = "usb-debug")]
    crate::debug::init(entry, _size, _crc);
    let video = Video::init();
    let codec = Codec::init();
    if codec.audio {
        audio::init();
    }
    let state = Runtime {
        source,
        menu_focus: crate::exec::menu_focus(argc),
        program: crate::exec::program(argc),
        #[cfg(feature = "usb-debug")]
        image_size: _size,
        video,
        input: InputState::new(),
        // The browser loads the profile during its first directory scan.
        // Direct USB tools can run even when the SD bus is unavailable.
        load_sticks: source == 0 && hw::image_base() == crate::image::APP,
        extra: None,
        codec,
    };
    unsafe { (&raw mut STATE).write(MaybeUninit::new(state)) };
}

pub(crate) fn menu_focus() -> [u8; crate::fs::MAX_PATH + 1] {
    access(|s| s.menu_focus)
}

pub(crate) fn program() -> [u8; crate::fs::MAX_PATH + 1] {
    access(|s| s.program)
}

pub(crate) fn set_program(path: [u8; crate::fs::MAX_PATH + 1]) {
    access(|s| s.program = path);
}

pub(crate) fn flush_output() -> bool {
    unsafe extern "C" {
        fn __d3_flush_output() -> i32;
    }
    unsafe { __d3_flush_output() == 0 }
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_boot_source() -> u32 {
    access(|s| s.source)
}

/// Exact verified payload size, only for an active USB debug upload.
#[cfg(feature = "usb-debug")]
pub fn usb_image_size() -> Option<usize> {
    access(|s| (s.source == 1 && crate::debug::active()).then_some(s.image_size as usize))
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_status() -> u32 {
    access(|s| {
        1 | (u32::from(s.codec.audio) << 1)
            | (u32::from(s.codec.adc) << 2)
            | (u32::from(hw::fast_clock()) << 3)
            | (u32::from(hw::l2_enabled()) << 4)
    })
}

#[unsafe(no_mangle)]
extern "C" fn d3_time_us() -> u32 {
    crate::time_us()
}

#[unsafe(no_mangle)]
pub(crate) extern "C" fn d3_3ds_clean_data_cache(data: *const u8, size: usize) -> bool {
    hw::core0();
    if size == 0 {
        return true;
    }
    let addr = data.addr();
    if !(0x2000_0000..0x2800_0000).contains(&addr) || size > 0x2800_0000 - addr {
        return false;
    }
    hw::clean(addr, size);
    true
}

fn hid_keys() -> u16 {
    hw::read16(0x1014_6000)
}

/// Sample just the twelve physical keys for cancellation in a long operation.
/// Does not dispatch callbacks or advance the normal input snapshot.
#[unsafe(no_mangle)]
pub extern "C" fn d3_3ds_peek_buttons() -> u64 {
    hw::core0();
    #[cfg(feature = "usb-debug")]
    crate::debug::input(None);
    crate::input::buttons(hid_keys())
}

/// Process foreground events, then sample keys, touch and the Circle Pad once.
/// Share this snapshot for the entire tick. A POWER request runs exit callbacks
/// and shuts down instead of returning to the caller.
#[unsafe(no_mangle)]
pub extern "C" fn d3_process_events_and_scan_input() -> Input {
    events::process_events();
    if events::exiting() {
        return Input::default();
    }
    let (stamp, pad, touch) = access(|s| {
        if s.load_sticks {
            load_sticks(s);
        }
        let now = hw::now();
        #[cfg(feature = "usb-debug")]
        crate::debug::input(Some(now));
        let keys = hid_keys();
        // Latch every controller before the final touchscreen FIFO read.
        if let Some(extra) = &mut s.extra {
            extra.refresh(now);
        }
        let adc = s.codec.sample();
        let (stamp, mut pad, touch) = s.input.scan(keys, adc, now);
        if let Some(extra) = &s.extra {
            extra.apply(&mut pad, &mut s.input.sticks);
        }
        (stamp, pad, touch)
    });
    Input::primary(stamp, pad, touch)
}

fn load_sticks(s: &mut Runtime) {
    s.load_sticks = false;
    s.input.sticks.reload(sticks::file::load());
}

/// Load the optional SD file early, for example during a directory scan.
#[unsafe(no_mangle)]
pub extern "C" fn d3_3ds_load_stick_calibration() {
    access(load_sticks);
}

/// Return a physical sample from the last input scan without another bus read.
#[unsafe(no_mangle)]
unsafe extern "C" fn d3_3ds_stick_raw(index: usize, out: *mut [i16; 2]) -> bool {
    access(|s| {
        let Some(Some(raw)) = s.input.sticks.raw.get(index) else {
            return false;
        };
        if out.is_null() {
            return false;
        }
        unsafe { out.write(*raw) };
        true
    })
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_3ds_save_stick_calibration(
    index: usize,
    value: *const sticks::Calibration,
) -> bool {
    hw::core0();
    if index > 1 || index == 1 && !hw::is_lgr2() {
        return false;
    }
    let profile = unsafe { value.as_ref() }.copied();
    if profile.is_some_and(|cal| !cal.valid(index)) || sticks::file::save(index, profile).is_err() {
        return false;
    }
    access(|s| s.input.sticks.install(index, profile));
    true
}

/// Opt in to the built-in C-stick and ZL/ZR. Old models return false.
#[unsafe(no_mangle)]
pub extern "C" fn d3_3ds_enable_new3ds_inputs() -> bool {
    access(|s| {
        if s.extra.is_none() {
            s.extra = crate::extra::Extra::probe();
        }
        s.extra.is_some()
    })
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_touch_calibrate(left: u16, right: u16, top: u16, bottom: u16) -> bool {
    access(|s| {
        let Some(cal) = Calibration::new(left, right, top, bottom) else {
            return false;
        };
        s.input.cal = cal;
        true
    })
}

#[inline]
pub(crate) fn video<T>(op: impl FnOnce(&mut Video) -> T) -> T {
    access(|state| op(&mut state.video))
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_set_top_mode(mode: u32) -> bool {
    use crate::video::TopMode;
    hw::core0();
    crate::video::set_top_mode(match mode {
        0 => TopMode::Mono,
        1 => TopMode::Wide,
        2 => TopMode::Stereo,
        _ => return false,
    })
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_top_mode() -> u32 {
    crate::video::top_mode() as u32
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_set_barrier_position(position: u32) -> bool {
    crate::video::set_barrier_position(position)
}

#[unsafe(no_mangle)]
extern "C" fn d3_screen_width(screen: u32) -> u32 {
    video(|v| v.width(screen) as u32)
}

#[inline]
pub(crate) fn draw(screen: u32, op: impl FnOnce(&mut Canvas<'_>)) -> bool {
    access(|s| {
        let Some(mut canvas) = s.video.canvas(screen) else {
            return false;
        };
        op(&mut canvas);
        true
    })
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_begin_frame(top: u16, bottom: u16) {
    access(|s| s.video.begin(top, bottom));
}

#[unsafe(no_mangle)]
pub(crate) extern "C" fn d3_present() -> bool {
    access(|s| s.video.present())
}

#[unsafe(no_mangle)]
extern "C" fn d3_framebuffer(screen: u32) -> *mut u16 {
    access(|s| s.video.back_ptr(screen))
}

#[unsafe(no_mangle)]
extern "C" fn d3_clear(screen: u32, color: u16) {
    draw(screen, |c| c.clear(color));
}

#[unsafe(no_mangle)]
extern "C" fn d3_pixel(screen: u32, x: i32, y: i32, color: u16) {
    draw(screen, |c| c.pixel(x, y, color));
}

#[unsafe(no_mangle)]
extern "C" fn d3_line(screen: u32, x: i32, y: i32, x2: i32, y2: i32, color: u16) {
    draw(screen, |c| c.line(x, y, x2, y2, color));
}

#[unsafe(no_mangle)]
extern "C" fn d3_fill_rect(screen: u32, x: i32, y: i32, w: i32, h: i32, color: u16) {
    draw(screen, |c| c.fill(x, y, w, h, color));
}

#[unsafe(no_mangle)]
extern "C" fn d3_rect(screen: u32, x: i32, y: i32, w: i32, h: i32, color: u16) {
    draw(screen, |c| c.rect(x, y, w, h, color));
}

#[unsafe(no_mangle)]
extern "C" fn d3_fill_circle(screen: u32, x: i32, y: i32, radius: i32, color: u16) {
    draw(screen, |c| c.circle(x, y, radius, color));
}

#[unsafe(no_mangle)]
extern "C" fn d3_text(screen: u32, x: i32, y: i32, scale: u32, color: u16, text: *const c_char) {
    draw(screen, |c| {
        if !text.is_null() {
            // The C caller supplies a valid NUL-terminated string.
            let bytes = unsafe { CStr::from_ptr(text) }.to_bytes();
            c.text(x, y, scale, color, bytes, font::glyph);
        }
    });
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_utf8_decode(text: *const u8, out: *mut u32) -> i32 {
    hw::core0();
    if text.is_null() || out.is_null() {
        return -1;
    }
    // Read only the current scalar, stopping at a NUL even on truncated input.
    let first = unsafe { *text };
    let len = match first {
        0 => return 0,
        1..=0x7f => 1,
        0xc2..=0xdf => 2,
        0xe0..=0xef => 3,
        0xf0..=0xf4 => 4,
        _ => return -1,
    };
    for i in 1..len {
        if unsafe { *text.add(i) } & 0xc0 != 0x80 {
            return -1;
        }
    }
    let bytes = unsafe { core::slice::from_raw_parts(text, len) };
    let Ok(s) = core::str::from_utf8(bytes) else {
        return -1;
    };
    unsafe { out.write(s.chars().next().unwrap() as u32) };
    len as i32
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_utf8_encode(code: u32, out: *mut u8) -> i32 {
    hw::core0();
    let Some(ch) = char::from_u32(code) else {
        return -1;
    };
    if out.is_null() {
        return -1;
    }
    let mut buf = [0; 5];
    let len = ch.encode_utf8(&mut buf).len();
    unsafe { out.copy_from_nonoverlapping(buf.as_ptr(), len + 1) };
    len as i32
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_measure_text_utf8(
    text: *const c_char,
    scale: u32,
    width: *mut u32,
    height: *mut u32,
) -> bool {
    hw::core0();
    if text.is_null() {
        return false;
    }
    let Ok(text) = unsafe { CStr::from_ptr(text) }.to_str() else {
        return false;
    };
    let Some((w, h)) = pixel_font::measure(text, scale) else {
        return false;
    };
    if !width.is_null() {
        unsafe { width.write(w) };
    }
    if !height.is_null() {
        unsafe { height.write(h) };
    }
    true
}

#[unsafe(no_mangle)]
extern "C" fn d3_text_codepoint(
    screen: u32,
    x: i32,
    y: i32,
    scale: u32,
    color: u16,
    code: u32,
) -> bool {
    hw::core0();
    char::from_u32(code)
        .is_some_and(|ch| pixel_font::draw_codepoint(screen, x, y, scale, color, ch))
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_font_glyph(code: u32, out: *mut pixel_font::Glyph) -> bool {
    hw::core0();
    if out.is_null() {
        return false;
    }
    let Some(glyph) = char::from_u32(code).and_then(pixel_font::glyph) else {
        return false;
    };
    unsafe { out.write(glyph) };
    true
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_draw_glyph(
    screen: u32,
    x: i32,
    y: i32,
    scale: u32,
    color: u16,
    glyph: *const pixel_font::Glyph,
) -> bool {
    hw::core0();
    let Some(glyph) = (unsafe { glyph.as_ref() }).copied() else {
        return false;
    };
    pixel_font::draw_glyph(screen, x, y, scale, color, &glyph)
}

#[unsafe(no_mangle)]
extern "C" fn d3_text_utf8(
    screen: u32,
    x: i32,
    y: i32,
    scale: u32,
    color: u16,
    text: *const c_char,
) -> bool {
    hw::core0();
    if text.is_null() {
        return false;
    }
    // The caller supplies a valid NUL-terminated string.
    let Ok(text) = unsafe { CStr::from_ptr(text) }.to_str() else {
        return false;
    };
    pixel_font::draw(screen, x, y, scale, color, text)
}

#[unsafe(no_mangle)]
extern "C" fn d3_blit(
    screen: u32,
    x: i32,
    y: i32,
    w: i32,
    h: i32,
    pixels: *const u16,
    key: i32,
) -> bool {
    hw::core0();
    if w <= 0 || h <= 0 || !(-1..=65535).contains(&key) {
        return false;
    }
    let Some(len) = (w as usize).checked_mul(h as usize) else {
        return false;
    };
    let address = pixels.addr();
    if !pixels.is_aligned()
        || !(0x2000_0000..0x2800_0000).contains(&address)
        || len > (0x2800_0000 - address) / 2
    {
        return false;
    }
    video(|v| {
        // Both buffers live in FCRAM. Reject even partial overlap before
        // forming any slices, including for clipped and color-keyed blits.
        let dst = v.back_ptr(screen).addr();
        if dst == 0
            || (address < dst + v.width(screen) * crate::video::HEIGHT * 2
                && dst < address + len * 2)
        {
            return false;
        }
        let src = unsafe { core::slice::from_raw_parts(pixels, len) };
        if x == 0
            && y == 0
            && h == crate::video::HEIGHT as i32
            && key == -1
            && w as usize == v.width(screen)
        {
            return v
                .back_pixels(screen)
                .is_some_and(|dst| crate::rotate::copy(dst, src));
        }
        let Some(mut canvas) = v.canvas(screen) else {
            return false;
        };
        canvas.blit(x, y, w, h, src, key);
        true
    })
}

#[unsafe(no_mangle)]
extern "C" fn d3_audio_play(
    voice: u32,
    pcm: *const i16,
    samples: u32,
    hz: u32,
    left: u8,
    right: u8,
    repeat: bool,
) -> bool {
    access(|s| {
        s.codec.audio && audio::play::<true>(voice, pcm.addr(), samples, hz, (left, right), repeat)
    })
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_audio_play_static(
    voice: u32,
    pcm: *const i16,
    samples: u32,
    hz: u32,
    left: u8,
    right: u8,
    repeat: bool,
) -> bool {
    access(|s| {
        s.codec.audio && audio::play::<false>(voice, pcm.addr(), samples, hz, (left, right), repeat)
    })
}

#[unsafe(no_mangle)]
extern "C" fn d3_audio_tone(voice: u32, hz: u32, left: u8, right: u8) -> bool {
    access(|s| s.codec.audio && audio::tone(voice, hz, (left, right)))
}

#[unsafe(no_mangle)]
extern "C" fn d3_audio_playing(voice: u32) -> bool {
    access(|s| s.codec.audio && audio::playing(voice))
}

#[unsafe(no_mangle)]
extern "C" fn d3_audio_volume(voice: u32, left: u8, right: u8) {
    hw::core0();
    audio::volume(voice, left, right);
}

#[unsafe(no_mangle)]
extern "C" fn d3_audio_master(volume: u8) {
    hw::core0();
    audio::master(volume);
}

#[unsafe(no_mangle)]
extern "C" fn d3_audio_stop(voice: u32) {
    hw::core0();
    audio::stop(voice);
}

#[unsafe(no_mangle)]
extern "C" fn d3_audio_stop_all() {
    hw::core0();
    audio::stop_all();
}

#[unsafe(no_mangle)]
extern "C" fn d3_debug_active() -> bool {
    hw::core0();
    #[cfg(feature = "usb-debug")]
    return crate::debug::active();
    #[cfg(not(feature = "usb-debug"))]
    false
}

#[unsafe(no_mangle)]
extern "C" fn d3_debug_log(_text: *const c_char) {
    hw::core0();
    #[cfg(feature = "usb-debug")]
    if !_text.is_null() && crate::debug::active() {
        let bytes = unsafe { CStr::from_ptr(_text) }.to_bytes();
        crate::debug::log(bytes);
    }
}

#[unsafe(no_mangle)]
pub(crate) extern "C" fn d3_debug_readline(out: *mut c_char, capacity: u32) -> i32 {
    events::process_events();
    if out.is_null() || capacity == 0 {
        return -1;
    }
    #[cfg(feature = "usb-debug")]
    {
        if !events::exiting() && crate::debug::active() {
            // The C caller supplies writable storage. Limit the borrow even
            // when the caller passes a much larger scratch buffer.
            let dest =
                unsafe { core::slice::from_raw_parts_mut(out.cast(), capacity.min(65) as usize) };
            return crate::debug::readline(dest);
        }
    }
    0
}

#[unsafe(no_mangle)]
extern "C" fn __d3_core0() {
    hw::core0();
}

#[unsafe(no_mangle)]
unsafe extern "C" fn __d3_console_write(_bytes: *const u8, _len: usize) {
    hw::core0();
    #[cfg(feature = "usb-debug")]
    if !_bytes.is_null() && _len <= isize::MAX as usize {
        let bytes = unsafe { core::slice::from_raw_parts(_bytes, _len) };
        // Keep the IRQ-masked interval short even for a large fwrite.
        for chunk in bytes.chunks(256) {
            crate::debug::log(chunk);
        }
    }
}

#[unsafe(no_mangle)]
extern "C" fn d3_set_brightness(percent: u32) -> bool {
    crate::set_brightness(percent)
}

#[unsafe(no_mangle)]
extern "C" fn d3_brightness() -> u32 {
    crate::brightness()
}
