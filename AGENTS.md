# 3DOS contributor instructions

This is a hobby project, relax, don't overthink.

## Language

Always write source code, comments, documentation, tests and commit messages in English.

## Licensing and platform boundaries

- Use `MIT OR GPL-3.0-only` for the shared SDK in `sdk/`, the public 3DS header and the Hello 3DOS C sources in `3ds/examples/keys/`. Mark each source file with its SPDX identifier.
- Keep 3DS code, tools, hardware tests and platform guides under `3ds/`. The 3DS backend can depend on `sdk/`. The shared SDK must build independently.
- Prefix public Nintendo 3DS-specific C APIs with `d3_3ds_`. Use `d3_` for platform-independent APIs. Keep New 3DS input opt-in and the Old 3DS path free of extra device probes.
- Distribute the 3DS SDK libraries and bootloader under GPLv3.
- For future targets such as Steam Deck, select the MIT option for shared sources if desired. Check the target backend and every other dependency separately. Keep the MIT copyright and permission notice when using that option.
- Direct ports from compatible upstream code such as the GPL-3.0-or-later parts of libn3ds are welcome in the GPL 3DS backend.
- For portable work, use GPL references only to learn hardware facts such as register behavior. Keep independently written logic and track the source of specifications. Do not translate GPL implementation code or copy opaque initialization scripts, tables, assets or tests into dual-licensed files.

## Performance

- Budget 16.7 ms at 60 Hz on core 0. Record the clock and L2 state. Old 3DS has no L2.
- Keep CPU drawing, blending and LCD pages in write-back FCRAM. Traverse columns in memory order. Present cleans only the visible back page before swapping. See the [3DS rendering guide](3ds/docs/SDK_3DS_GUIDE.md#draw-in-cached-fcram).
- Keep one cache policy per physical page. Clean L1 and active L2 before hardware reads. Same-core blits need no source clean. Uncached VRAM loads stall behind pending stores.
- Allocate only from FCRAM. Leave cache replacement to hardware. See [scratchpad memory](3ds/docs/SDK_3DS_GUIDE.md#scratchpad-memory) for measured latency and bandwidth.
- AXI WRAM may be mapped as an explicit scratchpad after boot. Protect the Core 1 release word at `0x1FFFFFDC` until the first wake. Keep one cache policy per page and stop all users before handoff.
- Target Old 3DS in Exozone Racing. Use cores 0 and 1, 268 MHz with L2 off, the first 128 MiB of FCRAM, 6 MiB of VRAM and only scratch memory available on Old 3DS. Report the actual test model.
- SD blocks core 0. Use sequential 16 KiB reads, group writes and reuse a mount for batches. Check sync and close errors before a handoff.
- Verify pixels with [fbbench](3ds/tests/fbbench.c). Time copies and synchronization on hardware. Separate display waits, dependent-load latency and streaming bandwidth.
- Keep [GPU notes](docs/3DS_GPU_NOTES.md) concise. Record reproducible PICA findings, including the machine and workload. Distinguish emulator behavior from console results.
- Use signed XInput stick axes with right and up positive. Keep dead zones and response curves in applications.
- Keep `d3_time_us()` on the free-running private counter. Share core 0 PPI 30 at 10 ms between USB debugging and the New 3DS barrier. Keep IRQ work bounded and leave application callbacks to the foreground. Reserve Domain 1 for the MCU on I2C2 and Domain 2 for the New 3DS barrier on I2C1. Only PPI 30 may access I2C1.
- Process foreground events in `d3_process_events_and_scan_input()` and `d3_debug_readline()`. Only the former advances input. Keep `d3_present()` free of application callbacks.
- Let applications return from `main`. The SDK runs exit callbacks and restores the parent browser or direct USB debug session.

## wemu

Develop every wemu target directly in the sibling `../wemu-public-git` checkout. Keep local games, saves and replays in its ignored `private/` folder. Leave generated WebAssembly out of Git. Update the 3DOS workflow pin when the player changes.

## Building and checking changes

Use `tmp/` for local scratch files and `refs/` for research checkouts. Keep these and `build/` out of version control. Keep the fixed-address 3DOX v4 handoff with a 64 KiB file header. Load segments directly, clear only RW tails and include untouched NOINIT reservations in slot checks. Keep core 0 checks on exported SDK calls.

Keep the first 1 MiB of FCRAM reserved for the menu with its integrated loader, the FIRM boot code, USB monitor, argument block and service stacks. Link applications at `0x20100000`. Keep both SDK stacks below the shared display pages at `0x27EF9800`. Load SD images directly into the opposite slot and close all handles, unmount FatFs and stop the SD controller before handoff. See [BOOT.md](3ds/BOOT.md) for the exact bounds.

Test 3DS changes on real hardware over DSpico USB by default. Use simulation alone only for a specific reason, such as unavailable hardware, fault injection or a risk to existing data. Report the reason and distinguish hardware results from simulation.

Keep both backlights at minimum throughout USB debugging, including app launches, pauses and waits for the user. Raise brightness temporarily only after the user explicitly confirms they are at the console and want it brighter for the current playtest. Restore minimum brightness as soon as the playtest ends or the user steps away. Leave the saved menu brightness unchanged.

Reuse the [ARM simulator](3ds/tests/README.md) for local 3DOX checks, scripted input and screenshot comparisons. Keep application-specific replay logic in the application project. Run `cargo test --locked --offline` for the shared SDK. Use `make 3ds` for console binaries and `make test` for SDK and loader changes. Run `make portable` for the shared sources and `make kit` for local development archives. Run `make check-release` for the sole public download, `3dos-3ds-copy-to-sd.zip`. Keep subsystem binaries in `/3dos/subsystems/` and game data in `/3dos/games/<platform>/`. Build Exozone Racing from source as `/3dos/race.3dox`. The only bundled Windows demo is WineMine. Exclude personal games, saves, traces and AOT sidecars. Check that the portable archive builds on its own. Keep source archives in the development kit and out of SD ZIPs. Include licenses and notices, and link both exact source revisions in the release notes.
