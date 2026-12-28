# 3DOS Rust and C SDK

The SDK links the ARM11 startup code and a Rust `no_std` runtime into one fixed-address 3DOX v4 application. A C program supplies `int main(int argc, char **argv)` or `int main(void)`. The loader verifies the payload and clears the declared BSS. Return from `main` to go back to the file browser or USB debugger.

The [Rust file reader](examples/read.rs) and [RGB565 display test](examples/display.rs) run without a heap or libc. The [C header](include/3dos.h) defines the C interface. [Hello 3DOS](../examples/keys/main.c) is a complete C application with a touch piano, stereo software renderer and input monitor. See the [source notices](NOTICE.md) before distributing a linked binary.

The [shared SDK](../../sdk/README.md) provides drawing and input helpers. The 3DS backend supplies startup, hardware drivers and the C entry points. Linked 3DS applications use GPLv3. See the [license terms](../../LICENSE) and individual file headers.

The prebuilt SDK directory includes the [general SDK guide](../../docs/SDK_GENERAL_GUIDE.md), the [Nintendo 3DS guide](../docs/SDK_3DS_GUIDE.md), `COPYING.txt` and `3dos-source.zip`. When distributing a linked 3DS application, include its corresponding source and build instructions as well.

## Rust examples

Build from the project root using Rust nightly with `rust-src` and devkitARM. Both examples are ARMv6 hard-float static libraries with a `#[unsafe(no_mangle)] pub extern "C" fn main() -> i32` entry. The [build rules](../targets.mk) link the Rust SDK, startup object, FatFs and compiler helpers into the final ELF. Use these examples as templates for a `no_std` game.

```sh
make build/read.3dox build/display.3dox
python3 3ds/tools/d3ox.py reload build/read.3dox
python3 3ds/tools/d3ox.py logs
python3 3ds/tools/d3ox.py console build/display.3dox
```

The first example checks the first four bytes and length of the console's `/boot.firm`. The display test accepts `mono`, `wide`, `stereo` and `quit`. Capture the left and right images using `:screen top build/left.png` and `:screen right build/right.png` in stereo. Use `:quit` to leave the host console. The matching FIRM monitor reports wide and stereo pages.

## Build the C example

Build the SDK locally with `make sdk` at the project root. This requires Rust nightly with `rust-src`, GNU Make, Python 3 and devkitARM. The default devkitARM location is `/opt/devkitpro/devkitARM`. Override `DEVKITARM` for other installations.

```sh
make -C 3ds/examples/keys
python3 3ds/tools/d3ox.py info 3ds/examples/keys/build/hello.3dox
```

Running `make 3ds` in the project root also builds `build/hello.3dox` and the Luma payload.

### Choose the writable data alignment

Applications default to 1 MiB alignment so both CPUs can map the full application slot with section descriptors. To save RAM on a memory-constrained application, set `D3_SMALL_PAGES := 1` before including `3dos.mk` or pass it to Make.

```sh
make -C 3ds/examples/keys D3_SMALL_PAGES=1
```

This rounds the protection boundary up to 4 KiB. Only a section containing both read-only and writable data needs small pages. The menu always uses 4 KiB alignment. The setting works in both normal and debug builds. A custom link can pass `--defsym=D3_SMALL_PAGES=1` before `-T3dos.ld`. Omit it for the default.

## Start a new C application

Create a directory next to `3ds/examples/keys` and use this Makefile. A project outside this tree can point `D3_SDK` to an absolute path. Set `D3_DEBUG := 0` to omit the USB debug client. The monitor and its IRQ handler live in the FIRM section.

```make
D3_SDK := ../../../build/sdk
D3_APP := dots
D3_SOURCES := main.c
D3_DEBUG := 1
include $(D3_SDK)/3dos.mk
```

Save this as `main.c`. Tap the lower screen to move the dot. Hold A to play a quiet square wave.

```c
#include <3dos.h>

int main(void) {
    int x = 160, y = 120;
    uint64_t previous = 0;
    d3_debug_log("Dots started\n");
    for (;;) {
        d3_input in = d3_process_events_and_scan_input();
        if (in.touch[0].down) {
            x = in.touch[0].fingers[0].x;
            y = in.touch[0].fingers[0].y;
        }
        uint64_t current = in.pad[0].buttons;
        if (current & ~previous & D3_BUTTON_A) d3_audio_tone(8, 440, 28, 28);
        if (previous & ~current & D3_BUTTON_A) d3_audio_stop(8);
        previous = current;

        d3_3ds_begin_frame(D3_RGB(18, 24, 40), D3_RGB(30, 43, 54));
        d3_text(D3_TOP, 24, 24, 2, D3_RGB(255, 255, 240), "Touch the lower screen");
        d3_fill_circle(D3_BOTTOM, x, y, 9, D3_RGB(86, 245, 185));
        d3_present();
    }
}
```

Run `make` to create the ELF, link map, flat binary and `build/dots.3dox`. The packer reads the ELF load addresses and collects the exact `.bss` range. Install the SD launcher and copy the result to `/3dos/dots.3dox`. The browser starts in `/3dos`. Press X to refresh. `3dos.firm` starts `/3dos/menu.3dox` automatically. To upload an image from a computer, choose **START → USB Debug** in the browser. If the menu is missing or invalid, the loader tries DSpico directly.

## Application icons

To embed an icon, place `dots.icon` next to the first source file of the `dots` application. The SDK Makefile looks for `$(D3_APP).icon` there. Set `D3_ICON` to use another path. The standalone packer checks for a file with the same stem next to its output, or accepts `--icon path.icon`.

Use an ASCII bitmap with 24 rows of 24 space-separated words. Each word is a four-digit hexadecimal ARGB1555 value. `....` is transparent black. `FC00`, `83E0` and `801F` are opaque red, green and blue. See [Pocket Keys](../examples/keys/hello.icon). Only the packed image goes on the console. The browser displays 24 × 24 pixels in the list and a 72 × 72 preview.

Every [3DOX v4 file](../BOOT.md#3dox-file) has a 64 KiB header. Keep the descriptor, the optional icon and the reserved padding out of executable addresses and payload length calculations. Use `d3_read_icon(path, &icon)` to read the ARGB1555 pixels without loading code. It returns 1 on success, 0 for an image without an icon or a negative launch error. Check the return value before using `icon.pixels[y][x]`.

## Application contract

- ARM11 core 0 runs the application and all SDK calls. The core check stays enabled in release builds. Applications can submit [compute jobs](#compute-jobs) to core 1.
- The C ABI is little-endian ARMv6K, ARM state, hard-float VFP. An application starts at `0x20100000`. A menu built with `D3_MENU := 1` starts at `0x20000000`. Both use the same 1,050 KiB display area at the top of common FCRAM. The descending stack starts at `0x27EF9800` for applications and `0x200C0000` for the menu. The linker reserves at least 64 KiB for each stack. Use the link map symbols `__d3_static_end` and `__d3_stack` to plan free space. Padding and free memory have unspecified contents.
- Place buffers you fully initialize yourself in [`.noinit`](../BOOT.md#bss-and-noinit). For example, `static unsigned char scratch[4096] __attribute__((section(".noinit")));`. The loader checks the reservation against the slot limit and skips both file I/O and zero-fill for it. The contents do not persist reliably across launches.
- C and Rust startup clear pending VFP exceptions and select [VFP11 RunFast](https://documentation-service.arm.com/static/5e8e227c88295d1e18d377ac#page=127) before SDK initialization. `FPSCR = 0x03000000` selects round-to-nearest, default NaNs and flush-to-zero. Account for this when porting software that relies on subnormals or NaN payloads. There is no software VFP exception handler.
- The SDK maps application code and constants read-only on both cores. The [writable data boundary](../BOOT.md#sdk-startup-and-cache-ownership) defaults to 1 MiB alignment. Its padding only consumes RAM. The reserved first MiB and [protected I/O](../BOOT.md#protected-io) use 4 KiB pages. Leave I2C2 (Domain 1) and I2C1 (Domain 2) to the runtime. Update `3dos.firm` and all images together.
- Check [DSP RAM and AXI WRAM](../docs/SDK_3DS_GUIDE.md#scratchpad-memory) with `d3_3ds_request_fast_mem(ptr, size)` or Rust `mmu::request_fast_mem(ptr, size)`. These read-only queries accept nonempty ranges in any order, including overlaps. The application manages allocation and synchronization. Check each range before accessing it.
- After the core 1 handshake the SDK can map the whole 1 MiB DSP and AXI section. Query each region separately. The SDK accepts DSP RAM only with the DSP held in reset, its clock off and all banks assigned in order to the CPUs. The boot tail remains reserved. QTM RAM stays unmapped. A single 4 KiB executable alias at `0xFFFF0000` selects the active program's vectors for standalone execution and the FIRM monitor's vectors for USB debugging.
- On a retail New 3DS the SDK requests 804 MHz and enables the PL310 L2 cache before enabling the MMU. It leaves the secondary cores parked or powered down. On older hardware it keeps the original clock. Check `d3_3ds_status()` for `D3_CPU_804MHZ` and `D3_L2_ENABLED` separately, alongside the video, audio and ADC flags. Buttons and video work even if the codec times out.
- Applications may use the additional CPU data bank at `D3_3DS_EXTENDED_FCRAM_BASE` (`mmu::EXTENDED_FCRAM_BASE` in Rust). Query `d3_3ds_extended_fcram_size()` or `mmu::extended_fcram_size()` on core 0. It returns 128 MiB after New 3DS startup succeeds and zero on other systems or in the menu. Both cores share the same write-back, execute-never mapping through profile changes. Initialize allocated memory before reading it. Keep hardware buffers in common FCRAM.
- Switch profiles between frames with DMA idle and all jobs joined. C `d3_3ds_set_cpu_mode(D3_CPU_MODE_OLD)` or Rust `set_cpu_mode(CpuMode::Old)` requests 268 MHz without L2. Use `D3_CPU_MODE_NEW` or `CpuMode::New` for 804 MHz with L2. Check the return value. Old hardware accepts only Old. The New profile requires a successful New 3DS clock setup at launch. Each application boots with its own defaults.
- Rust `time_us()` and C `d3_time_us()` return approximate microseconds in a wrapping u32. Use unsigned differences or `wrapping_sub`. Applications started at 804 MHz keep a half-microsecond counter across profile changes. Sample at least once every 35 minutes to avoid losing a wrap. Normal frame presentation already samples this clock.
- Rust `rtc::seconds()` or C `d3_3ds_rtc_seconds()` reads seconds since 2000-01-01 from the console clock. An invalid reading returns `None` or `UINT32_MAX`. This raw clock has no time zone or system date correction. Calibrate any offset in the application. Use the monotonic timer for elapsed time.
- Returning from main runs exit callbacks, flushes C output streams, closes files, stops sound and writes back the caches. A standalone image waits for POWER. The USB monitor restores the loader screen, displays `APP EXITED` and reports stop code 5. The log, memory and final RGB565 frame remain available until reset or replacement. A red screen indicates a CPU exception and magenta indicates a runtime panic.

### Cooperative threads on core 0

The foreground scheduler runs main and up to 15 children in round-robin
order. Only explicit calls to `d3_thread_yield()`, `d3_thread_sleep(ms)`
and a waiting `d3_thread_join(id)` transfer control. A zero sleep yields.
Keep input and display ownership in one thread and put yield points between
bounded units of work. No interrupt runs application code.

```c
static _Alignas(8) unsigned char ui_stack[16384];
static bool done;

static void ui(void *argument) {
    (void)argument;
    while (!done) {
        d3_input input = d3_process_events_and_scan_input();
        done = (input.pad[0].buttons & D3_BUTTON_START) != 0;
        d3_thread_sleep(8);
    }
}

int main(void) {
    d3_thread_id id = d3_thread_create(ui, NULL, ui_stack, sizeof ui_stack);
    if (!id)
        return 1;
    while (!done)
        d3_thread_yield();
    return d3_thread_join(id) ? 0 : 1;
}
```

Use `d3_thread_current()` for the calling ID. `d3_thread_ready(id)` polls
for completion without releasing the stack. Join once before reusing any
child storage. Main cannot be joined. Invalid IDs, multiple joiners and
cyclic joins fail. A child stack must be a separate writable range with
8-byte aligned base and size, at least `D3_THREAD_MIN_STACK` bytes. Budget
for the deepest call chain. There is no stack guard.

Each thread retains its own stack, callee-saved registers and FPSCR.
Threads share newlib state, including `errno`, and application TLS.
Finish SDK transactions and callbacks before switching. No thread may
wait for another while holding a resource the other thread needs. Sleep
uses the foreground clock, so a busy thread can delay a sleeping peer.
The Rust bindings are in [thread.rs](src/thread.rs).

### Compute jobs

Both models support one job on core 1. Call from core 0. A null callback, another outstanding job, an unsupported core ID or an older FIRM returns `false` without starting work.

```c
static void build_table(uintptr_t address, uintptr_t count) {
    uint32_t *out = (uint32_t *)address;
    for (uint32_t i = 0; i < count; ++i)
        out[i] = i * i;
}

static void prepare(uint32_t *table, size_t count) {
    bool started = d3_mp_start_excore(1, build_table, (uintptr_t)table, count);
    // Core 0 can prepare unrelated data here.
    if (!started || !d3_mp_join_excore(1))
        build_table((uintptr_t)table, count);
}
```

- Keep inputs alive and read-only. Give the job exclusive output until join. The SDK synchronizes CPU access to shared memory. Clean FCRAM before giving the results to hardware.
- Join once per successful start, even if the job has already finished. A missing job or an exception returns `false`. Rebuild the full output on failure. Rust exposes [`mp::start_excore` and `mp::join_excore`](src/mp.rs) with the same contract.
- Poll with `d3_mp_ready(1)` or Rust `mp::ready(1)` when core 0 has useful work to do instead of waiting. A completed job, including a fault, stays ready until join. A running job, missing job or unsupported ID returns false. Polling never releases storage or lets another job start.
- Use at most 16 KiB of stack. Return promptly. Keep interrupts enabled and avoid SDK calls, allocation, I/O and locks. An SDK call from a worker fails the job. Handoff can interrupt a job without cleanup.
- Exit, power-off, image switches and USB reset stop outstanding work before the image can be reused. USB pause freezes core 0. The monitor rejects memory writes until core 1 finishes.

#### Optional time slicing on core 1

Use `d3_mp_start_preemptive(1, tasks, count, quantum_us)` or Rust
[`mp::start_preemptive`](src/preempt.rs) for 2–8 independent compute tasks.
This uses the same job slot, readiness poll and single join as an ordinary
job. Each runnable task receives one turn per round. The first task starts
first and finished tasks drop out of rotation. The minimum slice is 100 µs.
Use a millisecond or more for long tasks to reduce switch overhead.

```c
static _Alignas(8) unsigned char stacks[2][8192];
static uint32_t tables[2][1024];

static bool prepare_both(void) {
    d3_mp_task tasks[] = {
        {build_table, (uintptr_t)tables[0], 1024, stacks[0], sizeof stacks[0]},
        {build_table, (uintptr_t)tables[1], 1024, stacks[1], sizeof stacks[1]},
    };
    return d3_mp_start_preemptive(1, tasks, 2, 1000) && d3_mp_join_excore(1);
}
```

The SDK reads the descriptors during submission. Each task needs a separate
writable FCRAM stack of at least 4096 bytes. Align its start and size to
8 bytes and leave 256 bytes for the interrupt frame. Keep stacks and data
reserved through join. Use bounded compute loops with no SDK calls, locking,
allocation, or interrupt masking. A fault or handoff cancels the whole batch
without cleanup. Discard all results if join fails.

The batch uses the private CPU1 timer and banked interrupt 29 on the
[ARM11 MPCore](https://support.arm.com/documentation/ddi0360/f/mpcore-distributed-interrupt-controller/interrupt-distributor).
It saves ARM or Thumb state and all 16 VFP registers. The switching code
links only when referenced. A single job still uses the original 16 KiB
worker stack. Clock profiles can change between jobs. The PMU counts the
whole core, so elapsed cycles include time spent in other tasks.

#### Cycle budgets

For a cycle budget, compute `(uint64_t)d3_3ds_cpu_hz() * budget_us / 1000000` on core 0 after selecting the clock. Pass the result to the job. The following ARM instructions are inline helpers, so a callback can time its own work without touching the runtime.

```c
static void work(uintptr_t data, uintptr_t budget) {
    d3_3ds_begin_worker_cycles();
    uint32_t start = d3_3ds_worker_cycles();
    while (d3_3ds_worker_cycles() - start < budget)
        if (!do_one_small_step(data))
            break;
}
```

The begin helper resets the calling core's PMU cycle counter, including in a core 0 fallback. Use unsigned differences within one job and leave room for the final step. In Rust use `cpu_hz()`, `mp::begin_worker_cycles()`, `mp::worker_cycles()` and `wrapping_sub`. The normal clock and all exported services still require core 0.

### Power and exit callbacks

Call `d3_process_events_and_scan_input()` in C or `three_dos::process_events_and_scan_input()` in Rust at the start of each game tick. The SDK processes foreground events on core 0 before sampling input. A short POWER press starts [shutdown](../BOOT.md#power-button) here and the call never returns. The runtime also checks POWER when `main` returns.

Console loops can use `d3_debug_readline()` or `three_dos::debug_readline()` alone. They process the same events without advancing input, even when USB is inactive. Presentation and clock reads never dispatch callbacks. During long tasks, process events between units of work, after synchronous SD operations finish.

Register an `extern "C" fn()` with Rust `three_dos::at_exit` (true on success), or a `void (*)(void)` with C `d3_atexit` or `atexit` (zero on success). The 32 slots run in reverse registration order on normal return and cooperative shutdown. Keep callbacks short. They can write files before the runtime flushes stdio and detaches SD. They cannot register more callbacks or launch another image.

Returning from `main` runs the callbacks, flushes and closes files, stops audio and restores 2D. A browser launch reloads `/3dos/menu.3dox` from SD and restores the selection. A direct USB debug launch returns to the monitor. An explicit `d3_exec` or `d3_return_to_menu`, USB reset or reload, fault or forced power-off bypasses the callbacks.

### Subsystem associations

Install `/3dos/subsystems/<name>.3dox` with a sibling `<name>.toml`. See the [example](../docs/SUBSYSTEMS.md#add-a-subsystem). The menu reads manifests on the first SD scan and on X refresh. The built-in wemu binding reserves `wemu`, prefers `games/windows` and handles `exe`. A `wemu.toml` file has no effect.

The menu accepts up to 31 third-party bindings. Its TOML subset supports two required, case-sensitive keys in either order, spaces, tabs, comments, single- or double-quoted strings and a multiline array with an optional trailing comma. Configurations are limited to 2 KiB. Use UTF-8 without escape sequences.

- `path` is a nonempty folder relative to `/3dos`. Omit leading and trailing slashes. Use the SDK's normal path limits.
- `extensions` lists 1–16 suffixes without a dot. Each contains 1–15 ASCII letters, digits, underscores or hyphens. `3dox` and `toml` are reserved.
- A malformed file or a missing, hidden or system binary is skipped. The browser reports skipped configurations and logs the filenames in a debug session.

Extension and folder matching ignore ASCII case. The longest matching folder prefix ending at a directory boundary ranks first. Ties use the subsystem name. Users choose whenever several subsystem names match, even in a preferred folder. The browser uses the preferred subsystem's icon. A visible same-named 3DOX next to the selected file overrides that subsystem for the current directory only. Trust the local binary before opening a game.

The child receives its image path in `argv[0]` and the selected file's full path in `argv[1]`, including spaces. The SDK saves the first extra argument if it is an absolute SD path, otherwise the image path. The browser selects that file when the child returns.

### Guest memory

Rust emulators may use [mmu::PageTable](src/mmu.rs) on core 0. Each static, 1 KiB-aligned table owns one virtual MiB. Unsafe `map` and `unmap` install and remove 4 KiB execute-never data pages. The application owns the backing FCRAM, initialization, lifetime and reuse. Keep backing pages out of the native heap, stack, linked image and LCD ranges. Access a loaned page only through its guest address. The SDK publishes the table and invalidates the affected TLB entry. No second-level tables for guest memory are allocated by default.

## Console SD files

Rust and C share 16 independent streams on the console SD. A file can have multiple readers or one writer. Opening a file for update, removing it or renaming it while another handle is active can return `Busy`. The loader uses a separate slot. The first open mounts FatFs and the last close normally detaches it and gates the clock. Rust `fs::with_mount(|| { ... })` keeps the card mounted across a batch of operations, including several opens and closes.

Paths start at the root with an optional leading slash. Use UTF-8 and forward slashes. A complete path can contain up to 255 UTF-8 bytes excluding the NUL. Each name, including its extension, can use 1–32 VFAT UTF-16 units. Most CJK characters use one unit and supplementary characters use two. The SDK preserves spelling and folds only ASCII case. Use `d3_3ds_valid_path` to check a path without I/O. Invalid UTF-8, control characters, empty components, `.`, `..`, trailing spaces or periods and reserved FAT characters are rejected. Files are limited to 4 GiB minus one byte. Use FAT32 on a 3DS. The SDK has no current directory, exFAT, real-time file timestamps or automatic hot-swap.

All I/O blocks core 0. The controller transfers up to 32 sectors (16 KiB) per command. Ordinary file writes synchronize file data and metadata with FatFs and wait for the card to report ready. Batch small writes and check the result before telling a player that a save completed. For frequent saves with a known size limit, use [preallocated saves](#preallocated-saves).

```rust
use three_dos::{debug_log, fs::{Error, File, SeekFrom}};

fn load_header() -> Result<[u8; 16], Error> {
    let mut file = File::open("/3dos/assets.bin")?;
    let mut data = [0; 16];
    file.seek(SeekFrom::Start(32))?;
    file.read_exact(&mut data)?;
    debug_log(format_args!("Read to offset {}\n", file.position()?));
    file.close()?;
    Ok(data)
}
```

`read` returns a byte count. Zero on a nonempty destination means EOF. `read_exact` reports `Error::UnexpectedEof` for a short file. `seek` accepts `Start`, `Current` and `End`. A position past EOF is valid within the u32 range. Dropping a file closes it. Call `close` explicitly to check teardown errors. Rust game code can use `debug_log(format_args!(...))` and `debug_readline(&mut [u8; 65])` without allocating.

```rust
use three_dos::fs::{self, Error, File};

fn save_new(data: &[u8]) -> Result<(), Error> {
    fs::with_mount(|| {
        let mut file = File::create_new("/save.tmp")?;
        file.write_all(data)?;
        file.close()?;
        fs::rename("/save.tmp", "/save.dat")
    })
}
```

`create_new` and `rename` refuse existing destinations. `create` truncates, `open_rw` updates an existing file and `append` creates a missing file and writes at EOF. Seeking past EOF leaves the size unchanged until a write fills the gap with zeros. `set_len` preserves the cursor, truncates or extends with zeros and reports a short extension as `NoSpace`. A full card may cause a short `write`. Use `write_all` to report `NoSpace` if the whole buffer cannot be saved. `sync_all` also commits creation or truncation of an empty file.

Use `fs::create_dir`, `fs::remove` (file or empty directory) and `fs::metadata`. Call `fs::read_dir("/", &mut entries)` with a buffer such as `[fs::DirEntry::EMPTY; 64]`. It returns the total number of entries, which can exceed capacity. Use `name()`, `is_dir()`, `is_read_only()` and `size` on the returned entries. A name over the component limit may appear as its short alias. The [transfer example](examples/transfer.rs) uses these APIs without a heap.

### Preallocated saves

Give each game a stable folder name and each save a filename. Supply exactly
two relative components. The SDK adds `/3dos_save/`, so the following example
uses `/3dos_save/garden/slot1.sav`. The game owns the payload format and version.

```c
#include <3dos.h>

static const d3_save slot = {"garden/slot1.sav", 8u * 1024 * 1024};

int32_t load_progress(void *buffer, uint32_t capacity) {
    int32_t n = d3_save_read(slot, buffer, capacity);
    if (n == D3_EXEC_NOT_FOUND)
        return d3_save_prepare(slot);
    return n;
}

int32_t save_progress(const void *bytes, uint32_t used) {
    return d3_save_write(slot, bytes, used);
}
```

Rust uses `fs::Save { path: "garden/slot1.sav", max_bytes: 8 * 1024 * 1024 }`
with `prepare()`, `read(&mut buffer)` and `write(&bytes[..used])`.

- **Prepare once.** The SDK creates missing directories and zeroes the
  reserved file on FAT16 or FAT32. An existing file must match the declared
  maximum, even when another limit would round to the same sector count.
  Prepare and write return zero on success in C.
- **Read** returns the latest valid length, or zero for a prepared empty
  save. Check the game's version and contents before using them. Discard the
  buffer on error. A failed checksum allows a fallback to the previous copy.
  An SD read error stops the operation.
- **Write** takes 1 to `max_bytes` bytes. It only updates a prepared file.
  Keep the input stable until the call returns. Retry a failed update only
  after checking the card and reading back the current progress.

Call between frames on core 0, outside a framebuffer borrow. Before the first
write to the card, the SDK displays **Creating save file** or **Updating save
file** with **Please do not power off.** on the lower LCD. The upper picture
stays visible, including both eyes in stereo. The SDK uses a separate 150 KiB
lower page and restores the previous display on return. A failed initial
display latch cancels the write. The call is synchronous, so allow time for
allocation and SD I/O. No application callbacks run during a save.

Applications that save in 400 × 240 mono can call `d3_3ds_save_prepare_2d`
and `d3_3ds_save_write_2d` or Rust `prepare_2d()` and `write_2d()`. These
display the same notice in the inactive right-eye area of the back page,
leaving both visible screen pairs intact. Using only these two writers
saves 150 KiB of BSS. Other top modes return `D3_EXEC_BUSY` when a notice
is needed. Read the same files with the regular read function.

| C result | Meaning |
| --- | --- |
| `D3_EXEC_NOT_FOUND` | No prepared file at this path. Only prepare can create it. |
| `D3_EXEC_PATH` or `D3_EXEC_ARGS` | Invalid name, maximum, payload length or destination capacity. |
| `D3_SAVE_INVALID` | Wrong file size, incompatible format or no valid slot. Keep the file for inspection. |
| `D3_SAVE_NO_SPACE` | The card could not reserve both slots. |
| `D3_EXEC_BUSY` or `D3_EXEC_IO` | Display, ownership, write protection, chain or card error. |

#### File layout and write order

The file occupies `2 * (512 + round_up(max_bytes, 512))` bytes. An 8 MiB
payload reserves 16,778,240 bytes before filesystem cluster rounding.
Each slot starts with one 512-byte sector. Bytes 0–3 contain `D3AB`. Five
little-endian 32-bit fields follow in order — format version 1, maximum
payload size, generation, used length and payload CRC-32. Bytes 24–507 are
zero. The final four bytes hold the CRC-32 of bytes 0–507. Both checksums
use the SDK's `crc32` with initial value zero.

The initial empty record is in B. Writes alternate A and B, starting with
generation 1. The SDK reads both headers, follows the current FAT chain and
writes only the new payload's sectors, padding the last with zeros. Once the
card reports ready, it commits the slot's header in a separate write. The
other slot remains intact. Unused sectors can contain older data.

Loads check the payload CRC. Consecutive saves can reuse the last confirmed
generation when its path, limit, length and checksum still match. Opening
a file for writing or changing a directory entry clears this cached result.
A cold write verifies the current payload first. Physical sector addresses
are never kept across calls. Updates leave both FAT copies, FSInfo and directory
entries untouched, including timestamps and the archive bit.

Only the initial allocation changes filesystem metadata. A power cut during
creation can leave an incomplete file. Preserve it for inspection if prepare
fails. This scheme assumes a healthy filesystem and cannot repair a damaged
card. Use a new path when migrating from a raw file or changing the maximum.

### C directory access

`d3_read_dir(path, entries, capacity)` returns the total entry count, including folders. Pass `NULL, 0` to count. Use at most `capacity` records and discard them on a negative result. `d3_metadata(path, &entry)` reads one entry and returns zero on success. Both calls use `d3_dir_entry` with a 32-bit byte size, FAT attribute bits and a NUL-terminated UTF-8 name of up to 96 bytes. Recompile callers with the matching headers and library. The directory entry grew from 40 to 104 bytes and `d3_app` grew from 39 to 103 bytes. Update `transfer.py` and `transfer.3dox` together. These functions return `D3_EXEC_*` errors.

### ResourceFS

A 3DOX can carry files behind the program. Only the program itself goes into RAM. List the files in the Makefile:

```make
D3_RESOURCES := world.z=build/world.z music.bin=assets/music.bin
```

`d3_resfs_load("world.z", buffer, sizeof(buffer))` reads a whole file and checks its CRC. `d3_resfs_read` reads a part of it, and `d3_resfs_size` returns its length. Keep a large buffer aligned to 4 bytes, and wrap several calls in `d3_with_mount` to mount the card only once. The SDK finds the file through `argv[0]`. A USB upload has no path, so call `d3_resfs_source("/3dos/app.3dox")` first to read from the copy on the card.

`d3ox.py bundle app.3dox out.3dox town.3dox=other.3dox` adds files to a finished image, also other programs. Start one with `d3_exec("/3dos/out.3dox/town.3dox", 0, NULL)` through the menu. The [file layout](../BOOT.md#resourcefs) is in BOOT.md.

`d3_3ds_on_launch_progress(show)` reports every 256 KiB while an application loads. The browser draws its progress bar with it.

`d3_with_mount(callback, context)` keeps one mount across a synchronous batch of calls. The callback receives the context pointer and returns an `int32_t`. Close files before returning. A mount or teardown failure returns a negative error. The [browser](../examples/menu/main.c) groups a directory scan, same-name 3DOX checks and the current page of icons in one batch. It retains no open directory while waiting for input.

### C stdio

Include `<stdio.h>` and build with `3dos.mk`. The linker pulls in devkitARM's prebuilt newlib as needed. The SDK supplies [reentrant hooks](src/newlib.c) using the same file table as Rust. This requires no custom newlib build, libctru or Nintendo user-mode services.

```c
#include <stdio.h>

int main(void) {
    unsigned char header[16];
    FILE *fp = fopen("/3dos/assets.bin", "rb");
    if (!fp) return 1;
    size_t n = fread(header, 1, sizeof header, fp);
    printf("Read %u bytes at offset %ld\n", (unsigned)n, ftell(fp));
    int failed = ferror(fp) || n != sizeof header;
    return fclose(fp) || failed;
}
```

The [stdio test](../tests/stdio.c) exercises `r`, `w`, `a`, update modes with `+`, binary mode and exclusive creation with `wx`. The adapter also supports `mkdir`, `rename`, `remove`, `unlink`, `rmdir` and `fsync`. The destination of a rename must be free.

Use `ftruncate(fd, length)` from `<unistd.h>` to resize an open writable file.
It preserves the descriptor offset even beyond the new end and zero-fills
extensions. Negative lengths fail with `EINVAL` and lengths above the FAT
limit of 4,294,967,295 bytes fail with `EFBIG`. A full card can cause a
partial extension and `ENOSPC`. Check the resulting size with `fstat`.
Flush buffered output before resizing a stream through `fileno`.

```c
int save_new(const void *data, size_t size) {
    FILE *fp = fopen("/save.dat", "wbx");
    if (!fp) return -1;
    int failed = fwrite(data, 1, size, fp) != size || fflush(fp) != 0;
    if (fclose(fp) != 0) failed = 1;
    return failed ? -1 : 0;
}
```

Newlib buffers `fwrite`. Check `fflush` before using `fsync` on a descriptor. Normal exit and `d3_exec` flush stdio before closing descriptors. An IRQ-driven USB reset cannot safely enter newlib, so **unflushed C buffers can be lost on reset or reload**. A crash can also bypass file cleanup. Save explicitly before [USB file transfers](../docs/USB_DEBUG.md#transfer-files-to-the-console-sd).

stdout and stderr go to the USB log in a debug session. Use `fflush(stdout)` for partial lines. stdin returns EOF. Use `d3_debug_readline` for commands. Newlib allocates only from a fixed 320 KiB pool in the linked image's FCRAM. There is no global Rust allocator or general POSIX process or threading environment.

## Switching applications

Build the launcher as a menu using [the example Makefile](../examples/menu/Makefile) and install it at `/3dos/menu.3dox`. The loader is part of that image. Make these calls from normal foreground code on core 0. The menu can start an application. An application can explicitly return to a particular menu screen.

```c
#include <3dos.h>

int start_monitor(void) {
    const char *args[] = {"inputs", "example with spaces"};
    return d3_exec("/3dos/hello.3dox", 2, args);
}

int return_to_input_settings(void) {
    const char *screen = "inputs";
    return d3_return_to_menu(1, &screen);
}
```

The first call opens the Hello 3DOS input monitor with `argc == 3`. Its `argv` contains the absolute path, `inputs`, `example with spaces` and a null pointer. The SDK copies the strings before starting I/O. Supply up to 31 extra NUL-terminated strings. Allow 3932 bytes total for the path and all strings, including their terminators. Use an absolute UTF-8 path within the [SD path limits](#console-sd-files). Use forward slashes and a case-insensitive `.3dox` suffix. Relative components, empty components, reserved FAT characters, trailing spaces and trailing periods are rejected.

The SDK keeps the original argument block read-only and passes a writable copy of `argv` and its strings to `main`. Direct SD and USB launches start with `argc == 0` and `argv[0] == NULL` and have no parent browser. A successful switch never returns. The replacement reports `D3_BOOT_SD` even if it inherits a live debug session.

`d3_list_apps(out, capacity)` scans only `/3dos`. Each `d3_app` contains a 103-byte UTF-8 `path` ready for `d3_exec`. The result counts all visible matching files except the menu in directory order, with at most `capacity` records written. Pass a null pointer and zero capacity to count. The scan checks names only. The loader verifies the executable on launch. The USB console's `list` command uses this flat scan. The interactive browser uses `d3_read_dir` to descend into folders.

`d3_read_file(path, out, capacity)` reads and closes one complete file without a heap or stdio. It returns the byte count without a terminator, or a negative launch error. An undersized buffer returns `D3_EXEC_ARGS` before reading data. Discard output after any error.

`d3_replace_file(path, data, size)` and Rust `fs::replace_file` sync and close a new file before replacing the previous one. The C call returns zero or a negative launch error. Reserve `.tmp` and `.bak` exclusively for that file and leave room for both suffixes within the component and path limits. FAT uses two renames to replace a file.

### Recovering a replacement

1. Call `d3_recover_file(path)` or Rust `fs::recover_file` when loading. An existing primary wins (0 or `Ok(false)`). If it is missing, the SDK renames the backup back to the primary (1 or `Ok(true)`). A temporary file may be incomplete and stays untouched. If neither committed name exists the result is `D3_EXEC_NOT_FOUND` or `Err(Error::NotFound)`.
2. Read the primary and check its format, length and checksum. On any error preserve the remaining files. For an interrupted first save, inspect a lone temporary file separately before deciding whether to keep it.
3. Only after successful validation, `d3_finish_file_recovery(path)` or Rust `fs::finish_file_recovery` removes any leftover temporary and backup files. It requires an existing primary and refuses directories. On failure check the card and retry. Both C calls return negative `D3_EXEC_*` errors on failure.

Scans and launches reuse an existing mount. A scan or failed image verification preserves open streams and their positions. A verified launch closes all streams, detaches FatFs and gates the SD clock before jumping. A teardown failure cancels the jump and can invalidate the old handles. Discard partial directory output after an error. USB pause, reset and command input are blocked only during an active SD operation. A normal USB reset also releases idle streams through the SDK.

The SD launch rules permit menu to application and application to menu. `d3_return_to_menu(argc, argv)` is shorthand for `d3_exec("/3dos/menu.3dox", argc, argv)`. The return path reads a fresh copy from SD, so a game launched over USB can also load the installed menu. Both paths can pass arguments. Switching from one game to another goes through the menu. Host `reload` remains independent of these SD rules.

### Launch an application and return to a launcher

Pass exactly two extra absolute 3DOX paths to the supplied menu. The first
selects the application to run. The second selects the program to start
when that application returns from `main`.

```c
const char *paths[] = {"/3dos/hello.3dox", "/3dos/My Launcher.3dox"};
int error = d3_return_to_menu(2, paths);
```

The menu receives these paths in `argv[1]` and `argv[2]`. Each program
receives only its own path in `argv[0]` and starts from its entry point.
The menu reloads between programs without displaying the browser.
After the second program exits, the browser selects it as usual.
Use `/3dos/menu.3dox` as the second path to return to the browser directly.

This is a one-time request held in the menu's RAM. Keep the same menu
installed until the application returns. An explicit return with a different
focus cancels the request. The menu checks that the return file exists
before starting the first program and verifies each image when loading it.
If a launch fails, the browser displays the error. A single extra path
still selects a file in the browser.

### Launch errors

The SDK verifies the destination before reading the body directly into the other slot. This needs no temporary image buffer or runtime relocation. A failed read or CRC check may leave partial data in the other slot. The caller's code, stack, static storage and argument block remain usable. Keep all custom memory pools in the current image's range. The [memory map](../BOOT.md#fcram-layout) gives the reserved addresses. The CPU runs privileged code, so these ownership boundaries rely on applications respecting them.

| Error | Meaning |
| --- | --- |
| `D3_EXEC_PATH` / `D3_EXEC_ARGS` | Invalid path, argument list, text size or output buffer |
| `D3_EXEC_SD` / `D3_EXEC_IO` | Card initialization, volume access or read failed |
| `D3_EXEC_TARGET` | The path or image would select the wrong slot. A menu can launch games and a game can return to the installed menu. |
| `D3_EXEC_NOT_FOUND` / `D3_EXEC_BAD_IMAGE` | Missing path or invalid 3DOX header, length, BSS or CRC |
| `D3_EXEC_CLOSE` / `D3_EXEC_UNMOUNT` | File or directory close failed, or the volume could not be detached |
| `D3_EXEC_BUSY` | A transaction is active, the USB control transfer is incomplete or TMIO failed to become idle |
| `D3_EXEC_DEBUG_REQUIRED` | The current debug session requires a target built with `D3_DEBUG=1` |

## Drawing

The origin is at the upper left. Positive Y points down. Colors are RGB565 with red in bits 15–11. `D3_RGB` converts 8-bit components. The lower screen stays at 320 × 240. Select the upper mode with Rust `video::set_top_mode` or C `d3_3ds_set_top_mode`.

| Rust `TopMode` | C mode | `D3_TOP` | `D3_TOP_RIGHT` |
| --- | --- | --- | --- |
| `Mono` | `D3_TOP_2D` | 400 × 240, default | Unavailable |
| `Wide` | `D3_TOP_WIDE` | 800 × 240 | Unavailable |
| `Stereo` | `D3_TOP_3D` | 400 × 240 left eye | 400 × 240 right eye |

Changing modes clears both top pages. A 2DS, New 2DS XL or failed model probe keeps the default mode and returns false for wide or stereo. The application generates the two views and their disparity. The SDK controls the LCD barrier. Query `d3_3ds_top_mode()` and `d3_screen_width(screen)` for the active layout.

Use `d3_3ds_is_800_240_supported()` or Rust `video::is_800_240_supported()` to check the panel without switching modes. The result follows the physical model even at a different CPU clock.

`d3_3ds_get_3d_slider()` and Rust `video::get_3d_slider()` return depth in percent, with zero on both 2DS models. On an MCU error they return -1 and `None`, respectively. Keep the previous depth on a failed read. The SDK reads [MCU register 0x08](https://www.3dbrew.org/wiki/I2C_Registers) on demand. Raw values at or below 32 turn depth off. Values at or above 48 turn it on. Between those limits the previous on/off state persists, initially off. The nominal scale saturates at 232 and uses no [per-unit calibration](https://www.3dbrew.org/wiki/Hardware_calibration#MCU). The caller chooses when to switch modes.

Old 3DS and 3DS XL use LCD PWM. New 3DS and New 3DS XL also use the I2C1 expander. Each entry into stereo starts at the fixed viewing position. While stereo is active, pass a position from 0 through 11 in QTM order to `d3_3ds_set_barrier_position` or Rust `video::set_barrier_position`. Restore the default with `D3_BARRIER_FIXED` or `video::BARRIER_FIXED`. Unsupported hardware, inactive stereo and invalid positions return false. The next complete polarity pair uses the most recent request. There is no head tracking.

Open the [interactive barrier diagram](../docs/new3ds-barrier.html) locally to compare positions 5 and 6 with **Fixed**. The fixed slit covers their five shared transparent segments. Switch between phases A and B to see how the drive bits change while the slit stays in place. **Follow** illustrates automatic tracking in the browser.

In [3D Orbit](../examples/keys/main.c), press START or X in stereo and cover one eye at a time. Press the same button again to return to the planet. Adjust the lower slider until L is brightest for the left eye and R for the right eye. Tap **Fixed** to restore the narrower default slit. The upper slider sets the horizontal difference between the two rendered views near the front of the ring, initially 20 pixels. It does not move the physical barrier. Orbit preserves the current brightness, including the dim USB setting.

On New 3DS, keep core 0 IRQs enabled during stereo. The driver alternates electrical polarity every 10 ms. It requires a successful expander probe and a timer IRQ before accepting stereo. Check the mode again after presenting if the panel stops responding. A failed update disables the barrier and the next presentation falls back to mono. Select `D3_TOP_2D` before taking over the GIC or private timers. A [debugger pause](../docs/USB_DEBUG.md#check-the-new-3ds-barrier) disables the drive until IRQ delivery resumes. Application exit, handoff, faults and shutdown return the LCD to 2D.

1. `d3_3ds_begin_frame` clears the active back buffers on the CPU, including both eyes in stereo. Skip this call to retain the contents of the back page from two presentations ago.
2. Draw with `d3_clear`, `d3_pixel`, `d3_line`, `d3_rect`, `d3_fill_rect`, `d3_fill_circle`, `d3_blit` and `d3_text`. Shapes clip to the display. Lines include both endpoints. Rectangles take a width and height. The font has 6 × 8 cells, scales 1 through 32 and a transparent background. Use newline for the next line.
3. `d3_present` writes the visible back page through L1 and any active L2, queues both display controllers and polls their scan counters. The LCD reads FCRAM directly. It returns false if it used the bounded timing fallback. The next draw targets the old front page.

`d3_blit` accepts tightly packed row-major RGB565 pixels in FCRAM. Pass `D3_OPAQUE` or the exact RGB565 color to skip. An opaque full-screen blit at (0, 0) uses 2 × 8 pixel blocks with paired 32-bit loads and stores on word-aligned images. Rust code can call `video::copy_rgb565(f.top, &rows)` inside `video::with_framebuffers`. Both paths accept halfword-aligned sources and handle rotation. The source must be disjoint from the destination screen. The CPU reads its own cached source directly.

`d3_framebuffer` exposes a back page or returns NULL for an unavailable screen. Use index `x * 240 + 239 - y`. The raw pointer has no clipping and must be reacquired after every present or mode change. Rust `video::with_framebuffers` lends disjoint `top`, optional `right` and `bottom` slices for one callback. Call `video::present()` after the callback returns. Both interfaces permit drawing a complete frame without a preliminary clear or buffer copy.

The back page is cached FCRAM. Read and blend pixels in place. Presentation handles the cache clean for both screens, including stores through raw pointers. See the [3DS rendering guide](../docs/SDK_3DS_GUIDE.md#draw-in-cached-fcram).

When other hardware reads a CPU-written FCRAM buffer directly, Rust `clean_data_cache(&slice)` or C `d3_3ds_clean_data_cache(ptr, bytes)` writes back L1 and any enabled L2 and waits for completion. The calls leave cache lines valid. They do not implement invalidation after a DMA write.

For a minimum of two refreshes between CPU or GPU presentations, call `d3_3ds_set_swap_interval(2)` or Rust `video::set_swap_interval(2)`. Interval 1 is the default. Other values, a borrowed framebuffer or a pending swap return false. The first presentation after an interval change, mode switch or blocking timeout targets the next refresh. Subsequent calls count rendering time toward the interval. Blocking presents wait on the foreground clock before the existing LCD wrap check.

### PICA submission

The [C header](include/3dos.h) and Rust [`gpu` module](src/gpu.rs) expose the same operations on core 0. The caller owns the register stream and VRAM layout. Check every result. See the [GPU notes](../../docs/3DS_GPU_NOTES.md) for tested buffer layouts and timings.

1. Call `d3_3ds_gpu_init()` once before drawing. It resets geometry and raster state. Reissue all state after another init.
   Init also zeroes the vertex and geometry constants, clears their booleans and turns all samplers off. PICA keeps these over its reset, over other apps and over USB reloads, and after power-on they hold anything. A draw that reads a constant nobody has set can stop PICA for good, but only on a cold console: one good frame leaves harmless values behind. So set every constant that a shader reads and bind a texture to every enabled unit before the first draw. Test a cold start from SD, too.
2. Use `d3_3ds_gpu_fill` for 32-bit patterns in aligned VRAM. Channels 0 and 1 can clear separate color and depth targets in parallel.
3. Use `d3_3ds_gpu_wait(mask, timeout_us)` for all prior writers before reading or reusing memory. Combine engine bits with OR. Zero polls once. An unsubmitted engine, timeout or invalid mask returns false.
4. Call `d3_3ds_gpu_submit` with a native, 8-byte-aligned list ending in FINALIZE. Size in bytes must be a multiple of 16. The SDK cleans the list. Publish referenced FCRAM data separately. Keep inputs unchanged through `D3_GPU_DRAW`.
5. Call `d3_3ds_gpu_transfer` for disjoint VRAM pages. A native tiled RGB565 eye to linear RGB565 uses `(400u << 16) | 240u` for both dimensions and flags `0x2200`. Wait for `D3_GPU_TRANSFER`.
6. For a raw copy, use `d3_3ds_gpu_texture_copy` on the same transfer engine. The byte count excludes padding. Each dimension is zero for contiguous data or `(gap << 16) | width` in 16-byte units. For example, to pad a tiled 240-wide RGB565 image to 256 pixels, copy with input zero and output `(16u << 16) | 240u`. One row of eight-pixel tiles occupies 240 blocks.
7. Pass linear RGB565 pages to `d3_3ds_gpu_present(top, right, bottom)`. Use NULL for right outside stereo. NULL bottom selects the CPU back page. Keep displayed pages intact until another successful swap. A CPU `d3_present()` switches back to FCRAM.

To overlap emulation or other computation with LCD scanout, use
`d3_3ds_present_async(top, right, bottom)` with the same VRAM arguments,
or three NULLs for the CPU pages. A successful call queues one swap.
Keep the outgoing and incoming pages intact until `d3_3ds_present_ready()`
reports both LCDs have latched the request. The incoming pages then remain
on display. While pending, framebuffer access returns NULL, drawing is
unavailable, and new presents and mode changes fail. Poll before borrowing
Rust framebuffers as well. Use a timeout when waiting on hardware.

At interval 2, an early async request returns false without touching the
pages. Check `d3_3ds_present_due()` or Rust `video::present_due()` before
submitting. `ready` tells you when the old front page is free to draw on.
`due` also checks the time since the last observed latch. Poll promptly
after submission, since observing the latch late can delay the next swap.
These checks let the main loop service audio during either wait.

### Optional UTF-8 text

Use `d3_text_utf8` for mixed Latin and CJK labels. [3DOS Mono 12](../../vendor/fusion-pixel/README.md) covers the 37,939 encoded characters of Fusion Pixel's 12 px monospaced Traditional Chinese variant, including simplified and traditional Chinese, kana and all 11,172 modern Hangul syllables. Characters outside the font draw a box. File access works even when the font lacks a character.

```c
const char *label = "简体中文 / 繁體中文 / 日本語 / 한국어";
uint32_t width, height;
if (d3_measure_text_utf8(label, 1, &width, &height)) {
    int x = (400 - (int)width) / 2;
    d3_text_utf8(D3_TOP, x, 20, 1, 0xffff, label);
}
```

Coordinates refer to the top left of a cell. Half-width cells are 6 × 12 and full-width cells are 12 × 12. The renderer clips, leaves the background untouched and accepts integer scales 1–32. LF starts a new line and CR returns to the left edge. Measurement gives the widest line and total line height, counting a trailing newline. Empty text measures 0 × 0. Invalid UTF-8 fails before any pixels or dimensions change.

- `d3_utf8_decode(p, &code)` reads one scalar. Advance `p` by the positive return value. Zero means end of string and -1 means invalid input. `d3_utf8_encode(code, buf)` needs five bytes including the terminator and returns the encoded length or -1. Neither call links a font.
- `d3_text_codepoint(screen, x, y, scale, color, code)` draws a single scalar. Use `d3_font_glyph(code, &glyph)` to check coverage and obtain a `d3_glyph12` for your own surface. Bit 11 is the left edge of each row. The six zero-advance combining marks overlay the previous cell in UTF-8 strings. Use precomposed Hangul. There is no general text shaping or normalization.
- In Rust use `pixel_font::draw`, `measure`, `draw_codepoint`, `glyph` and `draw_glyph` with `&str` or `char` as appropriate. Iterate scalars with `str::chars()`.

The embedded UTF-8 renderer, measurement and glyph lookup link a 796,719-byte table once. They require no heap, SD reads or setup. The ASCII renderer `d3_text` stays independent. Include the font notices in `COPYING.txt` with programs that use the font.

For fast resident lookup, run `make sdk-indexed` from a source checkout
and set `D3_INDEXED_FONT := 1` before including `3dos.mk`. Rust applications
can use the `indexed-font` feature. The optional libraries index Mono 12 by
Unicode page and 16-character group. Each six-byte entry identifies three
shared horizontal or vertical strips. Width lookup reads the entry alone.
Drawing joins the three strips into the original twelve rows. The tables
occupy 436,946 bytes and require no startup conversion, heap or SD reads.
The C ABI and the SD file stay the same. Use the ordinary SDK if the
indexed libraries are unavailable.

For a small image, use `d3_3ds_load_glyphs(codes, glyphs, count)` with sorted Unicode scalars and a separate output array. It links an 835-glyph subset and reads missing blocks from the matching `/3dos/fonts/mono12.bin` in up to 16 KiB at a time. Draw the results with `d3_draw_glyph(screen, x, y, scale, color, &glyph)`. The [browser](../examples/menu/labels.c) retains up to 512 decoded glyphs across pages, reads new ones in the same mount as the icons and redraws without SD access. If the font file is missing or has the wrong length, the resident subset still works. Replace the file and press X to refresh.

### Measuring CPU rendering

Run `make build/fbbench.3dox`, upload with `python3 3ds/tools/d3ox.py reload build/fbbench.3dox` and read `python3 3ds/tools/d3ox.py logs` after the test stops. The [benchmark](../tests/fbbench.c) alternates FCRAM back pages, discards two warmups and reports separate medians of eleven measurements in microseconds. It times an explicit upper-screen clean after each write pass to isolate its cost. Pixel validation, automatic two-screen presentation and the scanout wait run outside the timed interval. Games only need the automatic clean in `d3_present`.

- `blend16` and `block16` blend directly in the back page. The latter processes 16 adjacent RGB565 pixels per iteration.
- `blit16` rotates a prepared row-major image. `stage16` and `stageBlock16` include blending the source before rotation.

### Backlight

On SD boot the browser restores `brightness` from `/3dos/settings.toml`, defaulting to 50. Press START, drag the slider or use Left and Right, then close settings with B, START or Back. The browser saves only a changed level, preserving comments and other settings. Use a top-level decimal integer from 0 to 100. Keep the file within 4 KiB and use single-line values.

```toml
brightness = 50
```

SD applications inherit the browser level. Set both enabled panels for the current session with Rust `set_brightness(percent)` or C `d3_set_brightness(percent)`. Zero keeps the screens lit. Values above 100 fail without changing either display. Read the requested level with `brightness()` or `d3_brightness()`. The result is zero when both panels are off or the USB monitor has dimmed them.

Levels 0–100 interpolate [CIE lightness](https://cie.co.at/eilvterm/17-23-076) between nominal targets of 20 and 172 cd/m². Actual luminance varies by panel. The SDK uses [built-in curves](NOTICE.md) for the upper screen in 2D and stereo and for the lower screen. At level 50 and a period of 575 ticks, the three on-times are 55, 136 and 119 ticks respectively. Duty is capped at 70%. The backlight driver preserves the PWM frequency and uses no external calibration.

USB debugging dims both screens to at most 13 ticks per 575 on configuration, reset and each debug launch, including launches from the browser. Automatic dimming leaves the saved level intact. Entering stereo keeps the dim setting.

## Controls and sound

Share the [input snapshot](../../docs/SDK_GENERAL_GUIDE.md#read-current-input) across the tick. `pad[0].buttons` reports the 12 physical keys. A/B/X/Y match the labels, SELECT maps to `D3_BUTTON_BACK` and L/R map to `D3_BUTTON_LB` and `D3_BUTTON_RB`. The Circle Pad supplies `lx` and `ly`. Both sticks use the XInput range of -32768 to 32767 with right and up positive. Games own their dead zones.

Use `d3_3ds_peek_buttons()` in C or `three_dos::peek_buttons()` in Rust to check for cancellation during a long operation on core 0. It reads the same twelve keys without dispatching callbacks, querying analog devices or advancing input. Keep the normal foreground scan at the start of each tick for POWER and other system events.

Call `d3_3ds_enable_new3ds_inputs()` or Rust `three_dos::enable_new3ds_inputs()` once at startup to enable the C-stick (`rx`, `ry`) and ZL/ZR (`lt`, `rt`, either 0 or 65535). Old systems return false without probing the device. Check `D3_CAP_RIGHT_STICK` and `D3_CAP_TRIGGERS` in the current snapshot. A failed read clears both capabilities and their values until recovery.

[Calibrate each stick](../docs/SDK_3DS_GUIDE.md#calibrate-the-sticks) in the browser. The SDK reads `/3dos/sticks.bin` once on the first input scan of an SD application. A direct USB upload skips automatic SD access. Call `d3_3ds_load_stick_calibration()` or Rust `load_stick_calibration()` to load it explicitly, for example under an existing mount.

A missing or invalid profile uses nominal travel of ±1280 ADC counts for the Circle Pad and ±224 projected counts for the C-stick. The Circle Pad accepts at least six stable samples near center spanning 80 ms within the first second of scans. On timeout its offset stays zero. The C-stick uses zero offset unless manually calibrated. No automatic calibration is saved. Each side scales linearly from the measured center to its endpoint.

The browser uses `d3_3ds_stick_raw(index, xy)` to inspect the last scan and `d3_3ds_save_stick_calibration(index, &value)` to persist one pair of axes. Index 0 selects the Circle Pad, 1 the C-stick. Pass NULL to restore that stick's defaults. The SDK checks the file length, format, CRC and endpoint ranges. A stale `sticks.tmp` or `sticks.bak` after a power loss can prevent another save. Check the files before retrying.

While `touch[0].down` is true, read `touch[0].fingers[0]`. The SDK maps the 12-bit readings to 320 × 240. Pass measured raw endpoints to `d3_3ds_touch_calibrate(left, right, top, bottom)` to correct edge error. Reversed axes are supported. Calibration lasts for the current run. The driver uses no NAND data. If `fresh` is false, the ADC can retain its last contact and Circle Pad values for up to 100 ms. An offline ADC clears `touch[0].connected` and `D3_CAP_LEFT_STICK`.

Start at low slider volume. CSND mixes up to 32 mono voices with independent left/right gains, each from 0 to 255. Master gain defaults to 128. Headphone detection is debounced during input scans. No DSP firmware file is needed.

- `d3_audio_play` accepts an aligned FCRAM buffer of signed 16-bit little-endian samples. Pass **sample count**, an even number, and a rate from 1024 to 48000 Hz. Keep the complete buffer allocated and unchanged until playback ends or the voice is stopped. A loop restarts at the beginning. The SDK cleans affected cache lines and orders memory writes before enabling the channel.
- For an immutable bank, check `d3_3ds_clean_data_cache(bank, bytes)` once after filling it. Then use `d3_3ds_audio_play_static` with the same arguments and checks as `d3_audio_play`. It skips the cache clean on every trigger. Keep the samples unchanged and alive for all readers. Stop all users before editing a bank and clean it again before replay.
- All 32 voices accept PCM. `d3_audio_tone` can also generate a continuous 50% duty square wave on voices 8–13, from 32 to 16384 Hz. Either mode replaces the other on the same voice. Use `d3_audio_stop` to release it.
- `d3_audio_playing`, `d3_audio_volume`, `d3_audio_master` and `d3_audio_stop_all` manage active playback. Invalid play requests leave the current voice alone.

## DSpico debugging

An SD menu built with `D3_DEBUG=1` can call `d3_3ds_enter_usb_debug()`. The call flushes output, closes streams and unmounts SD before asking the FIRM to probe the cartridge. Success transfers control to the USB loader. `D3_USB_UNAVAILABLE` means the gate is absent or a debug session is already active. Positive results are boot error codes, including `D3_USB_NO_CARD` (0x51). Negative results indicate SDK errors. A normal application must return to the menu first.

Use the [USB boot instructions](../docs/USB_DEBUG.md#test-the-usb-route). A debug launch requires a `D3_DEBUG=1` build and `reload` or `console IMAGE`. An SD launch from a live debug application inherits that session. Cold SD boots and normal USB `send` leave the monitor inactive. Debug mode grants a trusted USB host read and write access to application RAM. Keep it on a private development setup.

From the directory containing an SDK application Makefile, `make usb` rebuilds in debug mode and uploads the image. `make console` also opens a live console. From the root of a built checkout, try `make -C 3ds/examples/menu console`. The console owns the libusb handle until `:quit` or EOF. Use `python3 3ds/tools/d3ox.py console` without a file to attach to an existing session. On Linux, commands can also be piped into the console.

```sh
printf '%s\n' 'list' 'keys' 'tap 112 175' ':screen top build/top.png' 'menu' ':quit' |
    python3 3ds/tools/d3ox.py console build/menu.3dox
```

Use `:help` for host controls, including `:pause`, `:resume`, `:regs`, `:read`, `:write`, `:screen` and `:reset`. Use `:reload [FILE]` to reread a host file and `:restart` to resend the last successful upload from this console's memory. An SD switch does not change that cached image. Prefix a literal leading colon with another colon.

Plain lines go to the application's debug queue. The example menu accepts `help`, `keys`, `wemu`, `inputs`, `list` and `run /path.3dox [args...]`. Use double quotes around a path or argument with spaces. Hello 3DOS handles `help`, `state`, `press A`, `press START`, `tap 112 175` and `menu`. Send `press A` to open Piano from the initial list before playing a note. Synthetic input lasts one scan in this example. Each application defines its own commands.

```c
char line[D3_DEBUG_LINE_SIZE];
if (d3_debug_readline(line, sizeof(line)) > 0) {
    d3_debug_log("Received ");
    d3_debug_log(line);
    d3_debug_log("\n");
}
```

`d3_debug_readline` is nonblocking. It returns the byte count excluding the final NUL, zero when idle or inactive, or -1 for an invalid or undersized buffer. A short buffer leaves the line available. The queue holds eight lines of up to 64 UTF-8 bytes. After handling a command, the next `d3_process_events_and_scan_input()` or `d3_debug_readline()` lets a waiting host collect output. The one-shot `command 'text' --wait 1` waits up to one second for this foreground boundary or a new application. Set `--wait 0` to enqueue only. A timeout can mean a delivered command is still running.

### Inspecting an application

```sh
python3 3ds/tools/d3ox.py status
python3 3ds/tools/d3ox.py reload build/hello.3dox
python3 3ds/tools/d3ox.py logs
python3 3ds/tools/d3ox.py profile --elf build/hello.elf
python3 3ds/tools/d3ox.py profile --stall -o build/stall.csv
python3 3ds/tools/d3ox.py pause
python3 3ds/tools/d3ox.py regs --elf build/hello.elf
python3 3ds/tools/d3ox.py read 0x20100000 64
python3 3ds/tools/d3ox.py screen bottom build/bottom.png
python3 3ds/tools/d3ox.py resume
python3 3ds/tools/d3ox.py reset
```

Build the matching ELF locally for address resolution. Without `--elf`, `regs` displays raw ARM register values. Use `logs -f` to follow the rolling 4 KiB debug buffer. `d3_debug_log` appends the supplied text, including any newline.

[Core 0 profiling](../docs/USB_DEBUG.md#profile-core-0) requires the USB debug SDK, a matching FIRM monitor and a live debug session. The SDK tracks input checks and scheduling in 16 bytes of private state. The monitor keeps the sample buffers in reserved FCRAM. Ordinary SDK builds contain no sampling hooks or profiling state. A debugger pause resets the input deadline.

For `D3_DEBUG=1` with `D3_WIRELESS=wifi`, `3dos.mk` also wraps `d3_net_poll` to track network polling. Custom debug links can pass `--wrap=d3_net_poll` to the linker and group the SDK and Wi-Fi archives together. Keep the same radio archive for both builds.

`read ADDRESS LENGTH -o dump.bin` saves raw bytes. `write ADDRESS --hex "01 02"` and `write ADDRESS --file data.bin` write and verify blocks of at most 64 bytes. Use the correct address from your current link map. The monitor allows reads from either image slot and VRAM. It rejects ordinary writes to read-only memory. Use [`--unlock-ro`](../docs/USB_DEBUG.md#patch-read-only-memory) for one edit to the current image's code or constants. The inactive menu, page tables and private SDK state remain protected. The boot and service region is inaccessible. Larger writes are not atomic. Memory, register and screenshot commands temporarily pause a running app and preserve an existing pause. A pause mutes the mixer while hardware timers and sound channels keep advancing.

The FIRM monitor uses core 0 PPI 30 every 10 ms. The same interrupt updates the New 3DS barrier before servicing USB. A separate free-running counter drives `d3_time_us()`. The monitor can pause and reset a busy application without SDK polls. If the second counter is busy, USB relies on [foreground events](#power-and-exit-callbacks). Interrupts can be masked, the program may overwrite the monitor, and the physical link can fail. A hard lockup can still require power cycling. `reset` returns to USB Ready without rebooting the hardware. `reload` checks the new file before discarding the current app, then uploads and starts it on the same connection. See the [wire format](../BOOT.md#debug-handoff).
