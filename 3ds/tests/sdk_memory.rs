// SPDX-License-Identifier: GPL-3.0-only
//! The test runner supplies a disposable card and an empty ARM11 app slot.
#![no_std]

use three_dos::{
    debug_log,
    fs::{self, Error, File, SeekFrom},
    mmu::{PAGE_SIZE, PageTable},
};

static mut GUEST: PageTable = PageTable::EMPTY;

fn pages() {
    const FIRST: usize = 0x1_0000;
    const BACKING: usize = 0x2200_0000;
    // This fixture owns two FCRAM pages outside its image, stack and LCD.
    unsafe {
        let table = &mut *(&raw mut GUEST);
        for va in [
            0,
            FIRST - PAGE_SIZE,
            FIRST + 1,
            0x1010_0000,
            0x2000_0000,
            0xffff_0000,
        ] {
            assert!(!table.map(va, BACKING));
        }
        for pa in [0, 0x2010_0000, BACKING + 1, 0x27ef_9000, 0x27f0_0000] {
            assert!(!table.map(FIRST, pa));
        }
        assert!(table.map(FIRST, BACKING));
        assert!(!table.map(FIRST, BACKING + PAGE_SIZE));
        assert!(table.map(FIRST + PAGE_SIZE, BACKING + PAGE_SIZE));
        (FIRST as *mut u32).write_volatile(0xaadd_3344);
        ((FIRST + PAGE_SIZE) as *mut u32).write_volatile(0x1234_5678);
        assert_eq!(table.unmap(FIRST), Some(BACKING));
        assert_eq!(table.unmap(FIRST), None);
        assert!(table.map(FIRST, BACKING));
        assert_eq!((FIRST as *const u32).read_volatile(), 0xaadd_3344);
        assert_eq!(
            ((FIRST + PAGE_SIZE) as *const u32).read_volatile(),
            0x1234_5678
        );
        assert_eq!(table.unmap(FIRST), Some(BACKING));
        assert_eq!(table.unmap(FIRST + PAGE_SIZE), Some(BACKING + PAGE_SIZE));
    }
    debug_log(format_args!("Page mappings passed\n"));
}

fn resize() -> Result<(), Error> {
    const TEMP: &str = "/3dos/resize.bin";
    let mut file = File::create_new(TEMP)?;
    file.write_all(&[0x55; 1200])?;
    file.close()?;
    let mut file = File::open_rw(TEMP)?;
    file.seek(SeekFrom::Start(700))?;
    file.set_len(42)?;
    assert_eq!((file.len(), file.position()?), (42, 700));
    assert_eq!(file.read(&mut [0])?, 0);
    file.set_len(1100)?;
    assert_eq!((file.len(), file.position()?), (1100, 700));
    file.write_all(&[99])?;
    file.close()?;
    let mut file = File::open(TEMP)?;
    assert_eq!(file.set_len(3), Err(Error::InvalidHandle));
    let mut data = [0u8; 1100];
    file.read_exact(&mut data)?;
    assert_eq!(data[..42], [0x55; 42]);
    assert_eq!(data[700], 99);
    data[700] = 0;
    assert!(data[42..].iter().all(|b| *b == 0));
    file.close()?;
    fs::remove(TEMP)
}

#[unsafe(no_mangle)]
pub extern "C" fn main() -> i32 {
    pages();
    fs::with_mount(resize).unwrap();
    debug_log(format_args!("File resize passed\n"));
    0
}
