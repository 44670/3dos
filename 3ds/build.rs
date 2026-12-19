// SPDX-License-Identifier: GPL-3.0-only
fn main() {
    // These files participate in the final bare-metal link outside rustc.
    for path in [
        "boot/arm9/link.ld",
        "boot/arm11/link.ld",
        "../build/ff.o",
        "../build/menu.o",
    ] {
        println!("cargo:rerun-if-changed={path}");
    }
}
