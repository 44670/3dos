// SPDX-License-Identifier: GPL-2.0-or-later
//! NTR command generation for the DSpico public card protocol.
//! 2026-12-17. Ported Josh McGuigan's linux-3ds-linux dspico_key1.c to Rust for ARM9.
//! Only the three command packets leave ARM9. No tables in the image.
use crate::mail;
use core::ptr::{read_volatile, write_volatile};

const WORDS: usize = 18 + 4 * 256;
const BASE: *const u32 = 0x01ff_e428 as _;
type Table = [u32; WORDS];

// Pairs are stored least significant word first.
fn encrypt(t: &Table, [mut lo, mut hi]: [u32; 2]) -> [u32; 2] {
    for p in &t[..16] {
        let z = hi ^ p;
        let [a, b, c, d] = z.to_be_bytes();
        let sum = t[18 + a as usize].wrapping_add(t[274 + b as usize]);
        hi = lo ^ (sum ^ t[530 + c as usize]).wrapping_add(t[786 + d as usize]);
        lo = z;
    }
    [hi ^ t[16], lo ^ t[17]]
}

fn expand(t: &mut Table, code: &mut [u32; 3]) {
    [code[1], code[2]] = encrypt(t, [code[1], code[2]]);
    [code[0], code[1]] = encrypt(t, [code[0], code[1]]);
    for (i, p) in t[..18].iter_mut().enumerate() {
        *p ^= code[i & 1].swap_bytes();
    }
    let mut pair = [0; 2];
    for i in (0..WORDS).step_by(2) {
        pair = encrypt(t, pair);
        t[i] = pair[1];
        t[i + 1] = pair[0];
    }
}

pub fn prepare(game: u32) -> bool {
    let mut t = [0; WORDS];
    for (i, w) in t.iter_mut().enumerate() {
        *w = unsafe { read_volatile(BASE.add(i)) };
    }
    if t.iter().all(|v| *v == t[0]) {
        return false;
    }
    let mut code = [game, game >> 1, game << 1];
    expand(&mut t, &mut code);
    expand(&mut t, &mut code);
    for (i, op) in [1, 4, 10].into_iter().enumerate() {
        let [lo, hi] = encrypt(&t, [0, op << 28]);
        mail::write(mail::COMMANDS + i * 2, hi);
        mail::write(mail::COMMANDS + i * 2 + 1, lo);
    }
    for w in &mut t {
        unsafe { write_volatile(w, 0) };
    }
    true
}
