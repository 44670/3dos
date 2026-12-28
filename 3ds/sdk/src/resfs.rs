// SPDX-License-Identifier: GPL-3.0-only
//! ResourceFS: named files behind the payload of a 3DOX. The loader never copies it to RAM. A
//! program reads what it needs from its own file, which argv[0] names.
use crate::{
    exec::{self, BAD_ARGS, BAD_IMAGE, BAD_PATH, BUSY, READ_ERROR},
    ffi, fs, hw,
    image::{BLOCK, HEADER_SIZE, crc32},
    tmio,
};
use core::ffi::{CStr, c_char};

const NOT_FOUND: u32 = 4;
const HEAD: u32 = 16;
const NAME: usize = 32;
const MOST: u32 = 1024;

/// Offsets count from the start of the 3DOX, like the ones of its segments.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Entry {
    pub offset: u32,
    pub size: u32,
    pub crc: u32,
}

/// The length of the outer path if this one leads into a 3DOX.
pub(crate) fn outer(path: &[u8]) -> Option<usize> {
    path.windows(6)
        .position(|part| part.eq_ignore_ascii_case(b".3dox/"))
        .map(|at| at + 5)
}

/// Look for a name in the directory of an open 3DOX.
pub(crate) fn find(file: &mut tmio::File, len: u32, name: &[u8]) -> Result<Entry, u32> {
    let mut sector = [0; BLOCK];
    file.seek(0)?;
    let header = exec::read_header(file, len, &mut sector)?;
    let start = (HEADER_SIZE + header.size).next_multiple_of(BLOCK as u32);
    if start.saturating_add(HEAD) > len || name.len() >= NAME {
        return Err(NOT_FOUND);
    }
    let word = |bytes: &[u8], at: usize| u32::from_le_bytes(bytes[at..at + 4].try_into().unwrap());
    let mut head = [0; HEAD as usize];
    file.seek(start)?;
    file.read_exact(&mut head, READ_ERROR)?;
    let count = word(&head, 4);
    if &head[..4] != b"D3RS" || count > MOST || word(&head, 12) != 0 {
        return Err(BAD_IMAGE);
    }
    let (mut crc, mut found) = (0, Err(NOT_FOUND));
    for _ in 0..count {
        let mut bytes = [0; NAME + 16];
        file.read_exact(&mut bytes, READ_ERROR)?;
        crc = crc32(crc, &bytes);
        if bytes[..name.len()] == *name && bytes[name.len()] == 0 {
            let entry = Entry {
                offset: word(&bytes, NAME),
                size: word(&bytes, NAME + 4),
                crc: word(&bytes, NAME + 8),
            };
            found = match entry.offset.checked_add(entry.size) {
                Some(end) if end <= len => Ok(entry),
                _ => Err(BAD_IMAGE),
            };
        }
    }
    // Trust nothing before the whole directory has been checked.
    if crc != word(&head, 8) {
        return Err(BAD_IMAGE);
    }
    found
}

fn with_entry(
    name: *const c_char,
    op: impl FnOnce(&mut tmio::File, Entry) -> Result<i32, u32>,
) -> i32 {
    hw::core0();
    if name.is_null() {
        return BAD_ARGS;
    }
    let name = unsafe { CStr::from_ptr(name) };
    let path = ffi::program();
    let Ok(path) = CStr::from_bytes_until_nul(&path) else {
        return BAD_PATH;
    };
    if path.is_empty() {
        return exec::error_code(NOT_FOUND);
    }
    let Some(mut guard) = exec::begin() else {
        return BUSY;
    };
    guard
        .with_volume(false, |volume| {
            exec::open_image(volume, path, |file, len| {
                let entry = find(file, len, name.to_bytes())?;
                op(file, entry)
            })
        })
        .unwrap_or_else(exec::error_code)
}

/// After a USB upload there is no argv[0]. Name the copy on the card then.
#[unsafe(no_mangle)]
unsafe extern "C" fn d3_resfs_source(path: *const c_char) -> i32 {
    hw::core0();
    if path.is_null() {
        return BAD_PATH;
    }
    let path = unsafe { CStr::from_ptr(path) };
    if !exec::valid_path(path) {
        return BAD_PATH;
    }
    let mut out = [0; fs::MAX_PATH + 1];
    out[..path.count_bytes()].copy_from_slice(path.to_bytes());
    ffi::set_program(out);
    0
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_resfs_size(name: *const c_char) -> i32 {
    with_entry(name, |_, entry| {
        i32::try_from(entry.size).map_err(|_| BAD_IMAGE)
    })
}

/// Read a part, or less at the end of the entry.
#[unsafe(no_mangle)]
unsafe extern "C" fn d3_resfs_read(
    name: *const c_char,
    offset: u32,
    out: *mut u8,
    count: u32,
) -> i32 {
    if (out.is_null() && count != 0) || count > i32::MAX as u32 {
        return BAD_ARGS;
    }
    with_entry(name, |file, entry| {
        let count = count.min(entry.size.saturating_sub(offset));
        if count != 0 {
            file.seek(entry.offset + offset)?;
            let dest = unsafe { core::slice::from_raw_parts_mut(out, count as usize) };
            file.read_exact(dest, READ_ERROR)?;
        }
        Ok(count as i32)
    })
}

/// Read all of it and check its CRC. The buffer has to be large enough.
#[unsafe(no_mangle)]
unsafe extern "C" fn d3_resfs_load(name: *const c_char, out: *mut u8, capacity: u32) -> i32 {
    if out.is_null() && capacity != 0 {
        return BAD_ARGS;
    }
    let mut fits = true;
    let result = with_entry(name, |file, entry| {
        fits = entry.size <= capacity.min(i32::MAX as u32);
        if !fits {
            return Ok(0);
        }
        file.seek(entry.offset)?;
        let dest = unsafe { core::slice::from_raw_parts_mut(out, entry.size as usize) };
        file.read_exact(dest, READ_ERROR)?;
        if crc32(0, dest) != entry.crc {
            return Err(BAD_IMAGE);
        }
        Ok(entry.size as i32)
    });
    if fits { result } else { BAD_ARGS }
}
