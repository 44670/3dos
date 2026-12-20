// SPDX-License-Identifier: GPL-3.0-only
//! Single-use SD transfer application for 3ds/tools/transfer.py. All requests
//! arrive in the verified USB image. No filesystem server remains resident.
#![no_std]

use core::{slice, str};
use three_dos::{
    crc32, debug_log,
    fs::{self, DirEntry, Error, File, SeekFrom},
    usb_image_size,
};

const HEADER: usize = 512;
const WINDOW: usize = 16 * 1024 * 1024;
const LIST: u32 = 1;
const PULL: u32 = 2;
const PUSH: u32 = 3;
const MKDIR: u32 = 4;

unsafe extern "C" {
    static __d3_payload_offset: u8;
    static mut __d3_payload: u8;
    static __d3_payload_end: u8;
}

struct Request<'a> {
    op: u32,
    replace: bool,
    token: u32,
    offset: u32,
    total: u32,
    path: &'a str,
    data: &'a [u8],
}

impl<'a> Request<'a> {
    fn parse(input: &mut &'a [u8]) -> Result<Self, Error> {
        let (header, rest) = input.split_at_checked(HEADER).ok_or(Error::InvalidPath)?;
        let field = |i: usize| u32::from_le_bytes(header[i..i + 4].try_into().unwrap());
        let (data, tail) = rest
            .split_at_checked(field(24) as usize)
            .ok_or(Error::InvalidPath)?;
        let end = header[32..]
            .iter()
            .position(|&b| b == 0)
            .ok_or(Error::InvalidPath)?;
        let path = str::from_utf8(&header[32..32 + end]).map_err(|_| Error::InvalidPath)?;
        let req = Self {
            op: field(4),
            replace: field(8) == 1,
            token: field(12),
            offset: field(16),
            total: field(20),
            path,
            data,
        };
        if &header[..4] != b"D3T1"
            || field(8) > 1
            || !path.starts_with('/')
            || path.len() > 255
            || header[32 + end..].iter().any(|&b| b != 0)
            || !matches!(req.op, LIST | PULL | PUSH | MKDIR)
            || req.op != PUSH && (!data.is_empty() || req.replace || req.token != 0)
            || req.op == PUSH
                && (req.token == 0
                    || req.offset > req.total
                    || data.len() > (req.total - req.offset) as usize
                    || data.is_empty() && req.total != 0)
            || matches!(req.op, LIST | MKDIR) && (req.offset != 0 || req.total != 0)
            || crc32(0, data) != field(28)
        {
            return Err(Error::InvalidPath);
        }
        *input = tail;
        Ok(req)
    }

    fn sibling<'b>(&self, ext: &[u8; 4], buf: &'b mut [u8; 255]) -> Result<&'b str, Error> {
        let parent = self.path.rfind('/').ok_or(Error::InvalidPath)? + 1;
        if parent + 12 > buf.len() {
            return Err(Error::InvalidPath);
        }
        buf[..parent].copy_from_slice(&self.path.as_bytes()[..parent]);
        for i in 0..8 {
            buf[parent + i] = b"0123456789ABCDEF"[((self.token >> (28 - 4 * i)) & 15) as usize];
        }
        buf[parent + 8..parent + 12].copy_from_slice(ext);
        let name = str::from_utf8(&buf[..parent + 12]).map_err(|_| Error::InvalidPath)?;
        if self.path.eq_ignore_ascii_case(name) {
            return Err(Error::InvalidPath);
        }
        Ok(name)
    }

    fn push(&self) -> Result<(), Error> {
        let mut tmp = [0; 255];
        let mut bak = [0; 255];
        let stage = self.sibling(b".TMP", &mut tmp)?;
        let backup = self.sibling(b".BAK", &mut bak)?;
        let exists = match fs::metadata(self.path) {
            Ok(_) if !self.replace => return Err(Error::AlreadyExists),
            Ok(entry) if entry.is_dir() => return Err(Error::IsDirectory),
            Ok(entry) if entry.is_read_only() => return Err(Error::PermissionDenied),
            Ok(_) => true,
            Err(Error::NotFound) => false,
            Err(err) => return Err(err),
        };
        let mut file = if self.offset == 0 {
            File::create_new(stage)?
        } else {
            let mut file = File::open_rw(stage)?;
            if file.len() != self.offset {
                return Err(Error::UnexpectedEof);
            }
            file.seek(SeekFrom::End(0))?;
            file
        };
        file.write_all(self.data)?;
        file.sync_all()?;
        file.close()?;

        // Force a fresh read through FatFs after the writer has closed.
        let mut file = File::open(stage)?;
        let end = self.offset + self.data.len() as u32;
        if file.len() != end {
            return Err(Error::UnexpectedEof);
        }
        file.seek(SeekFrom::Start(self.offset))?;
        let mut scratch = [0; 16384];
        for chunk in self.data.chunks(scratch.len()) {
            let check = &mut scratch[..chunk.len()];
            file.read_exact(check)?;
            if check != chunk {
                return Err(Error::Io);
            }
        }
        file.close()?;
        if end != self.total {
            return Ok(());
        }

        // FAT rename cannot replace an entry. Keep the old file under a
        // fresh name until the verified file owns its final name.
        if !exists {
            return fs::rename(stage, self.path);
        }
        fs::rename(self.path, backup)?;
        if let Err(err) = fs::rename(stage, self.path) {
            fs::rename(backup, self.path)?;
            return Err(err);
        }
        fs::remove(backup)
    }
}

fn ensure_dir(path: &str) -> Result<(), Error> {
    match fs::create_dir(path) {
        Err(Error::AlreadyExists) if fs::metadata(path)?.is_dir() => Ok(()),
        other => other,
    }
}

// The output is disjoint from the one read request. It remains available
// to the debugger after main returns and the SDK publishes its caches.
fn download(req: &Request, output: *mut u8) -> Result<(usize, u32, u32), Error> {
    let (length, total) = if req.op == LIST {
        let count = fs::read_dir(req.path, &mut [])?;
        let bytes = count
            .checked_mul(size_of::<DirEntry>())
            .filter(|n| *n <= WINDOW)
            .ok_or(Error::Overflow)?;
        // DirEntry is a 40-byte C record of integers and byte arrays.
        let entries = unsafe {
            output.write_bytes(0, bytes);
            slice::from_raw_parts_mut(output.cast::<DirEntry>(), count)
        };
        if count != 0 && fs::read_dir(req.path, entries)? != count {
            return Err(Error::Io);
        }
        (bytes, count as u32)
    } else {
        let mut file = File::open(req.path)?;
        let total = file.len();
        if req.offset > total || req.offset != 0 && total != req.total {
            return Err(Error::UnexpectedEof);
        }
        let len = WINDOW.min((total - req.offset) as usize);
        file.seek(SeekFrom::Start(req.offset))?;
        let bytes = unsafe {
            output.write_bytes(0, len);
            slice::from_raw_parts_mut(output, len)
        };
        file.read_exact(bytes)?;
        file.close()?;
        (len, total)
    };
    let bytes = unsafe { slice::from_raw_parts(output, length) };
    Ok((length, total, crc32(0, bytes)))
}

fn run(index: &mut u32) -> Result<(usize, u32, u32), Error> {
    let offset = (&raw const __d3_payload_offset).addr();
    let area = (&raw mut __d3_payload).addr();
    let limit = (&raw const __d3_payload_end).addr();
    let size = usb_image_size()
        .and_then(|n| n.checked_sub(offset))
        .ok_or(Error::InvalidPath)?;
    // Never inspect padding or leftover data when the template is started
    // alone, for example from a menu or by an ordinary USB reload.
    if limit - area != HEADER + WINDOW || !(HEADER..=HEADER + WINDOW).contains(&size) {
        return Err(Error::InvalidPath);
    }
    let mut input = unsafe { slice::from_raw_parts(area as *const u8, size) };
    let mut req = Request::parse(&mut input)?;
    fs::with_mount(|| {
        loop {
            match req.op {
                LIST | PULL if *index == 0 && input.is_empty() => {
                    return download(&req, (area + HEADER) as *mut u8);
                }
                PUSH => req.push()?,
                MKDIR => ensure_dir(req.path)?,
                _ => return Err(Error::InvalidPath),
            }
            *index += 1;
            if input.is_empty() {
                return Ok((0, *index, 0));
            }
            req = Request::parse(&mut input)?;
        }
    })
}

#[unsafe(no_mangle)]
pub extern "C" fn main() -> i32 {
    let mut index = 0;
    match run(&mut index) {
        Ok((len, total, crc)) => {
            debug_log(format_args!("D3T1 OK {len} {total} {crc:08x}\n"));
            0
        }
        Err(error) => {
            debug_log(format_args!("D3T1 ERR {index} {error:?}\n"));
            1
        }
    }
}
