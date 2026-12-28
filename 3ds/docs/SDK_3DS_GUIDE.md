# 3DOS SDK for Nintendo 3DS

This guide covers 3DOX applications on Old and New 3DS. See the [general SDK guide](../../docs/SDK_GENERAL_GUIDE.md) for portable input and drawing code, or the [SDK reference](../sdk/README.md) for the full API.

## Try the SDK

Follow the [quick start](../../README.md#quick-start) to install 3DOS. Open **hello.3dox**. Tap a row or use Up / Down and A. Press **Y** to return to the demo list and **SELECT** to leave the application.

| Demo | Controls |
| --- | --- |
| Piano | Start with the volume low. Tap or slide across the keys, or select a note with the D-pad and press A. L/R change octaves, X changes voice and B stops playback. |
| [3D Orbit](../examples/keys/orbit.c) | Tilt with the Circle Pad or use the C-stick for finer movement. A pauses or resumes. L/R or the first slider changes the depth. In stereo, START or X toggles the L/R eye chart. On New 3DS and New 3DS XL, use Left/Right or the second slider to move the barrier through positions 0–11. Tap **Fixed** to restore the default. B returns to the list. A 2DS or unavailable stereo driver gets a 2D preview. |
| Input monitor | Inspect the keys, touch and Circle Pad. On New models a gold dot shows the C-stick and the ZL/ZR indicators light up when pressed. START opens the monitor from the demo list, Piano or a 2D preview. Press it again to return. |

Open the [interactive New 3DS parallax barrier diagram](new3ds-barrier.html) in a browser. If you are reading on GitHub, download the HTML file first. Drag the eyes in **Fixed** mode, then try **Manual** or **Follow** to see how the slits direct the two images. The diagram works offline.

## Build your first 3DOX

Set up the [build tools](BUILD_AND_TEST.md#building). From the repository root, build the SDK and examples.

```sh
make sdk
make -C 3ds/examples/keys
make build/read.3dox build/display.3dox
```

- **C** — Copy `3ds/examples/keys/build/hello.3dox` to the console SD card or follow the [touch and sound walkthrough](../sdk/README.md#start-a-new-c-application) to create your own application. See [Hello 3DOS](../examples/keys/main.c) for the complete demo.
- **Rust** — The [`no_std` examples](../sdk/README.md#rust-examples) build as `build/read.3dox` and `build/display.3dox`. The [SD reader](../sdk/examples/read.rs) opens a file and the [display test](../sdk/examples/display.rs) switches screen modes.

Launch the file from the browser or use the [USB debugger](USB_DEBUG.md) to reload it and inspect both screens. See [SDK notices](../sdk/NOTICE.md) for source attribution and licensing.

## Read the controls

Use the [primary gamepad and touch surface](../../docs/SDK_GENERAL_GUIDE.md#read-current-input) for every model. The Circle Pad drives `lx` and `ly`. The lower screen has one contact in `touch[0].fingers[0]` while `touch[0].down` is true. SELECT maps to Back, and L/R to LB/RB.

For the C-stick and ZL/ZR, call `d3_3ds_enable_new3ds_inputs()` in C or `three_dos::enable_new3ds_inputs()` in Rust once at startup. Old models return false without an I2C probe. Keep every essential action available on Old 3DS. See [controls and sound](../sdk/README.md#controls-and-sound) for the axis and trigger fields.

For [slider-driven stereo](../sdk/README.md#drawing), check `d3_3ds_is_800_240_supported()` first. Sample `d3_3ds_get_3d_slider()` every few frames. Use wide 2D at 0 and a stereo pair at 1–100. Ignore -1. Keep the same physical aspect ratio in both modes.

### Calibrate the sticks

Open **START → Calibrate sticks** in the browser. On New 3DS, choose the Circle Pad or C-stick. Press **A** and release the stick. Trace the outer edge of the Circle Pad or push the C-stick in all four directions. Once the four markers turn green, press **A** to preview and **A** again to save. **B** cancels. **X** then **A** restores defaults for the selected stick.

Each SDK reads its own settings. Without a saved center, the Circle Pad looks for a stable rest position during the first second of input. The C-stick uses zero offset by default. Small idle fluctuations are expected. Set a dead zone in the game if needed.

## Handle POWER

Call `d3_process_events_and_scan_input()` once per [game tick](../../docs/SDK_GENERAL_GUIDE.md#build-a-game-loop). A short POWER press runs [exit callbacks](../sdk/README.md#power-and-exit-callbacks), flushes output and unmounts the SD card on core 0. Console-only loops can use `d3_debug_readline()`. Calling `d3_present()` alone leaves the request pending.

Return from `main` to leave a game. The SDK performs cleanup and reloads the browser with the original selection. A direct USB debug launch returns to the monitor.

## Frame budget

The SDK runs on ARM11 core 0. Use [core 1](../sdk/README.md#compute-jobs) for independent batches. On supported New 3DS hardware the SDK requests 804 MHz and enables L2. Use `d3_3ds_set_cpu_mode(D3_CPU_MODE_OLD)` to profile at 268 MHz with L2 off. Verify the [actual clock and cache settings](../sdk/README.md#application-contract). The extra RAM stays powered and mapped across profile changes. Restrict allocations to common FCRAM when measuring Old 3DS memory use.

The SDK starts each C or Rust image in VFP11 RunFast mode. Small values can flush to zero and NaNs use the default payload. See the [floating-point startup settings](../sdk/README.md#application-contract) before porting numerical code.

At 60 Hz, budget **16.7 ms** per frame. Wide and stereo modes each double the upper screen's pixel count.

- **Target 30 fps** with `d3_3ds_set_swap_interval(2)`. CPU and GPU presents count rendering time toward the two refreshes. Interval 1 is the default. For async swaps, poll `d3_3ds_present_due()` before queuing and `d3_3ds_present_ready()` before drawing on the freed page.
- **Budget a worker job** in cycles. On core 0 compute the budget from `d3_3ds_cpu_hz()`. Inside the callback use the local instructions `d3_3ds_begin_worker_cycles()` and `d3_3ds_worker_cycles()`. The [worker example](../sdk/README.md#compute-jobs) shows the ownership rules.
- **Keep frequently accessed state compact.** The 16 KiB L1 data cache also holds stack and other working data. On a New 3DS XL at 804 MHz, dependent reads took about 5 ns in L1 and 34 ns in L2. Old 3DS has no L2.
- **Time drawing separately from presentation** with Rust `time_us().wrapping_sub(start)` or unsigned C `d3_time_us() - start`. Include cache writeback when budgeting for hardware reads. Log outside the timed loop.
- **Link the font you need.** [UTF-8 drawing](../sdk/README.md#optional-utf-8-text) uses a 12 px Fusion Pixel font. Text drawing, measurement and glyph lookup can share a 778 KiB embedded font. For smaller images the browser demonstrates `d3_3ds_load_glyphs` and `d3_draw_glyph` with a resident subset and an SD font. ASCII drawing and UTF-8 conversion work independently.

## Draw in cached FCRAM

- **Draw and blend directly on the back page.** Use Rust `video::with_framebuffers` or C `d3_framebuffer`. For RGB565, index `x * 240 + 239 - y`. Visiting columns from bottom to top gives consecutive stores.
- **Skip the clear** when replacing both screens. Reacquire pointers after every present or mode change. Partial updates must account for both alternating pages.
- **Reuse a CPU frame** with Rust `video::copy_front_to_back()` or C `d3_3ds_copy_front_to_back()` before drawing an overlay. It copies both visible screens including the second eye in stereo. It returns false during a pending swap, a framebuffer borrow or VRAM scanout. Once both pages match, redraw only the overlay on subsequent frames.
- **Present once.** The SDK writes back the visible ranges through L1 and active L2 before switching the LCD pages. It skips the unused eye in mono. No manual flush or VRAM copy is needed.
- **For row-major games**, rotate once with `video::copy_rgb565` or an opaque full-screen `d3_blit` at (0, 0). Use a separate, 4-byte-aligned source. Same-core reads need no source clean.
- **Avoid per-pixel blending in uncached VRAM.** An uncached load waits for the [ARM11 store buffer](https://documentation-service.arm.com/static/5e8e1e0388295d1e18d368b2#page=285) to drain. Interleaving a load with every store repeats the wait.

## Draw with PICA

Use the [raw GPU calls](../sdk/README.md#pica-submission) for hardware rendering. The application controls the shaders, PICA registers and VRAM layout. Keep render targets and linear LCD pages in VRAM. Bake reusable geometry in FCRAM, clean it once and share it between the eyes. See the [GPU notes](../../docs/3DS_GPU_NOTES.md) for timings and hardware pitfalls.

Build [Exozone Racing](../examples/race/README.md) with `make race` for a complete stereo example with a shared reflection pass, track visibility lists and CSND music.

## Reuse PCM samples

For an immutable sample bank, call `d3_3ds_clean_data_cache(bank, bytes)` once after writing it. Check the result, then use `d3_3ds_audio_play_static` with an even **sample count** for each note. All 32 voices accept PCM. Voices 8 through 13 can also produce square waves. Use `d3_audio_play` for buffers that change between plays.

## Scratchpad memory

**The heap uses FCRAM only.** For CPU scratch space, choose a fixed address and check the range on core 0. Use the pointer only after the SDK returns `true`. For example, a program can keep the address constant in its fast path and keep a fallback in FCRAM.

```c
typedef struct { uint32_t entries[16384]; } Lookup;
static Lookup *const fast = (Lookup *)D3_3DS_AXI_WRAM_BASE;
static Lookup fallback;

static Lookup *init_lookup(void) {
    Lookup *table = d3_3ds_request_fast_mem(fast, sizeof(*fast)) ? fast : &fallback;
    for (unsigned i = 0; i < 16384; i++)
        table->entries[i] = i * i;
    return table;
}
```

In Rust use `mmu::request_fast_mem(ptr, size)` with a pointer based on `mmu::AXI_WRAM_BASE` or `mmu::DSP_RAM_BASE`. Both APIs are read-only queries. Check ranges in any order, including while a worker is running. Repeated and overlapping queries are valid. The application must coordinate storage, alignment and access across cores. Initialize bytes before reading them. Keep hardware buffers in FCRAM or VRAM.

Both models currently offer up to 508 KiB of AXI WRAM at `0x1FF80000`. The [boot mailbox](../BOOT.md) can lower the limit. The SDK returns `false` for an unavailable mapping, an empty range, arithmetic overflow or any byte outside the allowed range.

At startup the SDK waits for core 1 to restore its boot word before mapping one shared write-back, execute-never 1 MiB section at `0x1FF00000`. If the handshake fails, use the FCRAM fallback for this image. Keep the reserved AXI tail and final boot page untouched.

DSP RAM can provide another 512 KiB at `D3_3DS_DSP_RAM_BASE` (`0x1FF00000`). Query the two regions separately, even for adjacent ranges. The SDK checks that the DSP is held in reset with its clock off and that both sets of eight 32 KiB banks are already assigned in order to the CPUs. It leaves power and bank settings unchanged. Keep those settings stable during use. 3DOS audio uses CSND. The MMU cannot catch accesses outside the allowed range within this section. QTM RAM remains unmapped.

| [Physical memory](https://3dbrew.org/wiki/Memory_layout) | Old 3DS | New 3DS | Random read | Sequential read |
| --- | ---: | ---: | ---: | ---: |
| QTM RAM | — | 4 MiB | 45 ns | 442 MiB/s |
| AXI WRAM | 512 KiB | 512 KiB | 59 ns | 288 MiB/s |
| DSP RAM | 512 KiB | 512 KiB | 59 ns | 289 MiB/s |
| FCRAM | 128 MiB | 256 MiB | 167 ns | 174 MiB/s |

Measured on one New 3DS XL at 804 MHz with a 32 KiB working set, MMU and data caches off. Old 3DS timings are unmeasured. The SDK keeps the same image, stack and display bounds in common FCRAM on both models. Query `d3_3ds_extended_fcram_size()` for the optional CPU data bank at `0x28000000` before accessing it.

### When AXI helps

On a New 3DS family console at 268 MHz with L2 off, [scratch.3dox](../tests/README.md#core-1-and-axi-wram) alternated write-back FCRAM and AXI buffers on core 1. The table shows the median of 21 jobs per buffer including dispatch and join. Each job used a 401,424-byte working buffer. The previous SDK (`2c21357`) used 4 KiB pages. We ran the old and new builds in A/B/B/A order, with matching outputs throughout. The first pair gave these timings.

| Work per job | FCRAM (new build) | AXI 4 KiB pages | AXI 1 MiB section |
| --- | ---: | ---: | ---: |
| 512 neighborhood queries among 8,192 particles | 3.490 ms | 2.465 ms | 2.252 ms |
| 4,096 bilinear samples, scattered | 2.751 ms | 1.850 ms | 1.731 ms |
| Same, near adjacent cells | 1.007 ms | 0.944 ms | 0.936 ms |
| 4,096 light lookups, scattered | 1.451 ms | 1.014 ms | 0.909 ms |
| Same, grouped in 4 × 4 tiles | 0.758 ms | 0.668 ms | 0.640 ms |
| 4,096 four-cell light deposits, scattered | 2.860 ms | 1.785 ms | 1.673 ms |
| Same, near adjacent cells | 0.874 ms | 0.801 ms | 0.793 ms |

Improve locality first. A grouped FCRAM lookup beat a scattered AXI lookup. Use AXI for irregular access that remains, such as particle lists and flow maps. Check the [whole frame](../../docs/3DS_GPU_NOTES.md#tidelock) when a second core runs alongside the GPU.

## SD paths

Use FAT32. The path **on the card** is `/3dos/menu.3dox`. On a computer that mounts the card at `/sd`, the same file is `/sd/3dos/menu.3dox`.

The bootloader mounts the console SD card read-only. It does not access the filesystem on the DSpico microSD or write NAND. In an application, Rust and newlib stdio share 16 [read/write file slots](../sdk/README.md#console-sd-files).

**Batch SD access.** Keep streams open for sequential 16 KiB reads or use Rust `fs::with_mount` for many small files. Writes synchronize on core 0. Group save data into a buffer and write outside the frame loop.

**Reserve a save file.** For a known upper bound, declare `static const d3_save slot = {"garden/slot1.sav", 8u * 1024 * 1024};`. Call `d3_save_prepare(slot)` once to reserve two slots in `/3dos_save/garden/slot1.sav`. Check the result. Save the actual bytes with `d3_save_write(slot, data, used)` and load with `d3_save_read(slot, buffer, capacity)`. The SDK shows an English warning before writing and updates only the inactive slot's data sectors. See [preallocated saves](../sdk/README.md#preallocated-saves) for error handling and space requirements.

**Recover a file replacement.** Reserve the `.tmp` and `.bak` suffixes for `d3_replace_file`. At load time `d3_recover_file` restores a missing primary from its backup. After reading and validating the primary, call `d3_finish_file_recovery` to discard leftover siblings. See [the failure cases](../sdk/README.md#recovering-a-replacement).
