// SPDX-License-Identifier: GPL-3.0-only
//! Core 0 PICA submission. The application owns VRAM, state and synchronization.
use crate::{ffi, hw::*};
use core::sync::atomic::{AtomicU32, Ordering::Relaxed};

const GX: usize = 0x1040_0000;
const STATUS: usize = GX + 0x34;
const PPF: usize = GX + 0xc00;
const P3D: usize = GX + 0x1000;
const POWER: usize = 0x1014_1200;
const READY: u32 = 1;
pub const FILL0: u32 = 1 << 26;
pub const FILL1: u32 = 1 << 27;
pub const TRANSFER: u32 = 1 << 30;
pub const DRAW: u32 = 1 << 31;
const ALL: u32 = FILL0 | FILL1 | TRANSFER | DRAW;
static STARTED: AtomicU32 = AtomicU32::new(0);

pub(crate) fn vram(addr: usize, bytes: usize) -> bool {
    (0x1800_0000..0x1860_0000).contains(&addr) && addr & 7 == 0 && bytes <= 0x1860_0000 - addr
}

fn poll(mask: u32, expected: u32, timeout_us: u32) -> bool {
    if read32(STATUS) & mask != expected {
        if timeout_us == 0 {
            return false;
        }
        let start = now();
        while read32(STATUS) & mask != expected {
            // A debugger pause can span the entire operation.
            if elapsed(start, timeout_us) && read32(STATUS) & mask != expected {
                return false;
            }
        }
    }
    dsb();
    true
}

/// Reset just the geometry and rasterizer blocks. All PICA state must be
/// reissued. This leaves the display controllers and CPU clock alone.
#[unsafe(export_name = "d3_3ds_gpu_init")]
pub extern "C" fn init() -> bool {
    core0();
    let power = read32(POWER);
    if power & 0x1007f != 0x1007f
        || (read32(GX + 0x1c) | read32(GX + 0x2c) | read32(PPF + 0x18)) & 1 != 0
    {
        return false;
    }
    STARTED.store(0, Relaxed);
    write32(POWER, power & !0xc);
    dsb();
    delay(1);
    write32(POWER, power);
    dsb();
    write32(GX + 4, 0x70100);
    // With the libn3ds PSC priorities, the stereo display read counter
    // keeps its idle rate during concurrent VRAM rendering and scanout.
    write32(GX + 0x50, 0x2222_1200);
    write32(GX + 0x54, 0xff2);
    write32(P3D, 0);
    write32(P3D + 4 * 0x20, 0x1234_5678); // FINALIZE token
    write32(P3D + 4 * 0x30, 0xffff_fff0);
    write32(P3D + 4 * 0x34, 1); // Stop on completion.
    write32(P3D + 4 * 0x245, 1); // Enter configuration mode before list zero.
    dsb();
    STARTED.store(READY, Relaxed);
    true
}

// Status bits are sticky completions. An initially clear bit cannot tell
// an idle engine from a running one. Never acknowledge an unfinished job.
fn acquire(engine: u32, ack: usize) -> bool {
    let state = STARTED.load(Relaxed);
    if state & READY == 0 || (state & engine != 0 && read32(STATUS) & engine == 0) {
        return false;
    }
    write32(ack, 0);
    if !poll(engine, 0, 100) {
        return false;
    }
    STARTED.store(state | engine, Relaxed);
    true
}

/// Wait for all named engines. Zero microseconds polls once.
#[unsafe(export_name = "d3_3ds_gpu_wait")]
pub extern "C" fn wait(engines: u32, timeout_us: u32) -> bool {
    core0();
    engines != 0
        && engines & !ALL == 0
        && STARTED.load(Relaxed) & engines == engines
        && poll(engines, engines, timeout_us)
}

/// Submit a native command list. The SDK publishes the list itself.
/// # Safety
/// Supply valid PICA commands. Publish referenced resources separately and
/// keep all GPU inputs and outputs alive and exclusive until completion.
#[unsafe(export_name = "d3_3ds_gpu_submit")]
pub unsafe extern "C" fn submit(commands: *const u32, bytes: usize) -> bool {
    core0();
    let addr = commands.addr();
    let cached = (0x2000_0000..0x2800_0000).contains(&addr) && bytes <= 0x2800_0000 - addr;
    if bytes == 0
        || bytes & 15 != 0
        || addr & 7 != 0
        || !(cached || vram(addr, bytes))
        || !acquire(DRAW, P3D)
    {
        return false;
    }
    if cached {
        clean(addr, bytes);
    } else {
        dsb();
    }
    write32(P3D + 4 * 0x238, (bytes >> 3) as u32);
    write32(P3D + 4 * 0x23a, (addr >> 3) as u32);
    write32(P3D + 4 * 0x23c, 1);
    dsb();
    true
}

/// Fill a VRAM interval with a repeated 32-bit word on PSC channel 0 or 1.
/// # Safety
/// The destination must remain exclusive to that engine until it completes.
#[unsafe(export_name = "d3_3ds_gpu_fill")]
pub unsafe extern "C" fn fill(channel: u32, dest: *mut u8, bytes: usize, pattern: u32) -> bool {
    core0();
    let addr = dest.addr();
    if channel > 1 || bytes == 0 || bytes & 7 != 0 || !vram(addr, bytes) {
        return false;
    }
    let p = GX + 0x10 + channel as usize * 0x10;
    if !acquire(FILL0 << channel, p + 12) {
        return false;
    }
    write32(p, (addr >> 3) as u32);
    write32(p + 4, ((addr + bytes) >> 3) as u32);
    write32(p + 8, pattern);
    write32(p + 12, 0x201);
    dsb();
    true
}

fn transfer_bytes(dim: u32, format: u32, scale: u32) -> Option<usize> {
    let bpp = match format & 0xf {
        0 => 4,
        1 => 3,
        2..=4 => 2,
        _ => return None,
    };
    let width = (dim & 0xffff) as usize >> usize::from(scale != 0);
    let height = (dim >> 16) as usize >> usize::from(scale == 2);
    if width == 0 || height == 0 || scale == 3 {
        return None;
    }
    width.checked_mul(height)?.checked_mul(bpp)
}

fn start_transfer(src: usize, dst: usize, input: usize, output: usize) -> bool {
    if !vram(src, input)
        || !vram(dst, output)
        || (src < dst + output && dst < src + input)
        || !acquire(TRANSFER, PPF + 0x18)
    {
        return false;
    }
    write32(PPF, (src >> 3) as u32);
    write32(PPF + 4, (dst >> 3) as u32);
    true
}

/// Start a display transfer between VRAM regions using native PPF flags.
/// # Safety
/// Both packed dimensions and flags must describe valid, disjoint buffers.
/// Keep them available until TRANSFER completes. Texture copy uses a
/// different register layout and is not a display transfer.
#[unsafe(export_name = "d3_3ds_gpu_transfer")]
pub unsafe extern "C" fn transfer(
    src: *const u8,
    dst: *mut u8,
    input_dim: u32,
    output_dim: u32,
    flags: u32,
) -> bool {
    core0();
    let Some(input) = transfer_bytes(input_dim, flags >> 8, 0) else {
        return false;
    };
    let Some(output) = transfer_bytes(output_dim, flags >> 12, (flags >> 24) & 3) else {
        return false;
    };
    if flags & 8 != 0 || !start_transfer(src.addr(), dst.addr(), input, output) {
        return false;
    }
    write32(PPF + 8, output_dim);
    write32(PPF + 12, input_dim);
    write32(PPF + 16, flags);
    write32(PPF + 20, 0);
    write32(PPF + 24, 1);
    dsb();
    true
}

fn copy_span(bytes: usize, dim: u32) -> Option<usize> {
    let gap = (dim >> 16) as usize * 16;
    if gap == 0 {
        return Some(bytes);
    }
    let width = (dim & 0xffff) as usize * 16;
    // A transfer ending on a row boundary never touches the trailing gap.
    let gaps = (bytes - 1).checked_div(width)?;
    bytes.checked_add(gaps.checked_mul(gap)?)
}

/// Copy raw bytes with independent row gaps. PPF dimensions count 16-byte blocks.
/// # Safety
/// Keep both disjoint VRAM spans available until TRANSFER completes.
#[unsafe(export_name = "d3_3ds_gpu_texture_copy")]
pub unsafe extern "C" fn texture_copy(
    src: *const u8,
    dst: *mut u8,
    bytes: usize,
    input_dim: u32,
    output_dim: u32,
) -> bool {
    core0();
    if bytes == 0 || bytes & 15 != 0 {
        return false;
    }
    let Some(input) = copy_span(bytes, input_dim) else {
        return false;
    };
    let Some(output) = copy_span(bytes, output_dim) else {
        return false;
    };
    if !start_transfer(src.addr(), dst.addr(), input, output) {
        return false;
    }
    write32(PPF + 0x10, 8);
    write32(PPF + 0x14, 0);
    write32(PPF + 0x20, bytes as u32);
    write32(PPF + 0x24, input_dim);
    write32(PPF + 0x28, output_dim);
    write32(PPF + 0x18, 1);
    dsb();
    true
}

/// Scan out complete, linear RGB565 VRAM pages in native LCD order.
/// # Safety
/// Wait for writers first. Do not reuse these pages until the next swap.
#[unsafe(export_name = "d3_3ds_gpu_present")]
pub unsafe extern "C" fn present(top: *const u16, right: *const u16, bottom: *const u16) -> bool {
    ffi::video(|v| v.present_vram(top.addr(), right.addr(), bottom.addr(), true))
}
