# Running 3DOX tests locally

[The simulator](../tools/d3sim.py) boots the ARM9 and ARM11 sections of `3dos.firm` with the virtual SD slot empty. It inserts the test card after USB enumeration and uploads the requested 3DOX over the virtual DSpico. A menu on the test card stays available to applications. It needs Python 3 and Unicorn. No physical console, USB passthrough, ELF, symbol reader or mounted SD card is required. Run from the root of a 3DOS source checkout or the extracted source archive.

```sh
python3 -m pip install --target tmp/test-tools unicorn==2.1.4
make -j2 build/3dos.firm build/hello.3dox build/sdk_memory.3dox
python3 3ds/tools/d3sim.py build/hello.3dox --frames 2 --new-3ds \
  --keys 0x8 --touch 109 169 --circle -360 230 --cstick 80 0 --zl --out-dir tmp/keys
python3 3ds/tools/d3sim.py build/sdk_memory.3dox --out-dir tmp/mapping
```

Only the FIRM target is needed when testing your own application. Use `UNICORN_PATH` to point to a different Python package directory. Leave Python assertions enabled.

Run `make test` for the SDK, both boot paths and the browser. The [shutdown tests](test_shutdown.py) inject MCU events while loading, paused, writing and returning from a game. They check both screen buffers, callback order and SD teardown before the simulated power cut. The [service tests](test_services.py) inject PPI 30 into an SDK-free ARM loop and check New 3DS barrier readback, rejected I2C1 calls, missing IRQs and bus errors. The [image tests](test_images.py) check the 64 KiB v4 header, target, segment loads, exact zero-fill and untouched gaps across SD, USB and menu launches. The [subsystem tests](test_subsystems.py) cover TOML manifests, folder priority, multiple matches and local binaries. The [menu tests](test_menu.py) cover folder shortcuts, EXE arguments, settings and DSpico probe failures. Run `make check-release` to [boot the files in the release ZIP](check_release.py) on a simulated console.

- Choose a new output directory for each run. It receives `debug.log`, `sim.json` and PNGs for the last displayed pages. The top PNG is 400 or 800 columns. Stereo adds `right.png`. Programs without a presentation have no PNGs.
- The CSND model uses the programmed sample timer and byte count to complete one-shot PCM16 voices. `sim.json` reports `pcm_started` and `pcm_completed`. Stopped or replaced voices do not count as completions. Looping PCM and tones stay active until stopped. The simulator does not play or record audio.
- The MCU calendar stays at 2026-12-28 12:00:00 for reproducible runs. Set `sim.machine.mcu.rtc` to seven BCD bytes to test another reading. The order is seconds, minutes, hours, weekday, day, month and two-digit year.
- `--frames N` stops after N SDK presentations. Use `--samples N` instead to wait for N complete input samples, even on a static screen. Omit both for a debug application that returns from `main`. The simulator checks the normal stop through the USB monitor after SDK cleanup. Build with `D3_DEBUG=1` to capture log calls, including output longer than the monitor ring.
- `--card path.img` accepts a raw FAT image with 512-byte sectors. Guest writes go to a per-run memory overlay that disappears on close. Without a file, a disposable sparse FAT32 card contains an empty `/3dos`.
- `--new-3ds` acknowledges the clock change and models PL310 control and maintenance registers. Default runs exercise the base clock and no L2. Synthetic timer ticks and host CPU time cannot predict hardware frame rate, cache performance, audio quality or SD throughput.
- `--timeout` limits host seconds per run after upload. A timeout is terminal. Unicorn can reissue a side-effecting MMIO operation when resumed at an arbitrary instruction. Recreate the simulation to retry.

To check the FIRM monitor with a client that never polls, build `make build/irq_only.3dox`. The [assembly program](irq_only.S) installs its vectors, calls INIT and spins. In a USB debug session use `:pause`, `:regs` and `:reset`. A standalone launch has no exit path.

The [profile tests](test_profile.py) inject PPI 30 into the compiled SDK and read both sample streams over virtual USB. They cover the two timer rates, clock wrap, masked ticks, pause and resume, the exit chord, thread IDs, ELF lookup and CSV export. A [poll-only client](profile.c) links the same simulated network archive in debug and ordinary builds.

## Preallocated saves

[The save tests](test_save.py) run the actual SDK on ARM11 with disposable
FAT16 and FAT32 images. They compare write addresses to the sectors reported
by a normal file read, replay power cuts after every sector, damage the newest
copy and verify display latches at the first write. With `dosfstools`, an
8 MiB round trip on a sparse FAT32 image also checks both allocation tables,
the unchanged directory and `fsck.fat -n`. The write counts measure requests
to the card. Console latency depends on the hardware and card.

## Core 1 and AXI WRAM

Boot the current `3dos.firm` and enter USB Debug. Run each test to completion before reloading.

```sh
make -j2 build/mp.3dox build/threads.3dox build/preempt.3dox build/scratch.3dox build/cadence.3dox
python3 3ds/tools/d3ox.py reload build/mp.3dox
python3 3ds/tools/d3ox.py reload build/threads.3dox
python3 3ds/tools/d3ox.py reload build/preempt.3dox
python3 3ds/tools/d3ox.py logs
python3 3ds/tools/d3ox.py reload build/scratch.3dox
python3 3ds/tools/d3ox.py logs
python3 3ds/tools/d3ox.py reload build/cadence.3dox
python3 3ds/tools/d3ox.py logs
```

[threads.c](threads.c) exercises cooperative scheduling, sleep and join on core 0. [preempt.c](preempt.c) checks overlapping progress in two bounded floating-point loops on core 1 alongside a Thumb callback. It also checks invalid stacks, a faulted batch and a subsequent single job. Run on a console to validate timer delivery, VFP continuity and worker reuse.

[mp.c](mp.c) checks both cache directions, a full 512 KiB DSP RAM round trip when available, repeated and overlapping AXI range queries across all 508 KiB, queries during a job, worker exceptions and a stuck job at exit. [scratch.c](scratch.c) alternates bank order for 21 pairs per workload at 268 MHz with L2 off. It prints medians and 10th to 90th percentiles in microseconds. A completed run ends with `PASS` and the application exit message. [Simulator tests](test_mp.py) run both ARM11 paths serially and inject interrupts to check the startup section mapping, wake timeout, read-only queries, cancellation and reuse. Cache coherence and timing require hardware.

[mp.c](mp.c) also checks polling before join, a faulted job and a one-millisecond cycle budget.

[cadence.c](cadence.c) copies a CPU frame from the front to the back and checks every pixel on both screens in mono and, when supported, wide mode. It compares 128 silent triggers of a 60,800-sample buffer with and without a per-note cache clean. It then times 24 frames each at intervals 1 and 2, followed by two asynchronous runs at interval 2. The last run spends 24 ms per frame before asking to swap. Run at minimum brightness and leave screenshots off until the test exits.

## Scripted tests

Run with `PYTHONPATH=3ds/tools python3` from the project root. Each input call replaces the complete held state. `keys` uses the physical HID order, active high. Bits 0–11 are A, B, SELECT, START, Right, Left, Up, Down, R, L, X and Y. The SDK maps these to the portable button mask. Touch uses unrotated lower LCD pixels and Circle Pad axes range from -2047 to 2047.

Use `new_3ds=True` for `sim.input(cstick=(80, 0), zl=True, zr=False)`. C-stick inputs range from -127 to 127, positive right and up. The simulator converts them to the two signed diagonal sensor readings and clamps each reading. The application must [enable the extra inputs](../docs/SDK_3DS_GUIDE.md#read-the-controls).

```python
from d3sim import Simulator

with Simulator("build/hello.3dox") as sim:
    sim.input(keys=8, touch=(109, 169))
    sim.run(frames=1)
    assert sim.machine.pixel(1, 109, 169) == 0xFE8C
    sim.save("tmp/press")
    sim.input()
    sim.run(frames=2)
    assert sim.machine.pixel(1, 109, 169) != 0xFE8C
    sim.save("tmp/release")
```

Each frame run resumes from a non-destructive PDC scanline read after both page swaps. Use `sim.run(samples=3)` to advance by input polls when presentations are intermittent. The last keys and ADC bytes are already latched at this stop. New input takes effect on the next scan. Saving a checkpoint leaves the application untouched. The report records cumulative wall and process CPU seconds spent running the simulation and servicing scripted commands, excluding upload and PNG encoding. Use identical programs, inputs and card contents when comparing runs.

After the first frame or sample of a debug app, `sim.command("state")` sends a line through the cooperative USB console and returns the log bytes emitted during those polls. Commands and responses are application specific. Hello 3DOS also accepts `sim.command("press START")`. A command may advance the simulation by several frames.

For custom probes, `sim.machine.a11` and `sim.machine.a9` are the Unicorn CPUs. `sim.machine` also implements the [USB transport](../tools/d3ox.py) for cooperative debug commands. USB queries can advance a live app to its next poll. See [the simulator tests](test_simulator.py) for display mode changes and overlay checks. Use [Console](fixture.py) for SD cold boot and firmware tests, [App](sdk_fixture.py) for lower-level SDK testing and [Power](power_fixture.py) for clock and cache failure injection. The [verification notes](../docs/BUILD_AND_TEST.md#verification) describe what the simulator models and its limits.
