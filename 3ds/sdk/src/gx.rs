// SPDX-License-Identifier: GPL-3.0-only
//! Initialize the shader banks and texture units before the client submits list zero.
use crate::hw::{delay, dsb, elapsed, now, read32, write32};

pub const POWER: usize = 0x1014_1200;
pub const ENABLED: u32 = 0x1007f;
const GX: usize = 0x1040_0000;
const P3D: usize = GX + 0x1000;
const DONE: usize = GX + 0x34;
const DRAW: u32 = 1 << 31;
// The loader clears the first top page and keeps the first column black.
// Neither an outgoing nor an incoming application owns this memory.
const BLACK: usize = 0x1830_0000;

// Bit 16 must stay high while any of the seven active-low resets is asserted.
fn pulse() {
    let power = read32(POWER);
    dsb();
    write32(POWER, power & !0x0c);
    dsb();
    delay(2); // At least one whole timer tick, including at 804 MHz.
    write32(POWER, power);
    dsb();
}

fn wait(bit: u32, expected: u32) -> bool {
    let start = now();
    while read32(DONE) & bit != expected {
        if elapsed(start, 2_000) && read32(DONE) & bit != expected {
            return false;
        }
    }
    dsb();
    true
}

const WORDS: usize = 896;

// Build one immutable native list. Like libctru, split writes at 256
// parameters and keep each packet 64-bit aligned. Never issue a draw.
#[repr(C, align(128))]
struct List {
    words: [u32; WORDS],
    len: usize,
}

impl List {
    const fn write(&mut self, reg: u32, mask: u32, value: u32) {
        self.words[self.len] = value;
        self.words[self.len + 1] = (mask << 16) | reg;
        self.len += 2;
    }

    const fn zeros(&mut self, port: u32, count: usize) {
        assert!(count > 0 && count <= 256 && count % 2 == 0);
        // All payload words and the final padding word start at zero.
        self.words[self.len + 1] = ((count as u32 - 1) << 20) | (15 << 16) | port;
        self.len += count + 2;
    }

    const fn uniforms(&mut self, base: u32) {
        self.write(base, 15, 0x7fff_0000); // All 16 booleans false.
        let mut i = 1;
        while i <= 4 {
            self.write(base + i, 15, 0);
            i += 1;
        }
        self.write(base + 0x10, 15, 0x8000_0000);
        self.zeros(base + 0x11, 256);
        self.zeros(base + 0x11, 128); // 96 vectors, four f32 words each.
    }

    const fn texture(&mut self, base: u32, format: u32) {
        self.write(base, 15, 0);
        self.write(base + 1, 15, (8 << 16) | 8);
        self.write(base + 2, 15, 0);
        self.write(base + 3, 15, 0);
        self.write(base + 4, 15, (BLACK >> 3) as u32);
        self.write(format, 15, 7); // L8, nearest, clamp, level zero.
    }
}

static INITIAL: List = {
    let mut list = List {
        words: [0; WORDS],
        len: 0,
    };
    // Disable geometry and broadcast vertex state to every shader unit.
    list.write(0x229, 0xb, 0);
    list.write(0x253, 3, 0);
    list.write(0x244, 1, 0);
    list.write(0x252, 15, 0);
    list.write(0x254, 15, 0);
    list.write(0x289, 15, 0xa000_0000);
    list.uniforms(0x280); // Geometry
    list.uniforms(0x2b0); // Vertex
    list.write(0x080, 0xb, 0x1000); // All samplers disabled.
    list.texture(0x081, 0x08e);
    let mut face = 0x086;
    while face <= 0x08a {
        list.write(face, 15, (BLACK >> 3) as u32 & 0x3f_ffff);
        face += 1;
    }
    list.write(0x08b, 15, 1);
    list.texture(0x091, 0x096);
    list.texture(0x099, 0x09e);
    list.write(0x080, 4, 1 << 16); // Invalidate the texture cache.
    list.write(0x22a, 15, 0);
    list.write(0x231, 15, 1); // Invalidate transformed vertices.
    list.write(0x25e, 8, 0);
    list.write(0x25e, 8, 0);
    list.write(0x010, 15, 0x1234_5678);
    if list.len & 3 != 0 {
        list.write(0x010, 15, 0x1234_5678);
    }
    list
};

fn configure() {
    write32(GX + 4, 0x70100);
    // Preserve the measured stereo scanout priorities.
    write32(GX + 0x50, 0x2222_1200);
    write32(GX + 0x54, 0xff2);
    write32(P3D, 0);
    write32(P3D + 4 * 0x20, 0x1234_5678);
    write32(P3D + 4 * 0x30, 0xffff_fff0);
    write32(P3D + 4 * 0x34, 1);
    write32(P3D + 4 * 0x245, 1); // Enter configuration mode before list zero.
    dsb();
}

// A stale completion cannot establish that our list ran. On timeout,
// stop the command reader before its image can be replaced.
fn seed() -> bool {
    if wait(DRAW, 0) {
        // The list is read-only image data, published by the image loader.
        write32(P3D + 4 * 0x238, (INITIAL.len / 2) as u32);
        write32(P3D + 4 * 0x23a, (INITIAL.words.as_ptr().addr() >> 3) as u32);
        write32(P3D + 4 * 0x23c, 1);
        dsb();
        if wait(DRAW, DRAW) {
            write32(P3D, 0);
            dsb();
            if wait(DRAW, 0) {
                return true;
            }
        }
    }
    pulse();
    configure();
    false
}

/// A live SDK client can reinitialize P3D without touching scanout or DMA.
pub fn init() -> bool {
    pulse();
    configure();
    seed()
}
