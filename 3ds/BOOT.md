# 3DOX v4 and USB v1

## Boot sequence

Luma copies two SHA-256 protected FIRM sections, requests screen initialization and passes its framebuffer descriptors to ARM9. ARM9 enters at `0x08008000`. The ARM11 section starts at `0x200C0000`. Its first 4 KiB page holds the zeroed 512-byte mailbox. The next page contains the exception vectors at `0x200C1000` and the entry at `0x200C1400`. Word 18 at byte offset 72 is the debug session counter.

`3dos.firm` contains the SD loader and the USB debugger. Cold boot tries the SD menu first. A debug reset stays in USB and waits for the host to upload a menu or an application.

1. ARM9 saves Luma's framebuffer addresses. It selects TMIO3 for the removable SD card and maps it to ARM11, preserving the other ports.
2. ARM11 core 0 uses the MPCore timer for polling deadlines. The normal SD path uses the 16-bit PIO FIFO with up to 32 sectors per command. It identifies the card, selects four data lines and requests `/3dos/menu.3dox` through read-only FatFs. It closes the file and unmounts the volume before launch.
3. A valid menu skips the cartridge path. Otherwise ARM9 selects NTRCARD and powers the slot. ARM11 sends the cartridge commands. Mailbox word 19 at byte offset 76 records the most recent ID checked in normal, secure or game mode. Errors `53`, `54` and `55` display that raw value. ARM9 computes the three initial command packets using local ITCM and the card's game code. Only the packets cross the mailbox.
4. ARM9 sleeps after acknowledging the park request. The SD menu path leaves PXI sync armed for explicit USB entry. In the USB path ARM11 presents the USB interface, accepts an upload and waits for the explicit execute request. A regular Execute disconnects USB after the control acknowledgement. Debug Execute leaves the configured DSpico link open.
5. After verification and any USB launch acknowledgement, ARM11 stops its timer, clears the application's declared BSS, orders the stores, invalidates the instruction cache and jumps. The selected program takes over the CPU. Only a live debug session activates the FIRM monitor and its dedicated exception handlers.

The cartridge probe tries up to 40 ID reads while the bus returns `00000000` or `FFFFFFFF`. A different invalid ID ends the probe immediately. On failure, the menu lets the user retry. Cold boot waits for a missing cartridge and displays a boot error if the handshake fails.

After verifying the SD menu, the loader sets brightness to 50. ARM11 mailbox words 22–24 hold the requested level plus one (zero means USB dim) and the top panel's 2D and stereo PWM on-times. This lets a barrier fault restore 2D brightness without floating-point work in the IRQ handler.

ARM11 mailbox word 25 at `0x200C0064` can restrict AXI WRAM for the entire boot. Current FIRM images leave it zero, so the SDK uses its own limit. A loader reserving space at the top can supply a 4 KiB aligned exclusive end from `0x1FF80000` (no scratch space) through `0x1FFFF000`. Other nonzero values disable requests. Only images linked with the new request API honor this word. A loader that needs the reserved space must account for older applications.

The USB loader keeps Luma's backlight levels through enumeration. Completing the status stage of SET_CONFIGURATION(1) dims both enabled panels. Reconfiguration and a warm reset repeat this step without increasing an already lower duty.

### Enter USB from the SD menu

A cold SD menu boot sends `PARK_MENU` and leaves the cartridge alone. ARM9 enables only PXI sync (interrupt 12) and waits in WFI with exception delivery masked. ARM11 writes the fixed call gate to mailbox word 20 at `0x200C0050`. A cold standalone application has no such entry.

Choosing **START → USB Debug** closes SD files and detaches the volume. The SDK invokes operation 8 through the FIRM gate. With the SDK mappings still live, ARM11 cleans the two aligned 32-byte mailbox lines through L1 and any active L2 before writing PXI sync. ARM9 wakes for one request, acknowledges the interrupt and returns to sleep. ARM11 invalidates the first line to poll and both lines before consuming command words. Power and command preparation each have a three-second reply deadline.

The probe checks presence, the card ID sequence and an empty DSpico event queue. Before USB initialization, an all-ones event reply triggers a retry after 250 µs, up to five reads in total. A nonempty queue or five all-ones replies return error `57` to the menu. A failed probe leaves the LCD pages and caches active.

Success sends a final `PARK` to disable the wake source, clears the gate word, stops audio, drains caches and restores the loader display. The loader starts USB once. Later debug resets reuse the configured link.

### Power button

ARM11 core 0 unmasks the short POWER event at MCU register `0x18` on I2C2, preserving the other mask bits. It discards the cold-start event once. Mailbox word 21 at `0x200C0054` tracks initialization (0), the armed state (1) or a request deferred from a paused monitor (2). A failed initialization is retried. A new image or warm USB reset keeps the existing latch.

The FIRM and SDK poll bit 0 of the read-to-clear register `0x10` at most once per 50 ms per runtime. A failed transfer or an all-ones reply cannot trigger shutdown. The FIRM checks between cartridge commands, while waiting for USB and on boot errors. The [SDK](sdk/README.md#power-and-exit-callbacks) checks POWER in the foreground through `d3_process_events_and_scan_input()`, `d3_debug_readline()` and on return from `main`. A live paused session resumes only to deliver the request to that foreground. A stopped monitor handles POWER itself without calling the old image. A fault leaves SD state uncertain and requires a second press.

Shutdown restores Luma's BGR8 buffers on both panels and shows `Shutting down...` for at least 400 ms on success. After callbacks, stdio flush, file close and SD teardown, ARM11 writes 1 to MCU register `0x22` to switch off the LCDs, drains the caches and writes 1 to `0x20` to power off. A failed SD cleanup requires another short press. No code changes the MCU's forced power-off timer.

## FCRAM layout

All end addresses are exclusive. The first 1 MiB of the common 128 MiB FCRAM region is reserved for 3DOS. ARM9 uses its own local memory and the shared FCRAM mailbox.

| Start | End | Size | Owner |
| --- | --- | --- | --- |
| `0x20000000` | `0x200C0000` | 768 KiB | Menu, integrated SD loader, page tables and descending menu stack |
| `0x200C0000` | `0x200E0000` | 128 KiB | Mailbox, ARM11 boot code, USB upload loop and debug monitor |
| `0x200E0000` | `0x200E1000` | 4 KiB | D3AR arguments |
| `0x200E1000` | `0x200E8000` | 28 KiB | Exception stack |
| `0x200E8000` | `0x200F0000` | 32 KiB | IRQ stack |
| `0x200F0000` | `0x20100000` | 64 KiB | FIRM stack, reused for foreground debug calls |
| `0x20100000` | `0x28000000` | 127 MiB | Application slot, including tables, data, descending stack and SDK display pages |
| `0x28000000` | `0x30000000` | 128 MiB | Optional New 3DS data bank, outside both loader slots |

After a successful LGR2 mode 5 startup, SDK applications map the extra bank as shared, write-back, privileged read/write and execute-never on both cores. Query `d3_3ds_extended_fcram_size()` on core 0 before use. The loader leaves its contents unspecified.

The active SDK uses `[0x27EF9800, 0x28000000)` for two 525 KiB RGB565 pages. Each holds the bottom screen, then the top screen and space for the other eye or wide columns. The LCD reads FCRAM directly. The SDK application stack starts at `0x27EF9800`. The menu borrows the same pages while running. A custom 3DOX can still use the full slot. If its payload or BSS reaches these pages, the menu switches to the boot displays before loading and reinitializes its pages on failure.

[Luma's FIRM checker](https://github.com/LumaTeam/Luma3DS/blob/c7790ee1d79574471f948e1078bb6f2c5c620e9b/arm9/source/firm.c#L40-L113) rejects overlap with its input at `0x20001000`. The packer checks that the complete source file ends below `0x200C0000`. After the FIRM takes control the menu may overwrite the old input. [Luma's launch code](https://github.com/LumaTeam/Luma3DS/blob/c7790ee1d79574471f948e1078bb6f2c5c620e9b/arm9/source/start.s#L146-L148) writes the ARM11 entry word at `0x1FFFFFFC` before handoff. Applications can check [AXI WRAM](docs/SDK_3DS_GUIDE.md#scratchpad-memory) ranges within `[0x1FF80000, 0x1FFFF000)`. The final page remains reserved for boot.

When scratch space is available, SDK startup waits for core 1 to report online before installing a single shared write-back, privileged RW, execute-never section descriptor (`0x1FF1141E`) for `[0x1FF00000, 0x20000000)`. Core 1 copies the same descriptor on first dispatch. Applications must check DSP RAM and AXI WRAM separately. The SDK allows DSP RAM only while the DSP stays in reset with the clock off and all banks linearly mapped to the CPUs. The reserved AXI tail remains off limits. If the worker is unavailable or times out, the section stays unmapped for that image. The range query checks the descriptor and mailbox limit without changing mappings or recording reservations.

## 3DOX file

The fixed **64 KiB header** contains a 512-byte boot descriptor, an optional icon and reserved space. The payload starts at file offset `0x10000`. All integers are little-endian. CRC-32 uses the convention of Python's `zlib.crc32`. Both loaders accept only v4. Install a matching FIRM, menu and applications together.

| Offset | Type | Value |
| --- | --- | --- |
| 0x00 | 4 bytes | ASCII `3DOX` |
| 0x04 | u16 | 4 |
| 0x06 | u16 | Header length in 512-byte sectors, exactly 128 |
| 0x08 | u32 | Base address, `0x20100000` for an application or `0x20000000` for a menu |
| 0x0C | u32 | Entry address, equal to the base |
| 0x10 | u32 | Payload length in the file, including padding between segments |
| 0x14 | u32 | Role, 0 for an application or 1 for a menu |
| 0x18 | u32 | Payload CRC-32 |
| 0x1C | u32 | Segment count, 1 through 8 |
| 0x20 | u32 | Bytes per segment descriptor, exactly 20 |
| 0x24 | u32 | CRC-32 over `[0x00, 0x24)` followed by `[0x28, 0x200)` |
| 0x28 | 4 bytes | ASCII `D3I1` for a 24 × 24 ARGB1555 icon, or zero |
| 0x2C | u32 | Icon CRC-32, or zero without an icon |
| 0x30 | 20 bytes each | Segment table, zero-fill unused space through 0xFF |
| 0x100 | u32 | Architecture, [ELF machine number](https://gabi.xinuos.com/elf/a-emachine.html) `EM_ARM` (40) |
| 0x104 | u32 | Platform, `0x03D5` for Nintendo 3DS |
| 0x108 | 248 bytes | Reserved, zero |
| 0x200 | 1,152 bytes | Optional icon, 576 little-endian pixels |
| 0x680 | 63,872 bytes | Reserved, written as zero |
| 0x10000 | Payload length | Segment data in file order |

The **256-byte target header** spans `[0x100, 0x200)`. Both SD and USB check the architecture and platform before writing to the destination. The USB host sends only the first sector and the payload. The SD loader seeks directly to the payload and ignores any bytes after it. They belong to the [ResourceFS](#resourcefs).

The browser reads the descriptor and any icon on the current page. Pixel order is left to right, top to bottom. Bit 15 is opacity, bits 14–10 red, bits 9–5 green and bits 4–0 blue. The browser checks the icon CRC independently and uses a type icon on failure. See [application icons](sdk/README.md#application-icons).

### Load segments

Each entry contains five u32 fields. Its layout follows the loading rules of [ELF program headers](https://gabi.xinuos.com/elf/07-pheader.html).

| Relative offset | Field | Meaning |
| --- | --- | --- |
| 0x00 | `offset` | Absolute file offset, zero for a segment with no file data |
| 0x04 | `address` | Absolute load address in RAM |
| 0x08 | `file_size` | Number of bytes to copy |
| 0x0C | `memory_size` | Total extent in RAM, including any zero-filled tail |
| 0x10 | `flags` | R (4), RX (5), RW (6) or NOINIT (`0x00100006`) |

The first entry is RX, starts at the image base and contains at least one ARM instruction. The loader validates every entry before accepting payload bytes. Memory ranges must be nonempty, ordered, disjoint and inside the selected slot. Each file-backed entry starts at the next 512-byte boundary. The first starts at `0x10000`. Padding bytes must be zero and count toward the file length and CRC. The file ends at the last initialized byte.

### BSS and .noinit

The loader copies `file_size` bytes to `address`. Only plain RW can have a zero-filled tail. The loader clears that tail immediately before entry, after verification and any USB Execute acknowledgement. It never rounds a memory write to a sector boundary.

| Segment | Flags | File offset and length | RAM at entry |
| --- | --- | --- | --- |
| BSS | `0x00000006` | Both zero | Exactly `memory_size` bytes cleared |
| NOINIT | `0x00100006` | Both zero | Exactly `memory_size` bytes reserved, untouched |

NOINIT uses bit 20 in the ELF OS-specific flag range together with RW. A reservation counts toward overlap and slot checks even though it adds no payload. [Exozone Racing](examples/race/breaker.h) reserves a 50.2 MiB wave table this way and generates it at startup. Initialize each element before reading it. Contents from previous launches are unspecified.

The exclusive end of the last segment gives the highest static RAM requirement. Subtract the base to get the span including alignment gaps. The first sector suffices for this check. Budget the runtime heap, stack and LCD buffers separately. The [SDK linker](sdk/3dos.ld) includes `.noinit` and `.noinit.*` in `__d3_static_end`, rounded up to 512 bytes.

### ResourceFS

Named files can follow the payload. They stay on the SD card until the program asks for them. The payload ends at `0x10000` plus the u32 at `0x10`. The directory starts there, rounded up to the next 512-byte boundary. A file that ends with its payload has no ResourceFS, so v4 stays unchanged. Loaders before 28 December 2026 refuse files with one. Install the matching menu first.

| Relative offset | Type | Value |
| --- | --- | --- |
| 0x00 | 4 bytes | ASCII `D3RS` |
| 0x04 | u32 | Number of entries, at most 1,024 |
| 0x08 | u32 | CRC-32 of all entries |
| 0x0C | u32 | Reserved, zero |
| 0x10 | 48 bytes each | Entries |

Each entry has a zero-padded UTF-8 name of 1 through 31 bytes without `/`, followed by four u32 fields: the file offset, the size, the CRC-32 of the content and a reserved zero. Offsets count from the start of the 3DOX. The packer puts every file on a sector of its own, so that a read goes straight to its destination.

A 3DOX can be one of these files. `d3_exec` treats the outer file as a folder: `/3dos/game.3dox/town.3dox`. The inner program receives this path as `argv[0]` and may have a ResourceFS of its own.

### ARM11 entry

The entry must be an ARM instruction. The initial CPU is core 0 in SVC mode with A/I/F masked, VFP and the instruction cache enabled, MMU and D-cache disabled. The loader uses only the common 128 MiB FCRAM region. The application initializes its own page tables, other cores, clocks and interrupt handlers as needed.

| Register | Meaning |
| --- | --- |
| r0 | Top-left BGR8 framebuffer, or zero if unavailable |
| r1 | 0 for an SD application, 1 for a USB upload |
| r2 | Exact payload length in bytes |
| r3 | Bottom BGR8 framebuffer, or zero if unavailable |
| r4 | Zero for standalone execution, otherwise `0x200C1020`, the USB debug call table |
| r5 | CRC-32 of the payload at launch |
| r6 | `0x52413344` (ASCII `D3AR`) for an SD switch, otherwise zero |
| r7 | Argument count including the path, otherwise zero |
| r8 | Address of the argument vector, otherwise zero |
| sp | Temporary FIRM stack ending at `0x20100000`. Switch to the linked stack before calling the monitor. |
| lr | Zero. The application must not return. |

### SDK startup and cache ownership

The [linker](sdk/3dos.ld) aligns writable application data to 1 MiB by default. This lets the [SDK](sdk/src/mmu.rs) map the full application slot with 127 section descriptors on each core. Set `D3_SMALL_PAGES=1` to align `__d3_ro_end` to 4 KiB and reduce padding. If this splits a section, both cores share a single table of 4 KiB pages for that section. All other application sections retain their 1 MiB mappings. The 768 KiB menu always uses 4 KiB alignment.

Both loaders write the initial data directly to its final address. The alignment gap costs RAM only. The 3DOX format and the load protocol are identical in both modes.

Core 0 maps the reserved first MiB with 4 KiB pages. The idle menu slot, FIRM code, constants and D3AR page are read-only. The active menu owns its writable data and stack. The mailbox and exception stacks remain writable. Only the menu or an active USB session needs writable FIRM data and the FIRM stack. Core 1 can write active menu data but has read-only access to all FIRM pages. These permissions catch accidental CPU stores. DMA and privileged changes to the MMU are outside their scope.

Application images may opt into [small-page mappings](sdk/src/mmu.rs) for guest data. The virtual ranges are `0x00010000..0x10000000` and `0x30000000..0x80000000`. A static coarse table maps 256 pages in one section. The SDK rejects unaligned addresses and occupied entries, cleans table writes and invalidates the MVA before returning. The caller must exclusively own and initialize the chosen FCRAM page. These mappings do not survive a new SDK startup.

Only ARM11 core 0 initializes shared state. The SDK wakes core 1 during AXI setup or on first dispatch and leaves cores 2 and 3 in reset. On retail LGR2, when the extra cores are powered down, the SDK requests SoC mode 5 before enabling the MMU. The transition uses WFI, interrupt 88 and a private timer deadline. Failure restores the previous settings. A recognized PL310 is initialized with invalidated ways. The SDK keeps the common FCRAM map on both generations.

The private timer counts once per approximate microsecond at 268 MHz and twice at 804 MHz. This free-running counter drives `d3_time_us()` independently of interrupt delivery. A warm return keeps the selected clock. Cacheable FCRAM uses write-back mappings. VRAM is non-cacheable and peripheral registers are Device memory. For CSND and other hardware reads the SDK cleans the affected L1 data, issues a DSB, then cleans and synchronizes any enabled PL310. An entire-cache operation masks IRQs to exclude competing monitor maintenance.

The [ARM11 physical map](https://www.3dbrew.org/wiki/Memory_layout) lists one 6 MiB VRAM range at `[0x18000000, 0x18600000)`. The [FW37 mapping](https://www.3dbrew.org/wiki/Virtual_address_mapping_FW37) uses a virtual address of `0xD8000000` with inner write-back and outer non-cacheable attributes on a single mapping. 3DOS uses an identity mapping. Keep cache attributes consistent across aliases of any physical page, as required by the [ARM11 MPCore manual](https://support.arm.com/documentation/ddi0360/f/memory-management-unit/memory-attributes-and-types).

### Protected I/O

Core 0 splits the MiB at `0x10100000` into 4 KiB Device pages. The two [I2C](https://www.3dbrew.org/wiki/I2C) controllers have no identity mapping. Each has one page in its own virtual MiB so the coarse descriptors can select separate [ARM domains](https://support.arm.com/documentation/ddi0360/f/memory-management-unit/memory-access-control/domains?lang=en). The [SPI](https://docs.mikage.app/SPI_Registers/) page at `0x10160000` stays unmapped. Core 1 has none of these mappings.

| Bus | Physical page | Virtual page | Domain | DACR during transfer |
| --- | --- | --- | --- | --- |
| I2C2, MCU | `0x10144000` | `0xF0044000` | 1 | `0x05` |
| I2C1, New 3DS barrier | `0x10161000` | `0xF0161000` | 2 | `0x11` |

The [driver](boot/arm11/i2c.rs) checks core 0 and the [allowed key, register, direction, length and value](boot/arm11/i2c_policy.rs). The MCU mask operation can only clear POWER bit 0. Early FIRM uses the same MCU checks before enabling the MMU. The separate I2C1 entry requires the MMU and ARM IRQ mode. Masking interrupts in SVC does not grant access.

Each bounded operation masks IRQ and FIQ, enables one additional client domain, drains writes and restores DACR to `0x01` before restoring the interrupt mask. The descriptors stay fixed, so the change needs no TLB invalidation. Exception entry restores Domain 0 alone before entering Rust.

On a New 3DS XL at 268 MHz with L2 off, 144 foreground scans at 60 Hz made 48 POWER reads. The reads took 166 µs each at the median and 227 µs at most, totaling 8.13 ms. The first panel query read 19 bytes in 1.12 ms. Later queries used the cached model.

### Core 1 handoff

At cold boot, core 0 saves the [core 1 release word](https://github.com/profi200/libn3ds/blob/a3975be4d544a0a60406b9570e504092b43f1ea2/source/arm11/drivers/pdn.c#L161-L163) at `0x1FFFFFDC` and points it to the [FIRM idle loop](boot/arm11/park.S). The first SGI 1 wakes core 1 from boot ROM. It restores the word and reports readiness. The handshake and the job occupy separate 32-byte lines.

| Address | Words |
| --- | --- |
| `0x200C0080` | State (`0x30574649` cold, `0x31574649` online), saved release word |
| `0x200C00A0` | Entry or zero, result, callback, arg0, arg1 |

For each [job](sdk/README.md#compute-jobs), core 0 publishes the request and sends SGI 1. Core 1 uses private vectors, a 16 KiB stack and shared write-back memory. It cleans L1 and leaves the application mapping before FIRM stores the result, clears the entry and waits in WFI. An idle core holds no application stack or code reference needed to resume.

Before cleanup or image replacement, core 0 allows a running job 17 ms to finish, then sends SGI 2 to cancel it. It waits for FIRM to clear the entry before reusing memory. This covers exit callbacks, power-off, SD handoff, faults and USB reset. A callback that masks IRQs can block cancellation.

### Periodic services

On core 0 the [service dispatcher](boot/arm11/service.rs) uses PPI 30 at 10 ms. The second private counter runs in ordinary timer mode only while requested. An existing watchdog or running counter is left alone. A global bit mask selects the New 3DS barrier and USB debugger independently. An inactive task performs no device transactions. The IRQ acknowledges the counter, updates the barrier first and services up to eight USB events when the foreground is running. A deliberate pause enters the monitor loop until resume or reset. Application callbacks and normal shutdown run in the foreground.

A standalone application uses its own high vector and the reserved IRQ stack. A debug session uses the FIRM vectors and the same stack, with separate FIRM storage for the service flags. Interrupts stay masked in the handler. Never commandeer the counter or leave IRQs masked with an active New 3DS barrier. Only PPI 30 initializes the New 3DS expander and writes the alternating masks. The [driver](boot/arm11/barrier.rs) starts at fixed position 13 and completes each polarity pair before applying a pending position from 0 through 11. A debugger pause, missed deadline, transfer failure or exit cuts the PWM and lowers GPIO3 bit 11 immediately, even when no further IRQ can arrive. The next two timer interrupts rearm and restart the drive on resume. Old 3DS models use LCD PWM alone.

## Direct SD handoff

On cold boot `3dos.firm` accepts either role at `/3dos/menu.3dox`. This lets the assembly demo and Hello 3DOS run as standalone SD images. A menu with the integrated launcher has the menu role. From the menu the SDK accepts an application path. From a running game it accepts only `/3dos/menu.3dox` with the menu role. It rejects same-slot transitions before reading any executable bytes. Use the menu to change games or use USB Reset and upload another image from the host.

The browser passes the selected data file as a single absolute path argument to the [chosen subsystem](sdk/README.md#subsystem-associations). A Windows executable uses `/3dos/subsystems/wemu.3dox` by default. The application SDK remembers the selected file before calling `main`. On normal return it runs exit callbacks, closes files and reloads the menu with that path as the first extra argument. A failed flush or detach cancels the handoff. A direct cold boot or USB upload has no parent browser.

The supplied menu also accepts [two application paths](sdk/README.md#launch-an-application-and-return-to-a-launcher).
Its NOINIT reservation holds both paths while the first application runs.
The reloaded menu consumes the request before launching the second application
and only follows it when the returning path matches the first. A direct boot,
a different focus or a failed launch clears the request. Every transfer still
targets the opposite slot and uses the same D3AR format.

The SDK copies arguments into a 4096-byte block on its own stack. It validates the header, slot, file length and segment table, loads each segment directly into the opposite slot and checks the payload CRC. A development session also checks the target's debug marker. Neither direction needs a second payload buffer, a separate loader file or a relocation pass. On return, core 0 temporarily enables writes only to the pages covering the current menu segment. It restores read-only permissions before checking the CRC or reporting a read error. Each permission change publishes the descriptors and invalidates the TLB with interrupts masked.

The FIRM uses read-only FatFs. The SDK builds separate read/write objects. It flushes newlib output before acquiring the launch guard. A flush error cancels the launch. The loader closes its dedicated file even after a short read or invalid CRC. Directory scans close their directory handle. Game streams share the mount and keep independent cursors across scans and failed verification.

Each PIO command transfers at most 32 sectors. The SDK checks the card's CSD protection flags and the slot's write-protect switch. For CMD24 or CMD25 it waits for a transmit request per sector, acknowledges it and sends 256 halfwords through the 16-bit FIFO. The controller automatically stops multi-block transfers. A successful write requires DATAEND, an idle controller and CMD13 reporting TRAN with READY_FOR_DATA. Each wait has a deadline. `CTRL_SYNC` reports the result of completed writes, including errors in the mirror FAT and FSInfo sectors. The SDK synchronizes every successful nonempty write using `f_sync`.

A verified launch closes all files before detaching. Each attempted `f_mount`, including a failed immediate mount, is paired with `f_unmount`. Teardown checks TMIO BUSY, gates the clock and issues a data synchronization barrier. A failure resets the controller and cancels the launch. The SDK declines USB pause, reset and new input during active SD operations. Local I/O can continue if the host disconnects.

After successful teardown the SDK waits for any active control transfer. It masks interrupts, stops CSND, restores the 2D BGR8 boot displays and stops the timer. It cleans L1 D-cache, cleans and invalidates every active PL310 way, synchronizes and disables L2. The [handoff code](sdk/handoff.S) runs in the outgoing slot. It disables the MMU and data cache, invalidates stale translations, copies the prepared argument block into D3AR and clears each exact zero-fill range before branching to the verified entry.

A failed read, verification or teardown leaves the previous argument block and running program intact. The destination slot may contain an incomplete image. A successful branch never returns. Privileged programs must confine their own allocations and stacks to their slot.

### D3AR argument block

The block starts at `0x200E0000`. Its vector at `0x200E0020` remains valid until the next successful switch. SDK startup gives `main` a writable copy of the vector and strings on the application stack.

| Offset | Type | Value |
| --- | --- | --- |
| 0x00 | 4 bytes | ASCII `D3AR` |
| 0x04 | u32 | Verified target load and entry address |
| 0x08 | u32 | Exact payload length |
| 0x0C | 8 bytes | Reserved, zero |
| 0x14 | u32 | Verified payload CRC-32 |
| 0x18 | u32 | USB debug call table address or zero |
| 0x1C | u32 | Argument count, 1 through 32 |
| 0x20 | 33 × u32 | Absolute addresses, with a null pointer after the final argument |
| 0xA4 | 3932 bytes | NUL-terminated strings starting with the absolute SD path |

## USB

The prototype uses a single full-speed vendor interface, number 0. Endpoint 0 has a 64-byte control packet size. Endpoint `0x01` is bulk OUT with 64-byte packets. The loader polls the DSpico USB event queue over NTRCARD. No cartridge interrupt routing assumption is required.

For EP0 IN responses, including zero-length status packets, the loader and debug monitor stage a zero-padded 512-byte block with E9 and the inline start flag clear. E8 subcommand `0x10` then starts the transfer with the logical byte count. A short delay after staging and control commands gives the cartridge time to finish handling each request. SET_ADDRESS uses the DSpico address command and its own status packet.

An EB response of `FFFFFFFF` is a transport error. The loader cancels pending EP0 actions and backs off before polling again. After five consecutive failures, it reports error `57` and uses a B8 game-mode ID read to distinguish a silent cartridge from a failing event path. Polling continues without reinitializing USB. A real bus reset or unplug event discards any pending upload. The monitor also drops pending actions after a failed event read.

All loader requests use `wValue = 0x3D01` and `wIndex = 0`.

| Request | bmRequestType | bRequest | Data |
| --- | --- | --- | --- |
| Status | 0xC0 | 0x50 | 28 bytes from the loader |
| Begin | 0x40 | 0x51 | None |
| Execute | 0x40 | 0x52 | None |
| Debug Execute | 0x40 | 0x53 | None |

The status record is `<4s6I`. Fields are ASCII `3DOS`, protocol version 1, stage, error, payload bytes received, expected payload size and running CRC-32. Stages are 0 idle, 1 awaiting header, 2 receiving payload, 3 verified and 4 rejected.

Begin discards the previous logical upload. The host sends the 512-byte boot descriptor on endpoint 1 and waits for stage 2. It skips the rest of the 64 KiB file header. Body transfers must be multiples of 512 bytes with the final block zero-padded. A short block rejects the upload. The sender drains a previously interrupted OUT transfer with a zero-length packet before starting again. A USB bus reset returns to idle. Execute is accepted only in stage 3 and the jump requires completion of the EP0 IN status stage. The host should compare the reported length and CRC to its own file before requesting execution.

## Debug handoff

Debug Execute requires the eight bytes `44 33 44 42 02 00 00 00` at payload offset `0x20`. This is a capability marker in the application startup code, outside the 64 KiB file header. The marker's own version remains 2. The loader stalls an incompatible request. The monitor owns the already configured DSpico device with no pending bulk transfer. Its NTR code, event processing, log, command queue and exception handlers reside in FIRM. A debug SDK binary carries only the client and the marker. USB framing remains version 1.

The [bare ARM client](tests/irq_only.S) demonstrates debug startup without linking the SDK. Install the high vector alias and IRQ stack, then call the gate with `r0 = INIT`, `r1 = &Init` and a null SD cleanup hook in `r2` if no filesystem is active. Keep the protected range, SD ownership flag and both stacks valid for the session. The monitor starts the timebase if the loader left it stopped. With PPI 30 available, the client can spin without any further service calls. Firmware control depends on intact mappings and interrupt delivery.

The read-only high vector alias points to `0x200C1000` in a debug launch and to the current image's first page in a standalone launch. The ARM branch at `0x200C1020` dispatches SDK calls using the [shared ABI](boot/arm11/debug_abi.rs). The next branch saves the foreground poll context. Both use the reserved FIRM stack. IRQ and fault entry use their own banked stacks. The `D3V4` marker at `0x200C1028` precedes two words giving the address of the first writable FIRM page and the exclusive end of its data.

The final two words of `Init` describe the read-only range. `__d3_ro_end` starts writable data and `__d3_rom_end` ends code and constants before any padding. Ordinary writes exclude the read-only prefix, idle menu, private SDK state and page tables. The boot and service area is inaccessible to all host memory requests.

Debug requests use EP0. Tagged requests use the loader cookie and index. For addressed requests, the unsigned 32-bit argument is `(wIndex << 16) | wValue`. An IN request carries its byte count in `wLength`. An OUT write has a data phase followed by an IN status acknowledgement.

| Operation | bmRequestType | bRequest | Argument | Data |
| --- | --- | --- | --- | --- |
| Status | 0xC0 | 0x50 | Tag | 28 bytes |
| Pause | 0x40 | 0x54 | Tag | None |
| Resume | 0x40 | 0x55 | Tag | None |
| Reset to loader | 0x40 | 0x56 | Tag | None |
| Read log | 0xC0 | 0x57 | Byte sequence number | 1–64 bytes |
| Read memory | 0xC0 | 0x58 | Address | 1–64 bytes |
| Write memory | 0x40 | 0x59 | Address | 1–64 bytes |
| Read registers | 0xC0 | 0x5A | Offset in frame | 1–64 bytes |
| Framebuffer addresses | 0xC0 | 0x5B | Tag | 8 or 16 bytes, little-endian u32 fields |
| Console status | 0xC0 | 0x5C | Tag | 24 bytes |
| Console line | 0x40 | 0x5D | Tag | 1–64 UTF-8 bytes |
| Read patch range | 0xC0 | 0x5E | Tag | Two little-endian u32 addresses, start and exclusive end |
| Patch code or constants | 0x40 | 0x5E | Address | 1–64 bytes within a single 4 KiB page |
| Capture barrier | 0x40 | 0x5F | Tag | None |
| Read barrier report | 0xC0 | 0x5F | Tag | 64 bytes |
| Capture live profile | 0x40 | 0x60 | Tag | None |
| Read live or stall report | 0xC0 | 0x60 or 0x61 | Tag | 40 bytes |
| Read live or stall rows | 0xC0 | 0x60 or 0x61 | First row, zero-based | 32 or 64 bytes |

A [barrier capture](docs/USB_DEBUG.md#check-the-new-3ds-barrier) samples the next four active timer ticks. The report begins with four little-endian u32 values for state (0 off, 1 arming, 2 failed, 3 suspended, 4 active), PWM register, raw GPIO3 bit 11 and sample count. Each sample contains a u32 microsecond timestamp, u32 requested mask, u16 output latch and u16 pin levels. A failed read returns `0xFFFF` for that field. No diagnostic I2C reads occur between captures.

[`write --unlock-ro`](docs/USB_DEBUG.md#patch-read-only-memory) uses the patch range of the active image. The monitor waits for a complete packet and requires core 1 to be idle. With interrupts masked, it temporarily enables writes on the matching identity descriptor, copies the bytes and restores the descriptor. It publishes both permission changes, cleans the data and invalidates the instruction and branch caches before acknowledging the write. No unlock state persists between packets.

Debug status retains the loader record layout. Stages are 5 running, 6 paused and 7 stopped. The four values after the stage are the stop code, the wrapping end cursor for a 4096-byte log, payload length and the original CRC-32. The CRC identifies the uploaded file and stays constant when RAM changes. Stop codes are 1 undefined instruction, 2 prefetch abort, 3 data abort, 4 panic and 5 return from main. A stopped app can be inspected and replaced. Resume is only valid for a nonfatal pause.

Memory, registers and framebuffer addresses require a paused or stopped application. The 72-byte frame contains 18 little-endian u32 words in the order CPSR, SVC SP, SVC LR, stop code, r0 through r12, PC. For a cooperative poll the PC is the polling return site. The interrupted context is available on a timer interrupt. The synthetic panic and main-return records carry a stop code with zeroed registers.

Framebuffer reports start with the selected RGB565 top and bottom addresses. The long form adds the right-eye address (zero outside stereo) and top width (400 or 800). Both displays are 240 pixels high. A stereo eye is 400 pixels wide. CPU writes use the native rotated layout described in the [SDK guide](sdk/README.md#drawing).

On stop code 5 the monitor saves the final framebuffer report, restores the 400-column 2D loader on both BGR8 VRAM pages and displays `APP EXITED`. The USB link and debug session stay live. The host can still read the log and capture the application's RGB565 pages in FCRAM. The host tools validate a new image before issuing Reset and Begin. Exceptions and panics keep their fault indicators until an explicit reset or reload.

Pause, Resume and Reset take effect on completion of their EP0 IN status packet. A new SETUP or a bus reset cancels any incomplete operation. A bus reset preserves the application and its pause state, then the monitor handles re-enumeration. The SDK can pass an in-image storage cleanup function as the third INIT argument. After a Reset acknowledgement, the monitor mutes CSND and calls this function for a running or paused client. It avoids re-entering a faulted program. A normally returned main already released its files. The monitor disables the debug timer, drains L1 and L2, disables L2, restores the 400-column 2D boot environment and reuses the existing DSpico link. It skips ARM9, SD and USB controller initialization. Reset does not power-cycle the console.

### Profile snapshots

After `INIT`, the debug SDK calls `PROFILE_BIND` (10) with a pointer to
four private, aligned atomic u32 words in r1 and little-endian `D3P1` in
r2. The words give the core 0 thread ID and the last input, scheduling
and network poll timestamps. Zero indicates an unseen timestamp. The
monitor returns 1 only if the USB timer and block are available. Older
clients keep the existing `Init` layout and never start profiling.

PPI 30 records the interrupted frame after servicing the barrier. The
debug SDK reports a completed input gap of at least 500 ms through
`PROFILE_INPUT_GAP` (11), passing the start and end timestamps. This
catches gaps between ticks and avoids counting an ongoing stall twice.
`FOREGROUND` returns 1 for a pending [exit request](docs/USB_DEBUG.md#profile-core-0).

The live and stall streams each have two 128-row banks in the reserved
FIRM region, 16 KiB in total. Live capture swaps banks after EP0 status
acknowledgement. The stall stream swaps automatically on the first
observation of each missed deadline. A snapshot stays readable while
the other bank records. No rows from a previous launch are published.

The report uses `<4s9I` with magic `D3P1`, session number, snapshot
number, row count, period in microseconds, stall threshold in microseconds,
peak tick interval, peak input gap, stall count and exit request flag.
Read rows oldest first. Each `<8I` row contains time, PC, LR, SP, thread
ID, input age, scheduler age and network poll age. Times and ages are
wrapping microseconds. An unknown age is `0xFFFFFFFF`. Recheck the session
number, snapshot number and count after reading the rows. A change
invalidates the transfer.

### Console transactions

Console status uses `<4sHHIIII`. The fields are ASCII `D3C1`, maximum line length (64), queue capacity (8), accepted and consumed line counters, session number and flags. Counters wrap at 32 bits. A new debug launch increments the session number, even for an identical image, and starts with an empty queue and log. Flag bit 0 means an SD operation owns the controller. Bit 1 means the application has read a command and has yet to reach its next foreground poll. IRQ servicing and internal launch polls leave bit 1 intact.

An OUT line excludes CR, LF and NUL. The device validates its size and UTF-8 and publishes it only after EP0 IN status completion. A superseding SETUP or USB bus reset discards an unacknowledged command. Pause, an active SD operation, invalid data or a full queue cause a stall. The host never automatically resends an uncertain command. A waiting host watches the consumed counter and flags, or detects a new session after a successful launch.

The application can start SD work between a console status check and the next OUT packet. A stalled endpoint must leave local file access available. Only a pending Pause or Reset prevents the running application from taking the SD guard. Image handoff still requires a configured, idle endpoint.

Earlier monitors blocked SD access until the next SETUP after a stall. The PC tool sends one read-only Status request immediately after a non-Status control stall and reports the original error. A disconnected host cannot provide this recovery. To update the monitor, replace [`/luma/payloads/3dos.firm`](docs/USB_DEBUG.md#update-the-usb-monitor) and reboot through Luma. USB Reset reuses the monitor in RAM.

### Console SD transfer application

[The host](tools/transfer.py) replaces the start of the [transfer helper](sdk/examples/transfer.rs) NOINIT window with an RW request segment. The request starts at the next file sector and loads at `__d3_payload`. The unused suffix stays NOINIT. The linker reserves 512 bytes plus 16 MiB there using `D3_PAYLOAD_BYTES`. The BSS address stays fixed. The host repacks the v4 image, including both CRCs. The helper checks the debug launch source and the exact payload length in r2 before accessing the request. An unmodified template or an SD launch cannot replay stale requests.

Each record starts with a 512-byte header. The first 32 bytes are little-endian `<4s7I` with magic `D3T1`, operation (1 list, 2 pull, 3 push, 4 mkdir), replacement flag, temporary filename token, offset, file size, data length and data CRC-32. A NUL-terminated absolute UTF-8 path of at most 255 bytes follows, with zero padding. Push records carry their exact data bytes immediately after the header. One batch contains either a single list or pull request, or a sequence of mkdir and push records.

The helper returns from main after releasing its mount. The host checks the image identity, stop code 5 and the `D3T1 OK` log record containing output length, total and CRC. An error record carries the zero-based command index and error name. List and pull output starts 512 bytes after `__d3_payload` and uses the existing debugger's memory read command. A list entry is `<IB97s2x` with file size, FAT attributes and a NUL-terminated UTF-8 name. Pair the helper with the matching host tool. The host verifies the returned bytes before Reset. No additional FIRM or DSpico endpoint is required.
