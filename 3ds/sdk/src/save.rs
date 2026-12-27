// SPDX-License-Identifier: GPL-3.0-only
//! Preallocated, alternating saves. The game owns the payload format.
use super::{
    Error, File, READ, Result, SeekFrom, WRITE, check, directory_error, valid_path, with_mount,
};
use crate::{
    exec, hw,
    image::{BLOCK, crc32},
    video::save_screen::Notice,
};
use core::{
    ffi::{CStr, c_char},
    mem::MaybeUninit,
};

const ROOT: &str = "/3dos_save";
pub(super) const FIXED: u32 = 0x100; // Also checked by d3_file_open in menu.c.
const SECTOR: u32 = BLOCK as u32;

unsafe extern "C" {
    fn __d3_file_reserve(slot: usize, end: u32, size: *mut u32) -> u32;
    fn __d3_file_commit(
        slot: usize,
        side: u32,
        data: *const u8,
        len: usize,
        header: *const u8,
    ) -> u32;
}

/// One save file with two independent copies of up to max_bytes each.
/// The relative path has exactly two components, e.g. "garden/slot1.sav".
#[derive(Clone, Copy)]
pub struct Save<'a> {
    pub path: &'a str,
    pub max_bytes: u32,
}

#[derive(Clone, Copy, PartialEq)]
struct Record {
    generation: u32,
    len: u32,
    crc: u32,
}

impl Record {
    // Generation zero is the initial empty record in B. The first write uses A.
    fn side(self) -> u32 {
        1 ^ (self.generation & 1)
    }

    fn encode(self, limit: u32) -> [u8; BLOCK] {
        let mut sector = [0; BLOCK];
        sector[..4].copy_from_slice(b"D3AB");
        for (i, value) in [1, limit, self.generation, self.len, self.crc]
            .into_iter()
            .enumerate()
        {
            sector[4 + i * 4..8 + i * 4].copy_from_slice(&value.to_le_bytes());
        }
        let crc = crc32(0, &sector[..BLOCK - 4]);
        sector[BLOCK - 4..].copy_from_slice(&crc.to_le_bytes());
        sector
    }

    fn decode(sector: &[u8; BLOCK], side: u32, limit: u32) -> Result<Option<Self>> {
        let word = |i: usize| u32::from_le_bytes(sector[i..i + 4].try_into().unwrap());
        if &sector[..4] != b"D3AB" || word(BLOCK - 4) != crc32(0, &sector[..BLOCK - 4]) {
            return Ok(None);
        }
        // A different version or capacity requires an explicit migration.
        if word(4) != 1 || word(8) != limit {
            return Err(Error::InvalidData);
        }
        let record = Self {
            generation: word(12),
            len: word(16),
            crc: word(20),
        };
        Ok((record.side() == side
            && record.len <= limit
            && (record.len != 0 || record.generation == 0))
            .then_some(record))
    }
}

struct Layout<'a> {
    path: &'a str,
    limit: u32,
    span: u32,
}

// Avoid rereading a large payload between saves in the same game. Keep
// only a logical identity. Card locations are always resolved afresh.
#[derive(PartialEq)]
pub(super) struct Verified {
    path: [u8; super::MAX_PATH],
    limit: u32,
    record: Record,
}

impl Layout<'_> {
    fn identity(&self, record: Record) -> Verified {
        let mut path = [0; super::MAX_PATH];
        path[..self.path.len()].copy_from_slice(self.path.as_bytes());
        Verified {
            path,
            limit: self.limit,
            record,
        }
    }

    fn latest(&self, mut out: Option<&mut [MaybeUninit<u8>]>) -> Result<Record> {
        let previous = exec::cleanup(|guard| guard.storage().verified.take());
        let mut file = File::with_mode(self.path, READ | FIXED)?;
        let result = (|| {
            if file.len() != 2 * self.span {
                return Err(Error::InvalidData);
            }
            let mut headers = [None; 2];
            let mut sector = [0; BLOCK];
            for (side, entry) in headers.iter_mut().enumerate() {
                file.seek(SeekFrom::Start(side as u32 * self.span))?;
                file.read_exact(&mut sector)?;
                *entry = Record::decode(&sector, side as u32, self.limit)?;
            }
            if let [Some(a), Some(b)] = headers
                && (b.generation.wrapping_sub(a.generation) as i32) > 0
            {
                headers.swap(0, 1);
            }
            // Loads always check the bytes. On cold writes also check which
            // slot survived, so a bad payload never displaces the good one.
            let mut scratch = [0; 16 * 1024];
            for record in headers.into_iter().flatten() {
                if out.is_none() && previous.as_ref() == Some(&self.identity(record)) {
                    return Ok(record);
                }
                let len = record.len as usize;
                file.seek(SeekFrom::Start(record.side() * self.span + SECTOR))?;
                let mut crc = 0;
                let mut pos = 0;
                while pos < len {
                    let n = scratch.len().min(len - pos);
                    file.read_exact(&mut scratch[..n])?;
                    crc = crc32(crc, &scratch[..n]);
                    if let Some(dst) = out.as_deref_mut()
                        && len <= dst.len()
                    {
                        dst[pos..pos + n].write_copy_of_slice(&scratch[..n]);
                    }
                    pos += n;
                }
                if crc == record.crc {
                    if out.as_ref().is_some_and(|dst| dst.len() < len) {
                        return Err(Error::Overflow);
                    }
                    return Ok(record);
                }
            }
            Err(Error::InvalidData)
        })();
        file.close()?;
        if let Ok(record) = result {
            exec::cleanup(|guard| guard.storage().verified = Some(self.identity(record)));
        }
        result
    }

    fn commit(&self, generation: u32, data: &[u8]) -> Result<()> {
        let record = Record {
            generation,
            len: data.len() as u32,
            crc: crc32(0, data),
        };
        let header = record.encode(self.limit);
        let file = File::with_mode(self.path, READ | WRITE | FIXED)?;
        if file.len() != 2 * self.span {
            return Err(Error::InvalidData);
        }
        let result = {
            let mut guard = exec::begin().ok_or(Error::Busy)?;
            let (slot, _) = guard.storage().lookup(file.fd)?;
            check(unsafe {
                __d3_file_commit(
                    slot,
                    record.side(),
                    data.as_ptr(),
                    data.len(),
                    header.as_ptr(),
                )
            })
        };
        file.close()?;
        result?;
        exec::cleanup(|guard| guard.storage().verified = Some(self.identity(record)));
        Ok(())
    }

    fn create(&self) -> Result<()> {
        let parent = self.path.rsplit_once('/').unwrap().0;
        for dir in [ROOT, parent] {
            match super::create_dir(dir) {
                Err(Error::AlreadyExists) if super::metadata(dir)?.is_dir() => (),
                result => result?,
            }
        }
        let file = File::create_new(self.path)?;
        let mut size = 0;
        let allocation = {
            let mut guard = exec::begin().ok_or(Error::Busy)?;
            let (slot, _) = guard.storage().lookup(file.fd)?;
            check(unsafe { __d3_file_reserve(slot, 2 * self.span, &mut size) })
        };
        file.close()?;
        allocation?;
        if size != 2 * self.span {
            // Only this preparation created the incomplete file.
            super::remove(self.path)?;
            return Err(Error::NoSpace);
        }
        self.commit(0, &[])
    }
}

impl Save<'_> {
    fn access<T>(&self, op: impl FnOnce(&Layout<'_>) -> Result<T>) -> Result<T> {
        hw::core0();
        if self.path.starts_with('/')
            || self.path.matches('/').count() != 1
            || !valid_path(self.path.as_bytes())
        {
            return Err(Error::InvalidPath);
        }
        let mut path = [0; super::MAX_PATH];
        let end = ROOT.len() + 1 + self.path.len();
        let buf = path.get_mut(..end).ok_or(Error::InvalidPath)?;
        buf[..ROOT.len()].copy_from_slice(ROOT.as_bytes());
        buf[ROOT.len()] = b'/';
        buf[ROOT.len() + 1..].copy_from_slice(self.path.as_bytes());
        let path = core::str::from_utf8(buf).map_err(|_| Error::InvalidPath)?;
        let sectors = self.max_bytes.div_ceil(SECTOR);
        if sectors == 0 || sectors >= u32::MAX / (2 * SECTOR) {
            return Err(Error::Overflow);
        }
        let layout = Layout {
            path,
            limit: self.max_bytes,
            span: (sectors + 1) * SECTOR,
        };
        op(&layout)
    }

    /// Allocate once or verify an existing save without changing it.
    pub fn prepare(self) -> Result<()> {
        self.prepare_with(Notice::show)
    }

    /// Create the same save using the unused right eye in mono mode.
    pub fn prepare_2d(self) -> Result<()> {
        self.prepare_with(Notice::show_2d)
    }

    fn prepare_with(self, show: fn(bool) -> Result<Notice>) -> Result<()> {
        self.access(|layout| {
            let mut notice = None;
            let result = with_mount(|| match layout.latest(None) {
                Ok(_) => Ok(()),
                Err(Error::NotFound) => {
                    notice = Some(show(true)?);
                    layout.create()
                }
                Err(error) => Err(error),
            });
            drop(notice);
            result
        })
    }

    /// Return zero for a prepared empty file. Discard the buffer on error.
    pub fn read(self, out: &mut [u8]) -> Result<usize> {
        // All initialized bytes stay initialized, including on partial reads.
        let dst = unsafe { core::slice::from_raw_parts_mut(out.as_mut_ptr().cast(), out.len()) };
        self.read_into(dst)
    }

    fn read_into(self, out: &mut [MaybeUninit<u8>]) -> Result<usize> {
        self.access(|layout| Ok(layout.latest(Some(out))?.len as usize))
    }

    /// Write the inactive slot and publish its header after all payload sectors.
    pub fn write(self, data: &[u8]) -> Result<()> {
        self.write_with(data, Notice::show)
    }

    /// Commit the same data using the unused right eye in mono mode.
    pub fn write_2d(self, data: &[u8]) -> Result<()> {
        self.write_with(data, Notice::show_2d)
    }

    fn write_with(self, data: &[u8], show: fn(bool) -> Result<Notice>) -> Result<()> {
        self.access(|layout| {
            if data.is_empty() || data.len() > self.max_bytes as usize {
                return Err(Error::Overflow);
            }
            let _notice = show(false)?;
            with_mount(|| {
                let latest = layout.latest(None)?;
                layout.commit(latest.generation.wrapping_add(1), data)
            })
        })
    }
}

#[repr(C)]
struct Descriptor {
    path: *const c_char,
    max_bytes: u32,
}

impl Descriptor {
    unsafe fn save(&self) -> Result<Save<'_>> {
        hw::core0();
        if self.path.is_null() {
            return Err(Error::InvalidPath);
        }
        let path = unsafe { CStr::from_ptr(self.path) }
            .to_str()
            .map_err(|_| Error::InvalidPath)?;
        Ok(Save {
            path,
            max_bytes: self.max_bytes,
        })
    }
}

fn status(err: Error) -> i32 {
    match err {
        Error::Overflow => -2,
        Error::InvalidData => -15,
        Error::NoSpace => -16,
        other => directory_error(other),
    }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_save_prepare(desc: Descriptor) -> i32 {
    unsafe { desc.save() }
        .and_then(Save::prepare)
        .map(|()| 0)
        .unwrap_or_else(status)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_3ds_save_prepare_2d(desc: Descriptor) -> i32 {
    unsafe { desc.save() }
        .and_then(Save::prepare_2d)
        .map(|()| 0)
        .unwrap_or_else(status)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_save_write(desc: Descriptor, src: *const u8, len: usize) -> i32 {
    unsafe { write_save(desc, src, len, Notice::show) }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_3ds_save_write_2d(desc: Descriptor, src: *const u8, len: usize) -> i32 {
    unsafe { write_save(desc, src, len, Notice::show_2d) }
}

unsafe fn write_save(
    desc: Descriptor,
    src: *const u8,
    len: usize,
    show: fn(bool) -> Result<Notice>,
) -> i32 {
    hw::core0();
    if src.is_null() || len > isize::MAX as usize || len > desc.max_bytes as usize {
        return -2;
    }
    unsafe { desc.save() }
        .and_then(|save| save.write_with(unsafe { core::slice::from_raw_parts(src, len) }, show))
        .map(|()| 0)
        .unwrap_or_else(status)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_save_read(
    desc: Descriptor,
    dst: *mut MaybeUninit<u8>,
    capacity: usize,
) -> i32 {
    hw::core0();
    if dst.is_null() || capacity > isize::MAX as usize {
        return -2;
    }
    unsafe { desc.save() }
        .and_then(|save| save.read_into(unsafe { core::slice::from_raw_parts_mut(dst, capacity) }))
        .map(|n| n as i32)
        .unwrap_or_else(status)
}
