# 3DOS contributor instructions

This is a hobby project, relax, don't overthink.

## Language

Always write source code, comments, documentation, tests and commit messages in English.

## Licensing and platform boundaries

- Offer project-owned portable SDK work under `MIT OR GPL-3.0-only`. This is a choice of licenses. The portable Rust crate lives in `sdk/portable/`. The original public C declarations in `sdk/include/3dos.h` and the Hello 3DOS C sources and headers in `examples/keys/` carry the same choice.
- Distribute the 3DS SDK libraries, bootloader under GPLv3.
- For future targets such as Steam Deck, select the MIT option for shared sources if desired. Check the target backend and every other dependency separately. Keep the MIT copyright and permission notice when using that option.
- Direct ports from compatible upstream code such as the GPL-3.0-or-later parts of libn3ds are welcome in the GPL 3DS backend.
- For portable work, use GPL references only to learn hardware facts such as register behavior. Keep independently written logic and track the source of specifications. Do not translate GPL implementation code or copy opaque initialization scripts, tables, assets or tests into dual-licensed files.

## Performance

- Budget 16.7 ms at 60 Hz on core 0. Record the clock and L2 state. Old 3DS has no L2.
- Keep CPU drawing, blending and LCD pages in write-back FCRAM. Traverse columns in memory order. Present cleans only the visible back page before swapping. See the [3DS rendering guide](docs/SDK_3DS_GUIDE.md#draw-in-cached-fcram).
- Keep one cache policy per physical page. Clean L1 and active L2 before hardware reads. Same-core blits need no source clean. Uncached VRAM loads stall behind pending stores.
- Allocate only from FCRAM. Leave cache replacement to hardware. See [scratchpad memory](docs/SDK_3DS_GUIDE.md#scratchpad-memory) for measured latency and bandwidth.
- SD blocks core 0. Use sequential 16 KiB reads, group writes and reuse a mount for batches. Check sync and close errors before a handoff.
- Verify pixels with [fbbench](tests/fbbench.c). Time copies and synchronization on hardware. Separate display waits, dependent-load latency and streaming bandwidth.
- Keep `d3_time_us()` on the free-running private counter. Share core 0 PPI 30 at 10 ms between USB debugging and the New 3DS barrier. Keep IRQ work bounded and leave application callbacks to the foreground.
- Process foreground events in `d3_process_events_and_scan_input()` and `d3_debug_readline()`. Only the former advances input. Keep `d3_present()` free of application callbacks.

## Building and checking changes

Use `tmp/` for local scratch files and `refs/` for research checkouts. Keep these and `build/` out of version control. Preserve the fixed-address 3DOX v3 handoff with a 64 KiB file header, exact BSS clearing and the core 0 checks on exported SDK calls.

Keep the first 1 MiB of FCRAM reserved for the menu with its integrated loader, the FIRM boot code, USB monitor, argument block and service stacks. Link applications at `0x20100000`. Keep both SDK stacks below the shared display pages at `0x27EF9800`. Keep AXI WRAM unmapped. Load SD images directly into the opposite slot and close all handles, unmount FatFs and stop the SD controller before handoff. See [BOOT.md](BOOT.md) for the exact bounds.

Reuse the [ARM simulator](tests/README.md) for local 3DOX checks, scripted input and screenshot comparisons. Keep application-specific replay logic in the application project. Run `make test` for SDK and loader changes. Run `make portable` for the shared sources and `make kit` for local development archives. Run `make check-release WEMU=../wemu` for the sole public download, `3dos-3ds-copy-to-sd.zip`. Keep subsystem binaries in `/3dos/subsystems/` and game data in `/3dos/games/<platform>/`. Include only the bundled WineMine demo. Exclude personal games, saves, traces and AOT sidecars. Check that the portable archive can build without the rest of the repository and that the 3DS archives contain the matching source, licenses and notices. Distinguish emulated tests from physical hardware results.
