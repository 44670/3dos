// SPDX-License-Identifier: GPL-3.0-only
//! Optional ARM11 small-page mappings for applications with a guest address
//! space. Regular SDK applications allocate no second-level tables here.
use crate::hw;
use core::arch::asm;

unsafe extern "C" {
    static mut __d3_l1: [u32; 4096];
    static __d3_static_end: u8;
}

pub const PAGE_SIZE: usize = 4096;
const MASK: usize = PAGE_SIZE - 1;
const DATA: u32 = (1 << 10) | (1 << 6) | (1 << 4) | 0xf; // Shared WB, privileged RW, XN.

/// A coarse table covers one 1 MiB virtual range. Keep it in identity-mapped
/// FCRAM at a fixed address for the entire lifetime of the application.
#[repr(C, align(1024))]
pub struct PageTable([u32; 256]);

impl PageTable {
    pub const EMPTY: Self = Self([0; 256]);

    /// Install a 4 KiB data page. Existing mappings, device sections, low
    /// null pointers and high vectors are never replaced.
    ///
    /// # Safety
    /// Use a unique static table per virtual section. The caller owns the
    /// physical page exclusively, outside the image, stack and display pages.
    /// Never access the backing identity address during the loan. Cached
    /// aliases use identical attributes. Initialize the page before reading.
    pub unsafe fn map(&mut self, va: usize, pa: usize) -> bool {
        hw::core0();
        if (va | pa) & MASK != 0
            || !valid_guest(va)
            || !((&raw const __d3_static_end).addr()..=0x27ef_9800 - PAGE_SIZE).contains(&pa)
            || hw::image_base() != 0x2010_0000
        {
            return false;
        }
        hw::without_irq(|| {
            let first = unsafe { (&raw mut __d3_l1).cast::<u32>().add(va >> 20) };
            let descriptor = self.0.as_ptr().addr() as u32 | 1;
            let previous = unsafe { first.read_volatile() };
            if previous != 0 && previous != descriptor {
                return false;
            }
            let index = (va >> 12) & 255;
            if self.0[index] != 0 {
                return false;
            }
            self.0[index] = pa as u32 | DATA;
            if previous == 0 {
                // Publish the entire cleared table before linking it.
                hw::clean(self.0.as_ptr().addr(), 1024);
                unsafe { first.write_volatile(descriptor) };
                hw::clean(first.addr(), 4);
            } else {
                hw::clean((&raw const self.0[index]).addr(), 4);
            }
            invalidate(va);
            true
        })
    }

    /// Remove a previously mapped page and return its physical address.
    ///
    /// # Safety
    /// All references and guest accesses to this mapping must have ended.
    pub unsafe fn unmap(&mut self, va: usize) -> Option<usize> {
        hw::core0();
        if va & MASK != 0 || !valid_guest(va) {
            return None;
        }
        hw::without_irq(|| {
            let first = unsafe { (&raw const __d3_l1).cast::<u32>().add(va >> 20) };
            if unsafe { first.read_volatile() } != self.0.as_ptr().addr() as u32 | 1 {
                return None;
            }
            let entry = &mut self.0[(va >> 12) & 255];
            let pa = *entry as usize & !MASK;
            if pa == 0 {
                return None;
            }
            *entry = 0;
            hw::clean((entry as *mut u32).addr(), 4);
            invalidate(va);
            Some(pa)
        })
    }
}

fn valid_guest(va: usize) -> bool {
    (0x0001_0000..0x1000_0000).contains(&va) || (0x3000_0000..0x8000_0000).contains(&va)
}

fn invalidate(va: usize) {
    hw::dsb();
    unsafe {
        asm!(
            "mcr p15, 0, {va}, c8, c7, 1",
            "mcr p15, 0, {va}, c7, c10, 4",
            "mcr p15, 0, {va}, c7, c5, 4",
            va = in(reg) va, options(nostack, preserves_flags)
        );
    }
}
