// SPDX-License-Identifier: GPL-3.0-only
//! Menu and applications own disjoint link ranges. Each SD transfer writes
//! the opposite image directly, leaving the running code and stack intact.
use crate::{
    audio, fs, hw,
    image::{APP, BLOCK, HEADER_SIZE, Header, ICON_SIZE, MENU, Segment, crc32},
    resfs, tmio, video,
};
use core::{
    arch::asm,
    ffi::{CStr, c_char},
    sync::atomic::{AtomicBool, Ordering},
};

pub(crate) const PARAMS: usize = 0x200e_0000;
const MENU_PATH: &CStr = c"/3dos/menu.3dox";
const MAX_ARGS: usize = 32;
const MAX_TEXT: usize = 4096 - 32 - 4 * (MAX_ARGS + 1);
const APP_PATH: usize = 6 + fs::NAME_BYTES + 1;
pub(crate) const BAD_PATH: i32 = -1;
pub(crate) const BAD_ARGS: i32 = -2;
const WRONG_TARGET: u32 = 0x80;
const NEED_DEBUG: u32 = 0x83;
pub(crate) const BUSY: i32 = -12;
pub(crate) const READ_ERROR: u32 = 0x33;
pub(crate) const BAD_IMAGE: u32 = 0x31;

unsafe extern "C" {
    fn __d3_handoff(params: *const Parameters, segments: *const Segment, count: usize) -> !;
    fn d3_volume_dir_open(path: *const c_char) -> u32;
    fn d3_volume_dir_next(name: *mut u8) -> u32;
    fn d3_volume_dir_close() -> u32;
}

#[unsafe(link_section = ".bss.d3_private")]
pub(crate) static SD_BUSY: AtomicBool = AtomicBool::new(false);

pub fn busy() -> bool {
    SD_BUSY.load(Ordering::Acquire)
}

// The field offsets are part of the handoff ABI. argv pointers
// already point into the reserved argument block. Preserve the old arguments on error.
#[repr(C)]
struct Parameters {
    magic: u32,
    entry: u32,
    size: u32,
    reserved: [u32; 2],
    crc: u32,
    gate: u32,
    argc: u32,
    argv: [u32; MAX_ARGS + 1],
    text: [u8; MAX_TEXT],
}
const _: () = assert!(size_of::<Parameters>() == 4096);
const _: () = assert!(core::mem::offset_of!(Parameters, argv) == 32);

impl Parameters {
    fn push(&mut self, arg: &CStr, offset: usize) -> Result<usize, i32> {
        let bytes = arg.to_bytes_with_nul();
        let end = offset.checked_add(bytes.len()).ok_or(BAD_ARGS)?;
        self.text
            .get_mut(offset..end)
            .ok_or(BAD_ARGS)?
            .copy_from_slice(bytes);
        self.argv[self.argc as usize] =
            (PARAMS + core::mem::offset_of!(Parameters, text) + offset) as u32;
        self.argc += 1;
        Ok(end)
    }
}

/// Remember the selected data file for a subsystem, or the application itself.
/// Only a validated handoff to the application slot has a parent browser.
pub(crate) fn menu_focus(argc: usize) -> [u8; fs::MAX_PATH + 1] {
    let mut focus = [0; fs::MAX_PATH + 1];
    if argc == 0 || hw::image_base() != APP {
        return focus;
    }
    // The argument block is live only for this launch. Bound all reads to
    // its text area and save a copy before handing mutable argv to C.
    let params = unsafe { &*(PARAMS as *const Parameters) };
    let base = PARAMS + core::mem::offset_of!(Parameters, text);
    for &ptr in params.argv[..argc.min(2)].iter().rev() {
        let offset = (ptr as usize).wrapping_sub(base);
        if let Some(bytes) = params.text.get(offset..)
            && let Ok(arg) = CStr::from_bytes_until_nul(bytes)
            && arg.to_bytes().starts_with(b"/")
            && fs::valid_path(arg.to_bytes())
        {
            // The browser shows only the outer file of a program inside another.
            let path = arg.to_bytes();
            let path = &path[..resfs::outer(path).unwrap_or(path.len())];
            focus[..path.len()].copy_from_slice(path);
            break;
        }
    }
    focus
}

/// The path that this program was started from, or nothing after a USB upload.
pub(crate) fn program(argc: usize) -> [u8; fs::MAX_PATH + 1] {
    let mut out = [0; fs::MAX_PATH + 1];
    let params = unsafe { &*(PARAMS as *const Parameters) };
    let base = PARAMS + core::mem::offset_of!(Parameters, text);
    if argc != 0
        && let Some(bytes) = params
            .text
            .get((params.argv[0] as usize).wrapping_sub(base)..)
        && let Ok(path) = CStr::from_bytes_until_nul(bytes)
        && valid_path(path)
    {
        out[..path.count_bytes()].copy_from_slice(path.to_bytes());
    }
    out
}

pub(crate) fn valid_path(path: &CStr) -> bool {
    let bytes = path.to_bytes();
    bytes.starts_with(b"/")
        && bytes
            .last_chunk::<5>()
            .is_some_and(|ext| ext.eq_ignore_ascii_case(b".3dox"))
        && fs::valid_path(bytes)
}

impl tmio::Volume {
    fn list_apps(&mut self, output: &mut [[u8; APP_PATH]]) -> Result<i32, u32> {
        match unsafe { d3_volume_dir_open(c"/3dos".as_ptr()) } {
            0 => (),
            4 | 5 => return Err(4),
            code => return Err(0x200 + code),
        }
        let mut total = 0;
        let result = loop {
            let mut path = [0; APP_PATH];
            path[..6].copy_from_slice(b"/3dos/");
            if unsafe { d3_volume_dir_next(path[6..].as_mut_ptr()) } != 0 {
                break Err(READ_ERROR);
            }
            if path[6] == 0 {
                break Ok(total as i32);
            }
            let Ok(name) = CStr::from_bytes_until_nul(&path) else {
                break Err(READ_ERROR);
            };
            if valid_path(name) && !name.to_bytes().eq_ignore_ascii_case(MENU_PATH.to_bytes()) {
                if let Some(entry) = output.get_mut(total) {
                    *entry = path;
                }
                total += 1;
            }
        };
        if unsafe { d3_volume_dir_close() } != 0 {
            return Err(tmio::CLOSE_FAILED);
        }
        result
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_list_apps(out: *mut [u8; APP_PATH], capacity: usize) -> i32 {
    hw::core0();
    let output = if capacity == 0 {
        &mut [][..]
    } else if out.is_null() || capacity > isize::MAX as usize / APP_PATH {
        return BAD_ARGS;
    } else {
        unsafe { core::slice::from_raw_parts_mut(out, capacity) }
    };
    let Some(mut guard) = begin() else {
        return BUSY;
    };
    guard
        .with_volume(false, |volume| volume.list_apps(output))
        .unwrap_or_else(error_code)
}

pub(crate) fn read_header(
    file: &mut tmio::File,
    len: u32,
    sector: &mut [u8; BLOCK],
) -> Result<Header, u32> {
    if len < HEADER_SIZE + 4 {
        return Err(BAD_IMAGE);
    }
    file.read_exact(sector, READ_ERROR)?;
    let header = Header::parse(sector)?;
    // Bytes after the payload are its ResourceFS, see resfs.rs.
    if header.size + HEADER_SIZE > len {
        return Err(BAD_IMAGE);
    }
    Ok(header)
}

/// Open a 3DOX, also one that is stored inside the ResourceFS of another one. Such a
/// path treats the outer file as a folder: /3dos/game.3dox/town.3dox.
pub(crate) fn open_image<T>(
    volume: &mut tmio::Volume,
    path: &CStr,
    op: impl FnOnce(&mut tmio::File, u32) -> Result<T, u32>,
) -> Result<T, u32> {
    let Some(split) = resfs::outer(path.to_bytes()) else {
        return volume.open(path, op);
    };
    let mut buf = [0; fs::MAX_PATH + 1];
    buf[..split].copy_from_slice(&path.to_bytes()[..split]);
    let outer = CStr::from_bytes_until_nul(&buf).map_err(|_| BAD_IMAGE)?;
    volume.open(outer, |file, len| {
        let entry = resfs::find(file, len, &path.to_bytes()[split + 1..])?;
        file.base += entry.offset;
        file.seek(0)?;
        op(file, entry.size)
    })
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_read_icon(path: *const c_char, out: *mut u8) -> i32 {
    hw::core0();
    if path.is_null() {
        return BAD_PATH;
    }
    let path = unsafe { CStr::from_ptr(path) };
    if !valid_path(path) {
        return BAD_PATH;
    }
    if out.is_null() {
        return BAD_ARGS;
    }
    let Some(mut guard) = begin() else {
        return BUSY;
    };
    guard
        .with_volume(false, |volume| {
            open_image(volume, path, |file, len| {
                let mut sector = [0; BLOCK];
                let Some(expected) = read_header(file, len, &mut sector)?.icon_crc else {
                    return Ok(0);
                };
                let mut icon = [0u8; ICON_SIZE];
                file.read_exact(&mut icon, READ_ERROR)?;
                if crc32(0, &icon) != expected {
                    return Err(BAD_IMAGE);
                }
                unsafe { core::ptr::copy_nonoverlapping(icon.as_ptr(), out, ICON_SIZE) };
                Ok(1)
            })
        })
        .unwrap_or_else(error_code)
}

const PIECE: usize = 256 * 1024;
type Progress = extern "C" fn(u32, u32);

#[unsafe(link_section = ".bss.d3_private")]
static mut PROGRESS: Option<Progress> = None;

/// Only core 0 sets it and only core 0 launches.
fn progress(done: u32, total: u32) {
    if let Some(show) = unsafe { (&raw const PROGRESS).read() } {
        show(done, total);
    }
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_on_launch_progress(show: Option<Progress>) {
    hw::core0();
    unsafe { (&raw mut PROGRESS).write(show) };
}

fn read_app(
    volume: &mut tmio::Volume,
    path: &CStr,
    target: usize,
    params: &mut Parameters,
    released: &mut Option<video::ReleasedPages>,
) -> Result<Header, u32> {
    open_image(volume, path, |file, len| {
        let mut sector = [0; BLOCK];
        let header = read_header(file, len, &mut sector)?;

        // Validate the complete image and its role before taking any mutable
        // reference to the other slot. The header cannot select our own RAM.
        if header.base != target {
            return Err(WRONG_TARGET);
        }
        *released =
            video::ReleasedPages::before_load(header.memory_end()).map_err(|_| tmio::STILL_BUSY)?;
        file.read_image(&header, |file, seg, crc| {
            let address = seg.address as usize;
            let size = seg.file_size as usize;
            let mut crc = crc;
            if target == MENU {
                crate::mmu::load_menu(address, size, || {
                    let dest = unsafe { core::slice::from_raw_parts_mut(address as *mut u8, size) };
                    file.read_exact(dest, READ_ERROR)
                })?;
                crc = crc32(crc, unsafe {
                    core::slice::from_raw_parts(address as *const u8, size)
                });
            } else {
                // Check each piece while it is still in the cache, and show how
                // far it is. The pages stay up unless the program needs them.
                let dest = unsafe { core::slice::from_raw_parts_mut(address as *mut u8, size) };
                let before = seg.offset - HEADER_SIZE;
                for (i, piece) in dest.chunks_mut(PIECE).enumerate() {
                    file.read_exact(piece, READ_ERROR)?;
                    crc = crc32(crc, piece);
                    if released.is_none() {
                        progress(before + (i * PIECE + piece.len()) as u32, header.size);
                    }
                }
            }
            let bytes = unsafe { core::slice::from_raw_parts(address as *const u8, size) };
            if params.gate != 0 && address == target && !header.debug_capable(bytes) {
                return Err(NEED_DEBUG);
            }
            Ok(crc)
        })?;
        params.entry = target as u32;
        params.size = header.size;
        params.crc = header.crc;
        Ok(header)
    })
}

pub(crate) fn error_code(error: u32) -> i32 {
    match error {
        WRONG_TARGET => -4,
        4 => -6,
        0x30..=0x32 | 0x34 | 0x35 => -7,
        READ_ERROR => -9,
        tmio::CLOSE_FAILED => -10,
        tmio::UNMOUNT_FAILED => -11,
        tmio::STILL_BUSY => BUSY,
        NEED_DEBUG => -13,
        _ => -3,
    }
}

fn link(_local_io: bool) -> Option<u32> {
    #[cfg(feature = "usb-debug")]
    return crate::debug::handoff_entry(_local_io);
    #[cfg(not(feature = "usb-debug"))]
    Some(0)
}

pub(crate) struct SdGuard {
    gate: u32,
}

impl Drop for SdGuard {
    fn drop(&mut self) {
        SD_BUSY.store(false, Ordering::Release);
    }
}

// Finish closing descriptors even with a pending EP0 reset. Do not service
// that transaction until the last handle and controller are released.
pub(crate) fn cleanup<T>(op: impl FnOnce(&mut SdGuard) -> T) -> T {
    hw::core0();
    hw::without_irq(|| {
        assert!(!SD_BUSY.swap(true, Ordering::AcqRel));
        op(&mut SdGuard { gate: 0 })
    })
}

pub(crate) fn begin() -> Option<SdGuard> {
    acquire(true)
}

// A pending pause or reset must complete before taking the SD guard.
// Only a launch needs a configured USB session and an idle endpoint.
fn acquire(local_io: bool) -> Option<SdGuard> {
    hw::core0();
    if busy() {
        return None;
    }
    let start = hw::now();
    loop {
        let ready = hw::without_irq(|| {
            let gate = link(local_io)?;
            SD_BUSY.store(true, Ordering::Release);
            Some(SdGuard { gate })
        });
        if ready.is_some() || hw::elapsed(start, 50_000) {
            return ready;
        }
        #[cfg(feature = "usb-debug")]
        crate::debug::poll();
    }
}

fn commit(params: &Parameters, header: &Header) -> ! {
    // No call below this point can use FatFs or return to the old program.
    unsafe { asm!("cpsid aif", options(nostack)) };
    crate::events::d3_3ds_radio_release();
    #[cfg(feature = "usb-debug")]
    crate::debug::shutdown();
    audio::mute();
    audio::stop_all();
    video::boot_display();
    hw::stop_timer();
    hw::finish_caches();
    let segments = header.segments();
    unsafe { __d3_handoff(params, segments.as_ptr(), segments.len()) }
}

fn switch(path: &CStr, params: &mut Parameters) -> i32 {
    let menu_path = path.to_bytes().eq_ignore_ascii_case(MENU_PATH.to_bytes());
    let target = match (hw::image_base(), menu_path) {
        (MENU, false) => APP,
        (APP, true) => MENU,
        _ => return error_code(WRONG_TARGET),
    };
    crate::mp::shutdown();
    // newlib writes through the same SD guard. Flush before acquiring it
    // and before a successful handoff invalidates the descriptors.
    // The automatic return has already flushed and closed every stream.
    if !crate::events::exiting() && !crate::ffi::flush_output() {
        return error_code(tmio::CLOSE_FAILED);
    }
    let Some(mut guard) = acquire(false) else {
        return BUSY;
    };
    let gate = guard.gate;
    params.gate = gate;
    let mut released = None;
    let loaded = guard.with_volume(true, |volume| {
        read_app(volume, path, target, params, &mut released)
    });
    let header = match loaded {
        Ok(header) => header,
        Err(code) => return error_code(code),
    };
    let start = hw::now();
    loop {
        hw::without_irq(|| {
            if link(false) == Some(gate) {
                commit(params, &header);
            }
        });
        if hw::elapsed(start, 50_000) {
            return BUSY;
        }
        #[cfg(feature = "usb-debug")]
        crate::debug::poll();
    }
}

// Keep one public launch entry for both C callers and the menu shortcut.
#[inline(never)]
#[unsafe(no_mangle)]
unsafe extern "C" fn d3_exec(path: *const c_char, argc: i32, args: *const *const c_char) -> i32 {
    hw::core0();
    if crate::events::exiting() {
        return BUSY;
    }
    if path.is_null() {
        return BAD_PATH;
    }
    let path = unsafe { CStr::from_ptr(path) };
    if !valid_path(path) {
        return BAD_PATH;
    }
    if !(0..MAX_ARGS as i32).contains(&argc) || (argc != 0 && args.is_null()) {
        return BAD_ARGS;
    }
    unsafe { launch(path, argc, args) }
}

/// Only the runtime may launch an image after exit callbacks have begun.
pub(crate) fn resume_menu(focus: &CStr) -> i32 {
    unsafe { launch(MENU_PATH, 1, &focus.as_ptr()) }
}

unsafe fn launch(path: &CStr, argc: i32, args: *const *const c_char) -> i32 {
    let mut params: Parameters = unsafe { core::mem::zeroed() };
    params.magic = u32::from_le_bytes(*b"D3AR");
    let Ok(mut used) = params.push(path, 0) else {
        return BAD_ARGS;
    };
    for index in 0..argc as usize {
        let arg = unsafe { args.add(index).read() };
        if arg.is_null() {
            return BAD_ARGS;
        }
        let arg = unsafe { CStr::from_ptr(arg) };
        let Ok(end) = params.push(arg, used) else {
            return BAD_ARGS;
        };
        used = end;
    }
    switch(path, &mut params)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_return_to_menu(argc: i32, args: *const *const c_char) -> i32 {
    unsafe { d3_exec(MENU_PATH.as_ptr(), argc, args) }
}

#[unsafe(no_mangle)]
extern "C" fn d3_3ds_enter_usb_debug() -> i32 {
    const UNAVAILABLE: i32 = -14;
    hw::core0();
    if hw::image_base() != MENU {
        return error_code(WRONG_TARGET);
    }
    #[cfg(not(feature = "usb-debug"))]
    return UNAVAILABLE;
    #[cfg(feature = "usb-debug")]
    {
        use crate::{debug, debug_abi};
        if debug::active() || hw::read32(debug_abi::MENU_GATE) != debug_abi::GATE {
            return UNAVAILABLE;
        }
        if busy() || crate::events::exiting() {
            return BUSY;
        }
        // A card probe may poll POWER or hand both slots to the loader.
        crate::mp::shutdown();
        if !crate::ffi::flush_output() || !fs::finish() {
            return error_code(tmio::CLOSE_FAILED);
        }
        // The probe runs on the FIRM stack with interrupts masked.
        if !video::set_top_mode(video::TopMode::Mono) {
            return BUSY;
        }
        // The call returns only on probe failure. No SDK state is borrowed
        // when the FIRM takes exclusive ownership of the two image slots.
        crate::events::d3_3ds_radio_release();
        match debug::enter_usb() {
            0 => UNAVAILABLE,
            code => code,
        }
    }
}
