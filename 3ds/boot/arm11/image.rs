// SPDX-License-Identifier: GPL-3.0-only
//! Only the first sector describes the executable. SD payloads start at 64 KiB.
pub const MENU: usize = 0x2000_0000;
pub const BOOT: usize = 0x200c_0000;
pub const APP: usize = 0x2010_0000;
pub const END: usize = 0x2800_0000;
pub const DEBUG_MARKER: &[u8; 8] = b"D3DB\x02\0\0\0";
pub const BLOCK: usize = 512;
pub const HEADER_SIZE: u32 = 64 * 1024;
#[allow(dead_code)]
pub const ICON_SIZE: usize = 24 * 24 * 2;

const fn make_table() -> [u32; 256] {
    let mut table = [0; 256];
    let mut n = 0;
    while n < table.len() {
        let mut x = n as u32;
        let mut i = 0;
        while i < 8 {
            x = (x >> 1) ^ if x & 1 != 0 { 0xedb8_8320 } else { 0 };
            i += 1;
        }
        table[n] = x;
        n += 1;
    }
    table
}

static CRC: [u32; 256] = make_table();

pub fn crc32(previous: u32, bytes: &[u8]) -> u32 {
    let mut c = !previous;
    for &v in bytes {
        c = CRC[((c as u8) ^ v) as usize] ^ (c >> 8);
    }
    !c
}

const TABLE: usize = 0x30;
const TARGET: usize = 0x100;
const EM_ARM: u32 = 40;
const PLATFORM_3DS: u32 = 0x03d5;
const MAX_SEGMENTS: usize = 8;
const R: u32 = 4;
const RX: u32 = 5;
const RW: u32 = 6;
const NOINIT: u32 = RW | 0x0010_0000; // Reserve RAM without writing it.

// The outgoing SDK passes this exact layout to handoff.S.
#[repr(C)]
#[derive(Clone, Copy, Default)]
pub struct Segment {
    pub offset: u32,
    pub address: u32,
    pub file_size: u32,
    pub memory_size: u32,
    flags: u32,
}
const _: () = assert!(size_of::<Segment>() == 20);

#[derive(Clone, Copy, Default)]
pub struct Header {
    pub base: usize,
    pub size: u32,
    pub crc: u32,
    #[allow(dead_code)]
    pub icon_crc: Option<u32>,
    count: usize,
    segments: [Segment; MAX_SEGMENTS],
}

impl Header {
    pub fn parse(bytes: &[u8; BLOCK]) -> Result<Self, u32> {
        let field = |i: usize| u32::from_le_bytes(bytes[i..i + 4].try_into().unwrap());
        let base = field(8) as usize;
        let limit = match (base, field(20)) {
            (MENU, 1) => BOOT as u32,
            (APP, 0) => END as u32,
            _ => return Err(0x31),
        };
        let count = field(28) as usize;
        let stride = size_of::<Segment>();
        let icon_crc = match &bytes[40..44] {
            b"D3I1" => Some(field(44)),
            [0, 0, 0, 0] if field(44) == 0 => None,
            _ => return Err(0x31),
        };
        if &bytes[..4] != b"3DOX"
            || field(4) != ((HEADER_SIZE / BLOCK as u32) << 16 | 4)
            || field(12) != base as u32
            || !(1..=MAX_SEGMENTS).contains(&count)
            || field(32) != stride as u32
            || field(TARGET) != EM_ARM
            || field(TARGET + 4) != PLATFORM_3DS
            || bytes[TABLE + count * stride..TARGET]
                .iter()
                .any(|b| *b != 0)
            || bytes[TARGET + 8..].iter().any(|b| *b != 0)
            || crc32(crc32(0, &bytes[..36]), &bytes[40..]) != field(36)
        {
            return Err(0x31);
        }
        let size = field(16);
        if !(4..=limit - base as u32).contains(&size) {
            return Err(0x32);
        }
        let mut segments = [Segment::default(); MAX_SEGMENTS];
        let mut file_end = HEADER_SIZE;
        let mut mem_end = base as u32;
        // Require a sorted, non-overlapping map and one sequential file
        // stream. Validate the entire map before accepting the first byte.
        for (i, dst) in segments[..count].iter_mut().enumerate() {
            let p = TABLE + i * stride;
            let seg = Segment {
                offset: field(p),
                address: field(p + 4),
                file_size: field(p + 8),
                memory_size: field(p + 12),
                flags: field(p + 16),
            };
            if (i == 0 && (seg.address != base as u32 || seg.flags != RX || seg.file_size < 4))
                || seg.address < mem_end
                || seg.address >= limit
                || seg.memory_size == 0
                || seg.memory_size > limit - seg.address
                || seg.file_size > seg.memory_size
                || match seg.flags {
                    R | RX => seg.file_size != seg.memory_size,
                    RW => false,
                    NOINIT => seg.file_size != 0,
                    _ => true,
                }
            {
                return Err(0x35);
            }
            mem_end = seg.address + seg.memory_size;
            if seg.file_size == 0 {
                if seg.offset != 0 {
                    return Err(0x35);
                }
            } else {
                if seg.offset != file_end.next_multiple_of(BLOCK as u32) {
                    return Err(0x35);
                }
                file_end = seg.offset + seg.file_size;
                if file_end > HEADER_SIZE + size {
                    return Err(0x35);
                }
            }
            *dst = seg;
        }
        if file_end != HEADER_SIZE + size {
            return Err(0x35);
        }
        Ok(Self {
            base,
            size,
            crc: field(24),
            icon_crc,
            count,
            segments,
        })
    }

    pub fn segments(&self) -> &[Segment] {
        &self.segments[..self.count]
    }

    pub fn files(&self) -> impl Iterator<Item = &Segment> {
        self.segments().iter().filter(|seg| seg.file_size != 0)
    }

    // The validated ranges are ordered. Include reservations and all gaps.
    #[allow(dead_code)]
    pub fn memory_end(&self) -> usize {
        let last = self.segments().last().unwrap();
        (last.address + last.memory_size) as usize
    }

    pub fn debug_capable(&self, first: &[u8]) -> bool {
        self.segments[0].file_size >= 40 && first.get(32..40) == Some(DEBUG_MARKER)
    }

    pub fn clear_bss(&self, ram: &mut Storage) {
        let slot = ram.slot(self);
        for seg in self.segments().iter().filter(|seg| seg.flags == RW) {
            let start = seg.address as usize - self.base;
            slot[start + seg.file_size as usize..start + seg.memory_size as usize].fill(0);
        }
    }
}

// Never create a slice spanning the monitor or its active stack.
pub struct Storage {
    menu: &'static mut [u8],
    app: &'static mut [u8],
}

impl Storage {
    pub fn slot(&mut self, image: &Header) -> &mut [u8] {
        if image.base == MENU {
            self.menu
        } else {
            self.app
        }
    }
}

// ARM11 FIRM is the exclusive owner until it enters one of the two slots.
pub unsafe fn storage() -> Storage {
    Storage {
        menu: unsafe { core::slice::from_raw_parts_mut(MENU as *mut u8, BOOT - MENU) },
        app: unsafe { core::slice::from_raw_parts_mut(APP as *mut u8, END - APP) },
    }
}
