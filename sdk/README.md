# 3DOS SDK

SPDX-License-Identifier: MIT OR GPL-3.0-only

The recipient may choose the MIT License or GNU GPL version 3 only. The portable archive includes both texts under `LICENSES/`. Under the MIT option, retain the copyright and permission notice in `LICENSES/MIT.txt`. The project repository keeps the same texts in its root `LICENSES/` directory.

This standalone Rust crate uses `no_std`, forbids unsafe code and has no Cargo dependencies. It operates on caller-owned buffers and normalized input values. It can run on a desktop or form part of a future handheld backend. It does not require devkitARM, the 3DS bootloader, platform drivers or a particular display size.

## Build

Run these commands from the project root or the crate directory with a Rust 2024 edition toolchain.

```sh
cargo build --offline --locked --release
cargo test --offline --locked
```

## Drawing

`Canvas` uses rows starting at the upper left. `RotatedCanvas` stores columns bottom to top. Coordinates are always relative to the upper left. The constructor takes width, height and stride in pixels. Include padding in the storage for each row or column. Only visible pixels are written.

```rust
use three_dos_core::{Axis, Canvas, button_edges};

let mut pixels = [0u16; 16 * 8];
let mut screen = Canvas::new(&mut pixels, 12, 8, 16).unwrap();
screen.clear(0x0000);
screen.fill(0, 0, 5, 4, 0xf800);
screen.line(0, 7, 11, 7, 0xffff);
assert_eq!(pixels[0], 0xf800);
assert_eq!(pixels[7 * 16 + 11], 0xffff);

let horizontal = Axis::new(100, 3900).unwrap();
assert_eq!(horizontal.map(3900, 319), 319);
assert_eq!(button_edges(0b01, 0b10), (0b10, 0b01));
```

The surface supports clipped shapes, RGB565 sprites with optional color keys, and text with a caller-supplied glyph function. The backend owns the pixel allocation, font data, event sources, timing, audio and presentation.

## C interface

`include/3dos_core.h` declares the shared clock, exit, console and drawing functions. Link a backend that implements them. On Nintendo 3DS, include `<3dos.h>` for both shared and console-specific declarations.

The [input header](include/3dos_input.h) and [Rust types](src/pad.rs) describe one current-state snapshot per scan. Slot zero is primary in both `pad` and `touch`. Letters match the hardware labels. Games keep their own button history and can use `button_edges(previous, current)` to detect presses and releases.

## Optional C sources in the portable ZIP

The archive also carries the dual-licensed C declarations in `include/3dos.h` and the Hello 3DOS sources in `examples/keys/` (piano, input monitor and stereo renderer). They illustrate the existing C interface. A new platform must supply the functions it uses and handle any mapping from the two logical screens to its own display. The portable archive provides source only. It contains no 3DS runtime or binary library.
