// SPDX-License-Identifier: GPL-3.0-only
//! ARM11 section and small-page mappings for the active 3DOX.
use crate::{
    hw::{self, PAGE_RO, PAGE_RW, SECTION_RO, SECTION_RW},
    image,
};
use core::arch::asm;

unsafe extern "C" {
    static mut __d3_l1: [u32; 4096];
    static __d3_ro_end: u8;
    static __d3_static_end: u8;
}

pub const PAGE_SIZE: usize = 4096;
const MASK: usize = PAGE_SIZE - 1;
const SECTION_SIZE: usize = 1 << 20;
const DATA: u32 = PAGE_RW | 1; // Shared WB, privileged RW, XN.
/// Start of the optional CPU data bank above the common application slot.
pub const EXTENDED_FCRAM_BASE: usize = image::END;
const EXTENDED_SIZE: usize = 128 << 20;
const EXTENDED_ATTR: u32 = SECTION_RW | (1 << 4); // Shared WB, privileged RW, XN.

/// Number of additional bytes available to the application on both cores.
/// Query on core 0. A later change to the CPU clock preserves the mapping.
#[unsafe(export_name = "d3_3ds_extended_fcram_size")]
pub extern "C" fn extended_fcram_size() -> usize {
    hw::core0();
    let first = unsafe {
        (&raw const __d3_l1)
            .cast::<u32>()
            .add(EXTENDED_FCRAM_BASE >> 20)
            .read_volatile()
    };
    if first == EXTENDED_FCRAM_BASE as u32 | EXTENDED_ATTR {
        EXTENDED_SIZE
    } else {
        0
    }
}

pub(crate) fn readonly_end() -> usize {
    (&raw const __d3_ro_end).addr()
}

// The only possible mixed section above the reserved MiB is the one
// containing the image's read/write boundary. A menu can reuse this table
// for CPU1, which needs menu globals but no writable FIRM pages.
#[unsafe(link_section = ".bss.d3_private.image")]
static mut BOUNDARY: PageTable = PageTable::EMPTY;

fn boundary_descriptor() -> u32 {
    (&raw const BOUNDARY).addr() as u32 | 1
}

/// Build the initial image mappings for both CPUs with the data cache off.
pub(crate) fn map_fcram(l1: &mut [u32; 4096], debug: bool) {
    let end = readonly_end();
    let section = end & !(SECTION_SIZE - 1);
    if section != end {
        let limit = if section == image::MENU {
            image::BOOT
        } else {
            image::END
        };
        let tail = unsafe { &mut *(&raw mut BOUNDARY) };
        for (i, entry) in tail.0.iter_mut().enumerate() {
            let address = section + i * PAGE_SIZE;
            let writable = (end..limit).contains(&address);
            *entry = address as u32 | if writable { PAGE_RW } else { PAGE_RO };
        }
    }
    for base in (image::APP..image::END).step_by(SECTION_SIZE) {
        l1[base >> 20] = if base >= end {
            base as u32 | SECTION_RW
        } else if base < section {
            base as u32 | SECTION_RO
        } else {
            boundary_descriptor()
        };
    }
    l1[image::MENU >> 20] = reserved_mapping(debug);

    // The LGR2 mode 5 handshake enables the second bank. Never probe RAM
    // on older hardware or extend the loader's image, stack or LCD slots.
    if hw::image_base() == image::APP && hw::fast_clock() {
        for base in (EXTENDED_FCRAM_BASE..EXTENDED_FCRAM_BASE + EXTENDED_SIZE).step_by(SECTION_SIZE)
        {
            l1[base >> 20] = base as u32 | EXTENDED_ATTR;
        }
    }

    // The section includes the boot ROM release word. CPU1 must have
    // restored it and entered the FIRM dispatcher before we enable the MMU.
    if axi_limit() > AXI_WRAM_BASE && crate::mp::online() {
        l1[AXI_SLOT] = AXI_SECTION;
    }
}

/// The worker only reads its request while translated. Its FIRM dispatcher
/// writes the reply after switching the MMU off.
pub(crate) fn map_worker_fcram(l1: &mut [u32; 4096]) {
    let start = image::APP >> 20;
    let end = (image::END + extended_fcram_size()) >> 20;
    unsafe {
        let src = (&raw const __d3_l1).cast::<u32>().add(start);
        core::ptr::copy_nonoverlapping(src, l1.as_mut_ptr().add(start), end - start);
    }
    l1[AXI_SLOT] = axi_descriptor();
    l1[image::MENU >> 20] = if hw::image_base() == image::MENU {
        boundary_descriptor()
    } else {
        image::MENU as u32 | SECTION_RO
    };
}

#[unsafe(link_section = ".bss.d3_private.reserved")]
static mut RESERVED: PageTable = PageTable::EMPTY;

/// Only a running browser or USB monitor uses FIRM data and its main stack.
/// Both standalone and debug vectors need the fault and IRQ stacks.
fn reserved_mapping(debug: bool) -> u32 {
    use crate::debug_abi::monitor_data;
    let menu = hw::image_base() == image::MENU;
    let services = debug || menu;
    let end = readonly_end();
    let data = monitor_data();
    let table = unsafe { &mut *(&raw mut RESERVED) };
    for (page, entry) in table.0.iter_mut().enumerate() {
        let address = image::MENU + page * PAGE_SIZE;
        let writable = match address {
            ..image::BOOT => menu && address >= end,
            image::BOOT => true, // Mailbox, brightness, power latch and CPU1 dispatch.
            ..crate::exec::PARAMS => services && data.contains(&address),
            crate::exec::PARAMS => false,
            ..0x200f_0000 => true,
            _ => services,
        };
        *entry = address as u32 | if writable { PAGE_RW } else { PAGE_RO };
    }
    table.0.as_ptr() as u32 | 1
}

/// CPU1 is parked before any handoff. Limit the writable window to pages
/// covered by the verified menu header. Restore protection on every I/O error.
pub(crate) fn load_menu<T>(address: usize, size: usize, load: impl FnOnce() -> T) -> T {
    assert!(
        hw::image_base() == image::APP
            && (image::MENU..image::BOOT).contains(&address)
            && (1..=image::BOOT - address).contains(&size)
    );
    let first = address & !MASK;
    let count = (address + size - first).div_ceil(PAGE_SIZE);
    let protect = |attr| {
        hw::with_interrupts_masked(|| {
            let table = (&raw mut RESERVED)
                .cast::<u32>()
                .wrapping_add((first - image::MENU) / PAGE_SIZE);
            for i in 0..count {
                let address = first + i * PAGE_SIZE;
                unsafe { table.add(i).write_volatile(address as u32 | attr) };
            }
            hw::publish_mappings(table.addr(), count * 4);
        })
    };
    protect(PAGE_RW);
    let result = load();
    protect(PAGE_RO);
    result
}

/// A coarse descriptor assigns one domain to an entire MiB. Give each
/// protected controller its own virtual section and exactly one page.
pub(crate) fn map_io(l1: &mut [u32; 4096]) {
    use crate::i2c::{BARRIER_BASE, I2C1, I2C2, MCU_BASE};
    const IO: usize = 0x1010_0000;
    const SPI1: usize = 0x1016_0000;
    const DEVICE: u32 = (1 << 10) | (1 << 4) | 7; // Shared Device, privileged RW, XN.
    #[unsafe(link_section = ".bss.d3_private.io")]
    static mut TABLES: [PageTable; 3] = [const { PageTable::EMPTY }; 3];
    let [identity, mcu, barrier] = unsafe { &mut *(&raw mut TABLES) };
    for (page, entry) in identity.0.iter_mut().enumerate() {
        let address = IO + page * PAGE_SIZE;
        let descriptor = address as u32 | DEVICE;
        match address {
            SPI1 => (),
            I2C2 => mcu.0[page] = descriptor,
            I2C1 => barrier.0[page] = descriptor,
            _ => *entry = descriptor,
        }
    }
    l1[IO >> 20] = identity.0.as_ptr() as u32 | 1;
    l1[MCU_BASE >> 20] = mcu.0.as_ptr() as u32 | (1 << 5) | 1;
    l1[BARRIER_BASE >> 20] = barrier.0.as_ptr() as u32 | (2 << 5) | 1;
}

/// DSP code and data banks, usable only when already assigned to the CPUs.
pub const DSP_RAM_BASE: usize = 0x1ff0_0000;
/// AXI scratch memory on both models, subject to the boot mailbox limit.
pub const AXI_WRAM_BASE: usize = 0x1ff8_0000;
// The final page holds the boot ROM's CPU1 release word at 0x1fffffdc.
const AXI_END: usize = 0x1fff_f000;
const AXI_SLOT: usize = AXI_WRAM_BASE >> 20;
// One shared write-back, privileged RW, execute-never section for DSP and AXI.
const AXI_SECTION: u32 = (AXI_SLOT as u32) << 20 | SECTION_RW | (1 << 4);

fn axi_limit() -> usize {
    // Existing v4 loaders zero this word. A later loader can reserve a
    // page-aligned tail without requiring the application to be relinked.
    match crate::mail::read(crate::mail::AXI_LIMIT) as usize {
        0 => AXI_END,
        limit if limit <= AXI_END && limit & MASK == 0 => limit,
        _ => AXI_WRAM_BASE,
    }
}

fn axi_descriptor() -> u32 {
    unsafe {
        (&raw const __d3_l1)
            .cast::<u32>()
            .add(AXI_SLOT)
            .read_volatile()
    }
}

// Only accept an idle DSP and two complete, linear sets of eight 32 KiB
// banks. A remapped bank could alias another range in the shared section.
fn dsp_ram_available() -> bool {
    const PDN_DSP: usize = 0x1014_1230;
    const BANKS: usize = 0x1014_0000;
    if hw::read8(PDN_DSP) & 3 != 0 {
        return false;
    }
    (0..16).all(|i| hw::read8(BANKS + i) == (0x80 | ((i as u8 & 7) << 2)))
}

/// Check a nonempty range within either DSP RAM or AXI WRAM.
/// This query neither reserves bytes nor changes either core's mappings.
/// The application owns the layout and synchronization between users.
#[unsafe(export_name = "d3_3ds_request_fast_mem")]
pub extern "C" fn request_fast_mem(ptr: *mut u8, size: usize) -> bool {
    hw::core0();
    let start = ptr.addr();
    if size == 0 || start < DSP_RAM_BASE || axi_descriptor() != AXI_SECTION {
        return false;
    }
    let Some(end) = start.checked_add(size) else {
        return false;
    };
    if start < AXI_WRAM_BASE {
        end <= AXI_WRAM_BASE && dsp_ram_available()
    } else {
        end <= axi_limit()
    }
}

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
