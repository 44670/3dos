// SPDX-License-Identifier: GPL-3.0-only
fn main() {
    // These files participate in the final bare-metal link outside rustc.
    for path in ["boot/arm9/link.ld", "boot/arm11/link.ld"] {
        println!("cargo:rerun-if-changed={path}");
    }
    if std::env::var_os("CARGO_FEATURE_USB_ONLY").is_none() {
        println!("cargo:rerun-if-changed=../build/ff.o");
        println!("cargo:rerun-if-changed=../build/menu.o");
    }
}
