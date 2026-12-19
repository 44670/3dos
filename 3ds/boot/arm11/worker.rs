// SPDX-License-Identifier: GPL-3.0-only
//! One boot-owned queue slot, on a cache line separate from the boot handshake.
use crate::hw::*;

pub const STATE: usize = 0x200c_0080;
pub const REQUEST: usize = STATE + 32;
pub const COLD: u32 = 0x3057_4649;
pub const ONLINE: u32 = 0x3157_4649;
pub const DIST: usize = MPCORE + 0x1000;

pub fn signal(id: u32) {
    // A mono standalone app may have no timer and no distributor yet.
    if read32(DIST) & 1 == 0 {
        write32(DIST, 1);
        dsb();
    }
    write32(DIST + 0xf00, (2 << 16) | id);
    dsb();
}

pub fn busy() -> bool {
    if read32(STATE) != ONLINE {
        return false;
    }
    // Core 0 publishes this entire line with IRQs masked. FIRM writes its
    // reply after CPU1 has torn down the application mapping.
    unsafe { invalidate_lines(REQUEST, 32) };
    read32(REQUEST) != 0
}

// Called before any path can detach storage, disable the distributor,
// change the page tables or overwrite an image. Give short jobs one frame.
// SGI 2 can interrupt a nonreturning callback using its independent vectors.
pub fn stop() {
    while busy() {
        let start = now();
        while busy() {
            if elapsed(start, 17_000) {
                signal(2);
                break;
            }
        }
    }
    dmb();
}
