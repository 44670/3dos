// SPDX-License-Identifier: GPL-3.0-only
//! Direct RGB565 test card. Send "mono", "wide" or "stereo" over USB.
#![no_std]

use three_dos::{
    debug_log, debug_readline,
    video::{self, HEIGHT, TopMode},
};

// Draw in memory order. Every store advances one pixel along a native LCD
// column. The concentric targets have different disparities in stereo.
fn target(pixels: &mut [u16], eye: i32) {
    let scale = (pixels.len() / (400 * HEIGHT)) as i32;
    for (x, column) in pixels.chunks_exact_mut(HEIGHT).enumerate() {
        let u = x as i32 / scale;
        let dx = u - 200;
        let far = (dx + 2 * eye).pow(2);
        let near = (dx - 3 * eye).pow(2);
        for (y, pixel) in column.iter_mut().rev().enumerate() {
            let dy = (y as i32 - 120).pow(2);
            *pixel = if near + dy < 28 * 28 {
                0xfda6
            } else if (55 * 55..60 * 60).contains(&(dx * dx + dy)) {
                0xffff
            } else if (86 * 86..94 * 94).contains(&(far + dy)) {
                0x46dc
            } else if !(28..372).contains(&u) && (24..216).contains(&y) {
                if x & 1 == 0 { 0xffff } else { 0 }
            } else if u % 20 == 0 || y % 20 == 0 {
                0x19e9
            } else {
                0x0884
            };
        }
    }
}

fn paint() {
    video::with_framebuffers(|f| {
        target(f.top, if f.right.is_some() { 1 } else { 0 });
        if let Some(right) = f.right {
            target(right, -1);
        }
        const BARS: [u16; 8] = [0xffff, 0xffe0, 0x07ff, 0x07e0, 0xf81f, 0xf800, 0x001f, 0];
        for (x, column) in f.bottom.chunks_exact_mut(HEIGHT).enumerate() {
            column[..48].fill(((x as u16 / 10) * 0x0841) | 0x0020);
            column[48..].fill(BARS[x / 40]);
        }
    });
    if !video::present() {
        debug_log(format_args!("Display timeout\n"));
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn main() -> i32 {
    debug_log(format_args!("Display test: mono | wide | stereo | quit\n"));
    paint();
    let mut line = [0; 65];
    loop {
        let Some(command) = debug_readline(&mut line) else {
            continue;
        };
        let mode = match command {
            "mono" => TopMode::Mono,
            "wide" => TopMode::Wide,
            "stereo" => TopMode::Stereo,
            "quit" => return 0,
            _ => {
                debug_log(format_args!("Unknown command\n"));
                continue;
            }
        };
        if video::set_top_mode(mode) {
            debug_log(format_args!("Mode {mode:?}\n"));
            paint();
        } else {
            debug_log(format_args!("Mode unavailable\n"));
        }
    }
}
