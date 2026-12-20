// SPDX-License-Identifier: GPL-3.0-only
//! Small programs can keep a subset and fetch the rest in sorted batches.
//! Resolve the subset and the block index at compile time. No reference to
//! the full table may survive in a program that only uses this path.

use super::{RECORDS, Record, triple};

const COMMON: &[Record] = include_bytes!(concat!(env!("OUT_DIR"), "/common12.bin"))
    .as_chunks::<21>()
    .0;

// Allow a sector-aligned start, even when the first record straddles sectors.
const WINDOW: usize = 16384;
const PER_BLOCK: usize = (WINDOW - 511) / size_of::<Record>();
const BLOCKS: usize = RECORDS.len().div_ceil(PER_BLOCK);
static FIRST: [u32; BLOCKS] = {
    let mut keys = [0; BLOCKS];
    let mut i = 0;
    while i < BLOCKS {
        keys[i] = triple(&RECORDS[i * PER_BLOCK]) >> 1;
        i += 1;
    }
    keys
};

fn block(code: u32) -> usize {
    FIRST.partition_point(|&key| key <= code).saturating_sub(1)
}

#[cfg(target_arch = "arm")]
#[unsafe(no_mangle)]
unsafe extern "C" fn d3_3ds_load_glyphs(
    codes: *const u32,
    out: *mut super::Glyph,
    count: usize,
) -> bool {
    use super::{DATA, Glyph, MISSING, find, unpack};
    use crate::fs::{File, SeekFrom};

    crate::hw::core0();
    if count == 0 {
        return true;
    }
    if codes.is_null() || out.is_null() || count > isize::MAX as usize / size_of::<Glyph>() {
        return false;
    }
    let codes = unsafe { core::slice::from_raw_parts(codes, count) };
    if !codes.is_sorted() || codes.iter().any(|&c| char::from_u32(c).is_none()) {
        return false;
    }

    let mut file = None;
    let mut window = [0; WINDOW];
    let mut loaded = None;
    let mut ok = true;
    for (i, &code) in codes.iter().enumerate() {
        let mut record = find(COMMON, code);
        if record.is_none() && ok {
            let page = block(code);
            let start = page * PER_BLOCK * size_of::<Record>();
            let offset = start & !511;
            let len = WINDOW.min(DATA.len() - offset);
            if loaded != Some(page) {
                if file.is_none() {
                    file = File::open("/3dos/fonts/mono12.bin").ok();
                }
                ok = file.as_mut().is_some_and(|f| {
                    f.len() as usize == DATA.len()
                        && f.seek(SeekFrom::Start(offset as u32)).is_ok()
                        && f.read_exact(&mut window[..len]).is_ok()
                });
                loaded = Some(page);
            }
            if ok {
                let records = window[start - offset..len].as_chunks::<21>().0;
                record = find(records, code);
            }
        }
        unsafe { out.add(i).write(record.map_or(MISSING, unpack)) };
    }
    file.is_none_or(|f| f.close().is_ok()) && ok
}

#[cfg(test)]
#[test]
fn resident_and_sector_aligned_lookups_match_embedded_records() {
    use super::{DATA, find};
    for record in RECORDS {
        let code = triple(record) >> 1;
        let start = block(code) * PER_BLOCK * size_of::<Record>();
        let end = DATA.len().min((start & !511) + WINDOW);
        assert_eq!(
            find(DATA[start..end].as_chunks::<21>().0, code),
            Some(record)
        );
    }
    for record in COMMON {
        assert_eq!(find(RECORDS, triple(record) >> 1), Some(record));
    }
    for ch in "A中文遊戲ゲーム한글".chars() {
        assert!(find(COMMON, ch as u32).is_some());
    }
}
