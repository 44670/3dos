# 3DOS SDK general guide

A 3DOS game links the SDK into its executable and owns the main loop. Keep game rules, input handling and drawing independent of the console. The platform backend supplies startup, device input, timing, audio, storage and display output.

For a ready-to-run application, start with the [Nintendo 3DS SDK guide](../3ds/docs/SDK_3DS_GUIDE.md).

## Choose a starting point

- **Rust** — The [portable core](../sdk/README.md) provides RGB565 drawing and input helpers. It uses `no_std`, has no Cargo dependencies and works with buffers you supply.
- **C** — Use the [shared C declarations](../sdk/include/3dos_core.h) and link your platform backend. On 3DS, [`<3dos.h>`](../3ds/sdk/include/3dos.h) includes the shared declarations and console extensions. When porting to a new platform, implement the functions your game uses in that backend.
- **Existing applications** — A [subsystem](../3ds/docs/SUBSYSTEMS.md) can provide the APIs an application expects from another platform.

## Draw a frame on your computer

From the repository root, create a small Rust project with a Rust 2024 toolchain.

```sh
cargo new --bin --vcs none tmp/sdk-demo
cd tmp/sdk-demo
cargo add --offline --path ../../sdk
```

Replace `src/main.rs` with this example. It simulates a button press, maps a horizontal input to a pixel and draws a white marker.

```rust
use three_dos_core::{Axis, Canvas, button, button_edges};

fn main() {
    let mut pixels = [0u16; 16 * 8];
    let mut screen = Canvas::new(&mut pixels, 16, 8, 16).unwrap();
    let (pressed, _) = button_edges(0, button::A);
    let x = Axis::new(0, 1023).unwrap().map(512, 15);

    screen.clear(0);
    if pressed & button::A != 0 {
        screen.pixel(i32::from(x), 4, 0xffff);
    }
    assert_eq!(pixels[4 * 16 + 8], 0xffff);
}
```

Run `cargo run --offline`. The assertion checks the pixel at (8, 4) in memory. No window opens.

## Build a game loop

1. **Process events and sample input.** Call `d3_process_events_and_scan_input()` in C or `three_dos::process_events_and_scan_input()` in Rust. Pass the snapshot by reference to each part of the game.
2. **Update the game.** Advance the simulation using elapsed time from the backend. At 60 Hz, the whole frame has about 16.7 ms.
3. **Draw the frame.** Use `Canvas` for rows or `RotatedCanvas` for columns stored bottom to top. Both use a top-left origin. Specify stride in pixels, including padding.
4. **Present when ready.** Give the completed buffer to the backend. Keep processing events even when the screen does not change.

The application chooses when to run [exit callbacks](../3ds/sdk/README.md#power-and-exit-callbacks) by processing events at a safe point. A console loop can process events with `d3_debug_readline()` without taking another input sample. Returning from `main` also runs exit callbacks.

For a bounded calculation, try `d3_mp_start_excore(core_id, callback, arg0, arg1)`. Give the job immutable input and its own output buffer. Work on the current frame while it prepares the next. To avoid waiting, poll `d3_mp_ready(core_id)` and keep using the previous frame's data while the job runs. A completed job can still have failed. Join each accepted job once with `d3_mp_join_excore(core_id)` and use its output only on success. Keep a local fallback for unavailable cores and failed jobs. The callback cannot use SDK services.

## Read current input

The [C snapshot](../sdk/include/3dos_input.h) and [Rust snapshot](../sdk/src/pad.rs) have the same layout. Each scan returns a timestamp in microseconds, four gamepads and four touch surfaces. `pad[0]` and `touch[0]` are primary. Check `connected` before using a slot and `capabilities` for optional pad features. Unused slots and reserved bytes are zero.

Use `buttons` directly for continuous actions. For one-shot actions, keep the previous mask in the game and compare it once per tick. Rust provides `button_edges(previous, current)`. The equivalent C code is

```c
static uint64_t previous;
d3_input input = d3_process_events_and_scan_input();
uint64_t current = input.pad[0].buttons;
uint64_t pressed = current & ~previous;
uint64_t released = previous & ~current;
previous = current;
```

- A, B, X and Y follow the letters printed on the device. Use `abxy_layout` to place them in a diagram or bind actions by position.
- Both sticks follow the [Xbox XInput axis convention](https://learn.microsoft.com/en-us/windows/win32/api/xinput/ns-xinput-xinput_gamepad). Left and down reach -32768, right and up reach 32767, and the center is zero. The SDK maps each axis independently. Games choose their own dead zones, radial limits and response curves.
- Triggers use 16 bits, from 0 to 65535.
- A touch surface reports `down`, a separate `click_down` and up to ten contacts. Read the first `count` entries in `fingers`. Each contact has a stable ID until lift. Coordinates start at the top left of the surface. Use its `width` and `height` to scale them.

## Reuse the core

Run `make portable` from the repository root to create `build/3dos-portable.zip`. It contains the Rust crate, the C declarations and the Hello 3DOS C sources. Supply the target's drivers and runtime separately. See the [license terms](../LICENSE) and each source file’s SPDX identifier.
