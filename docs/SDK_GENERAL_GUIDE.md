# 3DOS SDK general guide

A 3DOS game links the SDK into its executable and owns the main loop. Keep game rules, input handling and drawing independent of the console. The platform backend supplies startup, device input, timing, audio, storage and display output.

For a ready-to-run application, start with the [Nintendo 3DS SDK guide](SDK_3DS_GUIDE.md).

## Choose a starting point

- **Rust** — The [portable core](../sdk/portable/README.md) provides RGB565 drawing and input helpers. It uses `no_std`, has no Cargo dependencies and works with buffers you supply.
- **C** — Use the [public header](../sdk/include/3dos.h) and link the SDK for your target. When porting to a new platform, implement the functions your game uses in that backend.
- **Existing applications** — A [subsystem](SUBSYSTEMS.md) can provide the APIs an application expects from another platform.

## Draw a frame on your computer

From the repository root, create a small Rust project with a Rust 2024 toolchain.

```sh
cargo new --bin --vcs none tmp/sdk-demo
cd tmp/sdk-demo
cargo add --offline --path ../../sdk/portable
```

Replace `src/main.rs` with this example. It simulates a button press, maps a horizontal input to a pixel and draws a white marker.

```rust
use three_dos_core::{Axis, Canvas, button_edges};

fn main() {
    let mut pixels = [0u16; 16 * 8];
    let mut screen = Canvas::new(&mut pixels, 16, 8, 16).unwrap();
    let (pressed, _) = button_edges(0, 1);
    let x = Axis::new(0, 1023).unwrap().map(512, 15);

    screen.clear(0);
    if pressed & 1 != 0 {
        screen.pixel(i32::from(x), 4, 0xffff);
    }
    assert_eq!(pixels[4 * 16 + 8], 0xffff);
}
```

Run `cargo run --offline`. The assertion checks the pixel at (8, 4) in memory. No window opens.

## Build a game loop

1. **Process events and sample input.** Start each tick with `d3_input in = d3_process_events_and_scan_input();` in C or `let input = three_dos::process_events_and_scan_input();` in Rust. Share this snapshot across the tick. Use `pressed` for one-shot actions and `held` for continuous movement.
2. **Update the game.** Advance the simulation using elapsed time from the backend. At 60 Hz, the whole frame has about 16.7 ms.
3. **Draw the frame.** Use `Canvas` for rows or `RotatedCanvas` for columns stored bottom to top. Both use a top-left origin. Specify stride in pixels, including padding.
4. **Present when ready.** Give the completed buffer to the backend. Keep processing events even when the screen does not change.

The application chooses when to run [exit callbacks](../sdk/README.md#power-and-exit-callbacks) by processing events at a safe point. A console loop can process events with `d3_debug_readline()` without taking another input sample. Returning from `main` also runs exit callbacks.

## Reuse the core

Run `make portable` from the repository root to create `build/3dos-portable.zip`. It contains the Rust crate, the C declarations and the Hello 3DOS C sources. Supply the target's drivers and runtime separately. See the [license map](../LICENSE) for the shared sources and the linked libraries.
