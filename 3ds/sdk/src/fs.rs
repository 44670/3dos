// SPDX-License-Identifier: GPL-3.0-only
//! Synchronous access to the console SD on ARM11 core 0.
//! One mount is shared by all game files and by the SDK launcher.
use crate::{
    exec::{self, SdGuard},
    hw,
    tmio::{self, Volume},
};
use core::{
    ffi::{CStr, c_char, c_void},
    marker::PhantomData,
};

#[path = "save.rs"]
mod save;
pub use save::Save;

/// Concurrent game files, excluding the loader's own file and directory.
pub const MAX_FILES: usize = 16;
pub(crate) const MAX_PATH: usize = 255;
const NAME_UNITS: usize = 32;
pub(crate) const NAME_BYTES: usize = 3 * NAME_UNITS;
// FatFs access and creation bits. The adapter handles append on every write.
const READ: u32 = 1;
const WRITE: u32 = 2;
const CREATE_NEW: u32 = 4;
const CREATE_ALWAYS: u32 = 8;
const OPEN_ALWAYS: u32 = 16;
const APPEND: u32 = 32;

// Match FatFs FRESULT for the failures shared with the newlib adapter.
#[derive(Clone, Copy, Debug, Eq, PartialEq)]
#[repr(i32)]
pub enum Error {
    Io = 1,
    NotFound = 4,
    InvalidPath = 6,
    PermissionDenied = 7,
    AlreadyExists = 8,
    InvalidHandle = 9,
    ReadOnly = 10,
    Busy = 15,
    TooManyFiles = 18,
    InvalidSeek = 19,
    UnexpectedEof = 20,
    Overflow = 21,
    NoSpace = 22,
    IsDirectory = 23,
    NotDirectory = 24,
    InvalidData = 25,
}

type Result<T> = core::result::Result<T, Error>;

fn check(code: u32) -> Result<()> {
    match code {
        0 => Ok(()),
        4 | 5 => Err(Error::NotFound),
        6 => Err(Error::InvalidPath),
        7 => Err(Error::PermissionDenied),
        8 => Err(Error::AlreadyExists),
        10 => Err(Error::ReadOnly),
        15 | 16 => Err(Error::Busy),
        18 => Err(Error::TooManyFiles),
        _ => Err(Error::Io),
    }
}

#[derive(Clone, Copy, Debug)]
pub enum SeekFrom {
    Start(u32),
    End(i64),
    Current(i64),
}

pub(crate) fn valid_path(bytes: &[u8]) -> bool {
    if bytes.len() > MAX_PATH {
        return false;
    }
    let Ok(path) = core::str::from_utf8(bytes) else {
        return false;
    };
    path.strip_prefix('/')
        .unwrap_or(path)
        .split('/')
        .all(|part| {
            !part.is_empty()
                && !part.ends_with(['.', ' '])
                && part.encode_utf16().count() <= NAME_UNITS
                && !part
                    .chars()
                    .any(|c| c.is_control() || "\\:*?\"<>|".contains(c))
        })
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_3ds_valid_path(path: *const c_char) -> bool {
    hw::core0();
    !path.is_null() && valid_path(unsafe { CStr::from_ptr(path) }.to_bytes())
}

unsafe extern "C" {
    fn d3_file_open(slot: usize, path: *const c_char, mode: u32, len: *mut u32) -> u32;
    fn d3_file_read(slot: usize, dst: *mut u8, count: usize, received: *mut usize) -> u32;
    fn d3_file_write(slot: usize, src: *const u8, count: usize, written: *mut usize) -> u32;
    fn d3_file_sync(slot: usize) -> u32;
    fn d3_file_fill(slot: usize, end: u32, size: *mut u32) -> u32;
    fn d3_file_truncate(slot: usize, end: u32) -> u32;
    fn d3_file_seek(slot: usize, position: u32) -> u32;
    fn d3_file_close(slot: usize) -> u32;
    fn d3_fs_mkdir(path: *const c_char) -> u32;
    fn d3_fs_rename(from: *const c_char, to: *const c_char) -> u32;
    fn d3_fs_remove(path: *const c_char) -> u32;
    fn d3_fs_stat(path: *const c_char, info: *mut DirEntry) -> u32;
    fn d3_fs_list(
        path: *const c_char,
        out: *mut DirEntry,
        capacity: usize,
        total: *mut usize,
    ) -> u32;
}

#[derive(Clone, Copy)]
struct Cursor {
    fd: i32,
    mode: u32,
    size: u32,
    position: u32,
}

struct Storage {
    volume: Option<Volume>,
    keep_mounted: bool,
    verified: Option<save::Verified>,
    slots: [Option<Cursor>; MAX_FILES],
    next_fd: i32,
}

#[unsafe(link_section = ".bss.d3_private")]
static mut STORAGE: Storage = Storage {
    volume: None,
    keep_mounted: false,
    verified: None,
    slots: [None; MAX_FILES],
    next_fd: 0,
};

impl Storage {
    fn mount(&mut self) -> Result<()> {
        if self.volume.is_none() {
            self.volume = Some(Volume::mount().map_err(|_| Error::Io)?);
        }
        Ok(())
    }

    fn lookup(&mut self, fd: i32) -> Result<(usize, &mut Cursor)> {
        self.slots
            .iter_mut()
            .enumerate()
            .find_map(|(slot, file)| Some((slot, file.as_mut().filter(|f| f.fd == fd)?)))
            .ok_or(Error::InvalidHandle)
    }

    fn open(&mut self, path: &CStr, mode: u32) -> Result<Cursor> {
        if mode & WRITE != 0 {
            self.verified = None;
        }
        let index = self
            .slots
            .iter()
            .position(Option::is_none)
            .ok_or(Error::TooManyFiles)?;
        self.mount()?;
        let mut size = 0;
        let code = unsafe { d3_file_open(index, path.as_ptr(), mode & !APPEND, &mut size) };
        if let Err(err) = check(code) {
            self.detach_if_idle(Ok(()))?;
            return Err(err);
        }
        // newlib stores the descriptor in a signed short. Delay reuse so a
        // failed handoff cannot immediately retarget a stale stream.
        loop {
            self.next_fd = if (3..i16::MAX as i32).contains(&self.next_fd) {
                self.next_fd + 1
            } else {
                3
            };
            if !self.slots.iter().flatten().any(|f| f.fd == self.next_fd) {
                break;
            }
        }
        let file = Cursor {
            fd: self.next_fd,
            mode,
            size,
            position: 0,
        };
        self.slots[index] = Some(file);
        Ok(file)
    }

    fn detach_if_idle(&mut self, result: Result<()>) -> Result<()> {
        if !self.keep_mounted
            && self.slots.iter().all(Option::is_none)
            && let Some(volume) = self.volume.take()
        {
            volume
                .finish(result.map_err(|_| tmio::CLOSE_FAILED))
                .map_err(|_| Error::Io)
        } else {
            result
        }
    }

    fn close(&mut self, fd: i32) -> Result<()> {
        let (slot, _) = self.lookup(fd)?;
        self.slots[slot] = None;
        let result = check(unsafe { d3_file_close(slot) });
        self.detach_if_idle(result)
    }

    fn close_all(&mut self) -> core::result::Result<(), u32> {
        let mut result = Ok(());
        for (slot, file) in self.slots.iter_mut().enumerate() {
            if file.take().is_some() && unsafe { d3_file_close(slot) } != 0 {
                result = Err(tmio::CLOSE_FAILED);
            }
        }
        if let Some(volume) = self.volume.take() {
            volume.finish(result).map_err(|(code, _)| code)
        } else {
            result
        }
    }
}

impl SdGuard {
    fn storage(&mut self) -> &mut Storage {
        // Only one guard exists, acquired on core 0 with the monitor excluded.
        // No callbacks or user code run during this borrow.
        let ptr = &raw mut STORAGE;
        unsafe { &mut *ptr }
    }

    pub(crate) fn with_volume<T>(
        &mut self,
        handoff: bool,
        op: impl FnOnce(&mut Volume) -> core::result::Result<T, u32>,
    ) -> core::result::Result<T, u32> {
        let state = self.storage();
        let Some(volume) = &mut state.volume else {
            return tmio::with_volume(op).map_err(|(code, _)| code);
        };
        let value = op(volume)?;
        if handoff {
            state.close_all()?;
        }
        Ok(value)
    }
}

#[cfg(feature = "usb-debug")]
pub(crate) extern "C" fn shutdown() {
    let _ = finish();
}

pub(crate) fn finish() -> bool {
    exec::cleanup(|guard| guard.storage().close_all()).is_ok()
}

/// Reuse one mount across a group of file and directory operations. Each
/// call still owns the controller separately and synchronizes its writes.
/// The outermost scope detaches when the last handle has closed.
pub fn with_mount<T>(op: impl FnOnce() -> Result<T>) -> Result<T> {
    let previous = {
        let mut guard = exec::begin().ok_or(Error::Busy)?;
        let state = guard.storage();
        state.mount()?;
        core::mem::replace(&mut state.keep_mounted, true)
    };
    let result = op();
    exec::cleanup(|guard| {
        let state = guard.storage();
        state.keep_mounted = previous;
        state.detach_if_idle(Ok(()))
    })?;
    result
}

fn open(path: &CStr, mode: u32) -> Result<Cursor> {
    if !valid_path(path.to_bytes()) {
        return Err(Error::InvalidPath);
    }
    exec::begin().ok_or(Error::Busy)?.storage().open(path, mode)
}

fn close(fd: i32) -> Result<()> {
    exec::cleanup(|guard| guard.storage().close(fd))
}

// The caller supplies a writable region of count bytes. C stdio may pass
// uninitialized memory, so keep the destination as a raw pointer here.
unsafe fn read(fd: i32, dst: *mut u8, count: usize) -> Result<usize> {
    let mut guard = exec::begin().ok_or(Error::Busy)?;
    let (slot, cursor) = guard.storage().lookup(fd)?;
    if cursor.mode & READ == 0 {
        return Err(Error::InvalidHandle);
    }
    let count = count.min(cursor.size.saturating_sub(cursor.position) as usize);
    if count == 0 {
        return Ok(0);
    }
    let mut got = 0;
    let code = unsafe { d3_file_read(slot, dst, count, &mut got) };
    cursor.position += got as u32;
    // FatFs latches disk errors on the file. Return any prefix already read,
    // and report the error on the next call.
    if got == 0 {
        check(code)?;
    }
    Ok(got)
}

// The source is borrowed only while the core-0 SD guard is held.
unsafe fn write(fd: i32, src: *const u8, count: usize, size: &mut u32) -> Result<usize> {
    let mut guard = exec::begin().ok_or(Error::Busy)?;
    let (slot, cursor) = guard.storage().lookup(fd)?;
    if cursor.mode & WRITE == 0 {
        return Err(Error::InvalidHandle);
    }
    if count == 0 {
        return Ok(0);
    }
    let start = if cursor.mode & APPEND != 0 {
        cursor.size
    } else {
        cursor.position
    };
    if count > (u32::MAX - start) as usize {
        return Err(Error::Overflow);
    }
    if start != cursor.position {
        check(unsafe { d3_file_seek(slot, start) })?;
        cursor.position = start;
    }
    if start > cursor.size {
        // FatFs would leave an extended region undefined. Never expose
        // previous file contents when writing after a seek beyond EOF.
        let result = unsafe { d3_file_fill(slot, start, &mut cursor.size) };
        *size = cursor.size;
        check(result)?;
        if cursor.size < start {
            return Err(Error::NoSpace);
        }
    }
    let mut written = 0;
    let code = unsafe { d3_file_write(slot, src, count, &mut written) };
    cursor.position += written as u32;
    cursor.size = cursor.size.max(cursor.position);
    *size = cursor.size;
    check(code)?;
    if written == 0 {
        return Err(Error::NoSpace);
    }
    Ok(written)
}

fn resize(fd: i32, end: u32, size: &mut u32) -> Result<()> {
    let mut guard = exec::begin().ok_or(Error::Busy)?;
    let (slot, cursor) = guard.storage().lookup(fd)?;
    if cursor.mode & WRITE == 0 {
        return Err(Error::InvalidHandle);
    }
    if end == cursor.size {
        return Ok(());
    }
    if end < cursor.size {
        check(unsafe { d3_file_truncate(slot, end) })?;
        cursor.size = end;
    } else {
        let code = unsafe { d3_file_fill(slot, end, &mut cursor.size) };
        *size = cursor.size;
        check(code)?;
        check(unsafe { d3_file_sync(slot) })?;
    }
    *size = cursor.size;
    if cursor.position < cursor.size {
        check(unsafe { d3_file_seek(slot, cursor.position) })?;
    }
    if *size != end {
        Err(Error::NoSpace)
    } else {
        Ok(())
    }
}

fn sync(fd: i32) -> Result<()> {
    let mut guard = exec::begin().ok_or(Error::Busy)?;
    let (slot, _) = guard.storage().lookup(fd)?;
    check(unsafe { d3_file_sync(slot) })
}

fn seek(fd: i32, from: SeekFrom) -> Result<u32> {
    let mut guard = exec::begin().ok_or(Error::Busy)?;
    let (slot, cursor) = guard.storage().lookup(fd)?;
    let (base, offset) = match from {
        SeekFrom::Start(pos) => (pos, 0),
        SeekFrom::Current(delta) => (cursor.position, delta),
        SeekFrom::End(delta) => (cursor.size, delta),
    };
    let pos = i64::from(base).checked_add(offset).ok_or(Error::Overflow)?;
    if pos < 0 {
        return Err(Error::InvalidSeek);
    }
    if pos > i64::from(u32::MAX) {
        return Err(Error::Overflow);
    }
    let pos = pos as u32;
    // Do not let f_lseek grow a writable file on a seek alone.
    if pos != cursor.position && pos <= cursor.size {
        check(unsafe { d3_file_seek(slot, pos) })?;
    }
    cursor.position = pos;
    Ok(pos)
}

/// An allocation-free, core-0-only file. Drop closes the descriptor.
/// Use [File::close] to observe errors during volume teardown.
#[derive(Debug)]
pub struct File {
    fd: i32,
    size: u32,
    _core0: PhantomData<*mut ()>,
}

impl File {
    /// Open a path relative to the card root, with an optional leading slash.
    pub fn open(path: &str) -> Result<Self> {
        Self::with_mode(path, READ)
    }

    /// Open an existing file for reading and writing without truncation.
    pub fn open_rw(path: &str) -> Result<Self> {
        Self::with_mode(path, READ | WRITE)
    }

    /// Create a writable file, truncating any existing file.
    pub fn create(path: &str) -> Result<Self> {
        Self::with_mode(path, WRITE | CREATE_ALWAYS)
    }

    /// Create a writable file only if the name is unused.
    pub fn create_new(path: &str) -> Result<Self> {
        Self::with_mode(path, WRITE | CREATE_NEW)
    }

    /// Open or create a file and write at EOF even after a seek.
    pub fn append(path: &str) -> Result<Self> {
        let mut file = Self::with_mode(path, WRITE | OPEN_ALWAYS | APPEND)?;
        file.seek(SeekFrom::End(0))?;
        Ok(file)
    }

    fn with_mode(path: &str, mode: u32) -> Result<Self> {
        hw::core0();
        let mut buf = [0; MAX_PATH + 1];
        let cursor = open(c_path(path, &mut buf)?, mode)?;
        Ok(Self {
            fd: cursor.fd,
            size: cursor.size,
            _core0: PhantomData,
        })
    }

    pub fn len(&self) -> u32 {
        hw::core0();
        self.size
    }

    pub fn is_empty(&self) -> bool {
        self.len() == 0
    }

    /// Return bytes read. A zero return on a nonempty buffer means EOF.
    pub fn read(&mut self, dst: &mut [u8]) -> Result<usize> {
        unsafe { read(self.fd, dst.as_mut_ptr(), dst.len()) }
    }

    pub fn read_exact(&mut self, mut dst: &mut [u8]) -> Result<()> {
        hw::core0();
        while !dst.is_empty() {
            let count = self.read(dst)?;
            if count == 0 {
                return Err(Error::UnexpectedEof);
            }
            dst = &mut dst[count..];
        }
        Ok(())
    }

    /// Write and synchronize a prefix. A full card can cause a short write.
    pub fn write(&mut self, src: &[u8]) -> Result<usize> {
        unsafe { write(self.fd, src.as_ptr(), src.len(), &mut self.size) }
    }

    pub fn write_all(&mut self, mut src: &[u8]) -> Result<()> {
        hw::core0();
        while !src.is_empty() {
            let written = self.write(src)?;
            src = &src[written..];
        }
        Ok(())
    }

    /// Commit pending metadata, including creation of an empty file.
    pub fn sync_all(&mut self) -> Result<()> {
        sync(self.fd)
    }

    /// Resize a writable file while retaining its logical cursor. Extending
    /// writes zeros. A short extension reports the actual size in len().
    pub fn set_len(&mut self, end: u32) -> Result<()> {
        resize(self.fd, end, &mut self.size)
    }

    pub fn seek(&mut self, from: SeekFrom) -> Result<u32> {
        seek(self.fd, from)
    }

    pub fn position(&self) -> Result<u32> {
        seek(self.fd, SeekFrom::Current(0))
    }

    pub fn close(mut self) -> Result<()> {
        close(core::mem::take(&mut self.fd))
    }
}

impl Drop for File {
    fn drop(&mut self) {
        if self.fd != 0 {
            let _ = close(self.fd);
        }
    }
}

fn c_path<'a>(path: &str, buf: &'a mut [u8; MAX_PATH + 1]) -> Result<&'a CStr> {
    if path.len() > MAX_PATH {
        return Err(Error::InvalidPath);
    }
    buf[..path.len()].copy_from_slice(path.as_bytes());
    CStr::from_bytes_with_nul(&buf[..=path.len()]).map_err(|_| Error::InvalidPath)
}

/// A FAT directory entry. Names exceeding the VFAT limit may use a short alias.
#[repr(C)]
#[derive(Clone, Copy, Debug)]
pub struct DirEntry {
    pub size: u32,
    attributes: u8,
    name: [u8; NAME_BYTES + 1],
    reserved: [u8; 2],
}

impl DirEntry {
    pub const EMPTY: Self = Self {
        size: 0,
        attributes: 0,
        name: [0; NAME_BYTES + 1],
        reserved: [0; 2],
    };

    pub fn name(&self) -> &str {
        hw::core0();
        CStr::from_bytes_until_nul(&self.name)
            .ok()
            .and_then(|s| s.to_str().ok())
            .unwrap_or("")
    }

    pub fn is_dir(&self) -> bool {
        hw::core0();
        self.attributes & 0x10 != 0
    }

    pub fn is_read_only(&self) -> bool {
        hw::core0();
        self.attributes & 1 != 0
    }
}

enum PathOp {
    List,
    Stat,
    Modify,
}

fn operation(path: &CStr, op: PathOp, call: impl FnOnce(*const c_char) -> u32) -> Result<()> {
    if !(valid_path(path.to_bytes()) || (matches!(op, PathOp::List) && path == c"/")) {
        return Err(Error::InvalidPath);
    }
    let mut guard = exec::begin().ok_or(Error::Busy)?;
    if matches!(op, PathOp::Modify) {
        // A rename can replace the saved file or any of its parent directories.
        guard.storage().verified = None;
    }
    let result = guard
        .with_volume(false, |_| Ok(call(path.as_ptr())))
        .map_err(|_| Error::Io)?;
    check(result)
}

/// Return the total number of entries, even if the buffer is too short.
/// Use "/" for the root. Discard the output on error.
pub fn read_dir(path: &str, entries: &mut [DirEntry]) -> Result<usize> {
    hw::core0();
    let mut buf = [0; MAX_PATH + 1];
    unsafe { list(c_path(path, &mut buf)?, entries.as_mut_ptr(), entries.len()) }
}

// C may supply uninitialized output. Only the records filled by FatFs are
// valid entries, so keep the pointer raw at this boundary.
unsafe fn list(path: &CStr, out: *mut DirEntry, capacity: usize) -> Result<usize> {
    let mut total = 0;
    operation(path, PathOp::List, |p| unsafe {
        d3_fs_list(p, out, capacity, &mut total)
    })?;
    Ok(total)
}

fn directory_error(error: Error) -> i32 {
    match error {
        Error::InvalidPath => -1,
        Error::NotFound => -6,
        Error::Busy => -12,
        _ => -9,
    }
}

#[unsafe(no_mangle)]
extern "C" fn d3_with_mount(
    callback: Option<extern "C" fn(*mut c_void) -> i32>,
    context: *mut c_void,
) -> i32 {
    hw::core0();
    let Some(callback) = callback else { return -2 };
    with_mount(|| Ok(callback(context))).unwrap_or_else(directory_error)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_read_dir(path: *const c_char, out: *mut DirEntry, capacity: usize) -> i32 {
    hw::core0();
    if path.is_null() {
        return -1;
    }
    if (out.is_null() && capacity != 0) || capacity > isize::MAX as usize / size_of::<DirEntry>() {
        return -2;
    }
    unsafe { list(CStr::from_ptr(path), out, capacity) }
        .map(|total| total as i32)
        .unwrap_or_else(directory_error)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_read_file(path: *const c_char, dst: *mut u8, capacity: usize) -> i32 {
    hw::core0();
    if path.is_null() {
        return -1;
    }
    if dst.is_null() && capacity != 0 {
        return -2;
    }
    let file = match open(unsafe { CStr::from_ptr(path) }, READ) {
        Ok(file) => file,
        Err(error) => return directory_error(error),
    };
    let len = file.size as usize;
    let result = if len > capacity || len > i32::MAX as usize {
        -2
    } else if len == 0 || unsafe { read(file.fd, dst, len) } == Ok(len) {
        len as i32
    } else {
        -9
    };
    if close(file.fd).is_err() { -10 } else { result }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_metadata(path: *const c_char, out: *mut DirEntry) -> i32 {
    hw::core0();
    if path.is_null() {
        return -1;
    }
    if out.is_null() {
        return -2;
    }
    operation(unsafe { CStr::from_ptr(path) }, PathOp::Stat, |p| unsafe {
        d3_fs_stat(p, out)
    })
    .map(|_| 0)
    .unwrap_or_else(directory_error)
}

pub fn metadata(path: &str) -> Result<DirEntry> {
    hw::core0();
    let mut info = DirEntry::EMPTY;
    operation(
        c_path(path, &mut [0; MAX_PATH + 1])?,
        PathOp::Stat,
        |p| unsafe { d3_fs_stat(p, &mut info) },
    )?;
    Ok(info)
}

pub fn create_dir(path: &str) -> Result<()> {
    hw::core0();
    operation(
        c_path(path, &mut [0; MAX_PATH + 1])?,
        PathOp::Modify,
        |p| unsafe { d3_fs_mkdir(p) },
    )
}

/// Remove a file or an empty directory.
pub fn remove(path: &str) -> Result<()> {
    hw::core0();
    operation(
        c_path(path, &mut [0; MAX_PATH + 1])?,
        PathOp::Modify,
        |p| unsafe { d3_fs_remove(p) },
    )
}

/// Rename an entry. The destination must be unused.
pub fn rename(from: &str, to: &str) -> Result<()> {
    hw::core0();
    if !valid_path(to.as_bytes()) {
        return Err(Error::InvalidPath);
    }
    let mut buf = [0; MAX_PATH + 1];
    let to = c_path(to, &mut buf)?;
    operation(
        c_path(from, &mut [0; MAX_PATH + 1])?,
        PathOp::Modify,
        |p| unsafe { d3_fs_rename(p, to.as_ptr()) },
    )
}

// Reserve the same two sibling names for saving and explicit recovery.
fn with_siblings<T>(path: &str, op: impl FnOnce(&str, &str) -> Result<T>) -> Result<T> {
    hw::core0();
    fn sibling<'a>(buf: &'a mut [u8; MAX_PATH], name: &str, suffix: &[u8]) -> Result<&'a str> {
        let out = buf
            .get_mut(..name.len() + suffix.len())
            .ok_or(Error::InvalidPath)?;
        out[..name.len()].copy_from_slice(name.as_bytes());
        out[name.len()..].copy_from_slice(suffix);
        core::str::from_utf8(out).map_err(|_| Error::InvalidPath)
    }
    let mut new = [0; MAX_PATH];
    let mut old = [0; MAX_PATH];
    let temp = sibling(&mut new, path, b".tmp")?;
    let backup = sibling(&mut old, path, b".bak")?;
    if ![path, temp, backup]
        .iter()
        .all(|p| valid_path(p.as_bytes()))
    {
        return Err(Error::InvalidPath);
    }
    with_mount(|| op(temp, backup))
}

/// Install a complete file without truncating the previous copy. FAT has
/// no overwrite-by-rename. Leave an existing staging or backup file alone.
pub fn replace_file(path: &str, data: &[u8]) -> Result<()> {
    with_siblings(path, |temp, backup| {
        let exists = match metadata(path) {
            Ok(info) if info.is_dir() => return Err(Error::IsDirectory),
            Ok(info) if info.is_read_only() => return Err(Error::ReadOnly),
            Ok(_) => true,
            Err(Error::NotFound) => false,
            Err(err) => return Err(err),
        };
        let mut file = File::create_new(temp)?;
        let result = (|| {
            file.write_all(data)?;
            file.sync_all()?;
            file.close()?;
            if exists {
                rename(path, backup)?;
            }
            if let Err(err) = rename(temp, path) {
                if exists {
                    rename(backup, path)?;
                }
                return Err(err);
            }
            if exists {
                remove(backup)?;
            }
            Ok(())
        })();
        if result.is_err() {
            let _ = remove(temp);
        }
        result
    })
}

fn regular_file(path: &str) -> Result<DirEntry> {
    let info = metadata(path)?;
    if info.is_dir() {
        return Err(Error::IsDirectory);
    }
    Ok(info)
}

/// Restore the last committed file if a reset interrupted the two renames.
/// Returns true if restored, false if already present. Never promote .tmp.
pub fn recover_file(path: &str) -> Result<bool> {
    with_siblings(path, |_, backup| match regular_file(path) {
        Ok(_) => Ok(false),
        Err(Error::NotFound) => {
            regular_file(backup)?;
            rename(backup, path)?;
            Ok(true)
        }
        Err(err) => Err(err),
    })
}

/// After the application validates the primary file, explicitly discard
/// stale replacement files. Leave the only remaining copies intact.
pub fn finish_file_recovery(path: &str) -> Result<()> {
    with_siblings(path, |temp, backup| {
        regular_file(path)?;
        let disposable = |name| match regular_file(name) {
            Ok(info) if info.is_read_only() => Err(Error::ReadOnly),
            Ok(_) => Ok(true),
            Err(Error::NotFound) => Ok(false),
            Err(err) => Err(err),
        };
        let staged = disposable(temp)?;
        let saved = disposable(backup)?;
        if staged {
            remove(temp)?;
        }
        if saved {
            remove(backup)?;
        }
        Ok(())
    })
}

unsafe fn recovery(path: *const c_char, finish: bool) -> i32 {
    hw::core0();
    if path.is_null() {
        return -1;
    }
    let Ok(name) = unsafe { CStr::from_ptr(path) }.to_str() else {
        return -1;
    };
    if finish {
        finish_file_recovery(name).map(|()| 0)
    } else {
        recover_file(name).map(i32::from)
    }
    .unwrap_or_else(directory_error)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_recover_file(path: *const c_char) -> i32 {
    unsafe { recovery(path, false) }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_finish_file_recovery(path: *const c_char) -> i32 {
    unsafe { recovery(path, true) }
}

#[unsafe(no_mangle)]
unsafe extern "C" fn d3_replace_file(path: *const c_char, src: *const u8, len: usize) -> i32 {
    hw::core0();
    if path.is_null() {
        return -1;
    }
    if src.is_null() || len > isize::MAX as usize {
        return -2;
    }
    let Ok(name) = unsafe { CStr::from_ptr(path) }.to_str() else {
        return -1;
    };
    replace_file(name, unsafe { core::slice::from_raw_parts(src, len) })
        .map(|_| 0)
        .unwrap_or_else(directory_error)
}

// Private bridge for the optional devkitARM newlib adapter. Negative values
// encode an error, nonnegative values are descriptors, counts or offsets.
fn status(error: Error) -> i32 {
    -(error as i32)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn __d3_path_op(op: u32, path: *const c_char, to: *const c_char) -> i32 {
    hw::core0();
    let name = |p: *const c_char| {
        if p.is_null() {
            None
        } else {
            unsafe { CStr::from_ptr(p) }.to_str().ok()
        }
    };
    let Some(path) = name(path) else {
        return status(Error::InvalidPath);
    };
    let result = match op {
        0 => create_dir(path),
        1 => remove(path),
        2 => name(to)
            .ok_or(Error::InvalidPath)
            .and_then(|to| rename(path, to)),
        3 | 4 => metadata(path).and_then(|info| match (op, info.is_dir()) {
            (3, true) => Err(Error::IsDirectory),
            (4, false) => Err(Error::NotDirectory),
            _ => remove(path),
        }),
        _ => Err(Error::InvalidPath),
    };
    result.map(|_| 0).unwrap_or_else(status)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn __d3_open(path: *const c_char, mode: u32) -> i32 {
    hw::core0();
    if path.is_null() {
        return status(Error::InvalidPath);
    }
    open(unsafe { CStr::from_ptr(path) }, mode)
        .map(|c| c.fd)
        .unwrap_or_else(status)
}

#[unsafe(no_mangle)]
extern "C" fn __d3_close(fd: i32) -> i32 {
    close(fd).map(|_| 0).unwrap_or_else(status)
}

#[unsafe(no_mangle)]
extern "C" fn __d3_truncate(fd: i32, end: u32) -> i32 {
    resize(fd, end, &mut 0).map(|_| 0).unwrap_or_else(status)
}

#[unsafe(no_mangle)]
extern "C" fn __d3_sync(fd: i32) -> i32 {
    sync(fd).map(|_| 0).unwrap_or_else(status)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn __d3_write(fd: i32, src: *const u8, count: usize) -> i32 {
    hw::core0();
    if src.is_null() && count != 0 {
        return status(Error::Io);
    }
    unsafe { write(fd, src, count.min(i32::MAX as usize), &mut 0) }
        .map(|n| n as i32)
        .unwrap_or_else(status)
}

#[unsafe(no_mangle)]
unsafe extern "C" fn __d3_read(fd: i32, dst: *mut u8, count: usize) -> i32 {
    hw::core0();
    if dst.is_null() && count != 0 {
        return status(Error::Io);
    }
    unsafe { read(fd, dst, count.min(i32::MAX as usize)) }
        .map(|n| n as i32)
        .unwrap_or_else(status)
}

#[unsafe(no_mangle)]
extern "C" fn __d3_seek(fd: i32, offset: i64, whence: i32) -> i64 {
    hw::core0();
    let from = match whence {
        0 if offset > u32::MAX as i64 => return status(Error::Overflow).into(),
        0 if offset >= 0 => SeekFrom::Start(offset as u32),
        1 => SeekFrom::Current(offset),
        2 => SeekFrom::End(offset),
        _ => return status(Error::InvalidSeek).into(),
    };
    seek(fd, from)
        .map(i64::from)
        .unwrap_or_else(|e| status(e).into())
}

#[unsafe(no_mangle)]
extern "C" fn __d3_size(fd: i32) -> i64 {
    hw::core0();
    let Some(mut guard) = exec::begin() else {
        return status(Error::Busy).into();
    };
    guard
        .storage()
        .lookup(fd)
        .map(|(_, cursor)| i64::from(cursor.size))
        .unwrap_or_else(|e| status(e).into())
}
