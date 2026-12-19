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

#[derive(Clone, Copy, Default)]
pub struct Header {
    pub base: usize,
    pub size: u32,
    pub crc: u32,
    pub bss_offset: u32,
    pub bss_size: u32,
    #[allow(dead_code)] // Only the SDK browser reads icon pixels.
    pub icon_crc: Option<u32>,
}

impl Header {
    pub fn parse(bytes: &[u8; BLOCK]) -> Result<Self, u32> {
        let field = |i: usize| u32::from_le_bytes(bytes[i..i + 4].try_into().unwrap());
        let base = field(8) as usize;
        // Only these two linked image types are valid. Requiring the menu
        // flag keeps old low-linked games out of the reserved megabyte.
        let capacity = match (base, field(20)) {
            (MENU, 1) => (BOOT - MENU) as u32,
            (APP, 0) => (END - APP) as u32,
            _ => return Err(0x31),
        };
        let icon_crc = match &bytes[40..44] {
            b"D3I1" => Some(field(44)),
            [0, 0, 0, 0] if field(44) == 0 => None,
            _ => return Err(0x31),
        };
        if &bytes[..4] != b"3DOX"
            || field(4) != ((HEADER_SIZE / BLOCK as u32) << 16 | 3)
            || field(12) != base as u32
            || bytes[48..].iter().any(|b| *b != 0)
            || crc32(0, &bytes[..36]) != field(36)
        {
            return Err(0x31);
        }
        let size = field(16);
        if !(4..=capacity).contains(&size) {
            return Err(0x32);
        }
        let (bss_offset, bss_size) = (field(28), field(32));
        if bss_size == 0 {
            if bss_offset != 0 {
                return Err(0x35);
            }
        } else if bss_offset < size || bss_offset > capacity || bss_size > capacity - bss_offset {
            return Err(0x35);
        }
        Ok(Self {
            base,
            size,
            crc: field(24),
            bss_offset,
            bss_size,
            icon_crc,
        })
    }

    pub fn clear_bss(&self, ram: &mut Storage) {
        let start = self.bss_offset as usize;
        ram.slot(self)[start..start + self.bss_size as usize].fill(0);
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
