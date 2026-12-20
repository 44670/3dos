# 3DOX v3 and USB v1

## Boot sequence

Luma copies two SHA-256 protected FIRM sections, requests screen initialization and passes its framebuffer descriptors to ARM9. ARM9 enters at `0x08008000`. The ARM11 section starts at `0x200C0000` with a 512-byte mailbox followed by the entry at `0x200C0200`. The mailbox starts at zero. Word 18 at byte offset 72 is the debug session counter.

`3dos.firm` contains the SD loader and the USB debugger. Cold boot tries the SD menu first. A debug reset stays in USB and waits for the host to upload a menu or an application.

1. ARM9 saves Luma's framebuffer addresses. It selects TMIO3 for the removable SD card and maps it to ARM11, preserving the other ports.
2. ARM11 core 0 uses the MPCore timer for polling deadlines. The normal SD path uses the 16-bit PIO FIFO with up to 32 sectors per command. It identifies the card, selects four data lines and requests `/3dos/menu.3dox` through read-only FatFs. It closes the file and unmounts the volume before launch.
3. A valid menu skips the cartridge path. Otherwise ARM9 selects NTRCARD and powers the slot. ARM11 sends the cartridge commands. Mailbox word 19 at byte offset 76 records the most recent ID checked in normal, secure or game mode. Errors `53`, `54` and `55` display that raw value. ARM9 computes the three initial command packets using local ITCM and the card's game code. Only the packets cross the mailbox.
4. ARM9 sleeps after acknowledging the park request. The SD menu path leaves PXI sync armed for explicit USB entry. In the USB path ARM11 presents the USB interface, accepts an upload and waits for the explicit execute request. A regular Execute disconnects USB after the control acknowledgement. Debug Execute leaves the configured DSpico link open.
5. After verification and any USB launch acknowledgement, ARM11 stops its timer, clears the application's declared BSS, orders the stores, invalidates the instruction cache and jumps. The selected program takes over the CPU. Only a live debug session activates the FIRM monitor and its dedicated exception handlers.

The cartridge probe tries up to 40 ID reads while the bus returns `00000000` or `FFFFFFFF`. A different invalid ID ends the probe immediately. On failure, the menu lets the user retry. Cold boot waits for a missing cartridge and displays a boot error if the handshake fails.

After verifying the SD menu, the loader sets brightness to 50. ARM11 mailbox words 22–24 hold the requested level plus one (zero means USB dim) and the top panel's 2D and stereo PWM on-times. This lets a barrier fault restore 2D brightness without floating-point work in the IRQ handler.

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

The active SDK uses `[0x27EF9800, 0x28000000)` for two 525 KiB RGB565 pages. Each holds the bottom screen, then the top screen and space for the other eye or wide columns. The LCD reads FCRAM directly. The SDK application stack starts at `0x27EF9800`. The menu borrows the same pages while running. A custom 3DOX can still use the full slot. If its payload or BSS reaches these pages, the menu switches to the boot displays before loading and reinitializes its pages on failure.

[Luma's FIRM checker](https://github.com/LumaTeam/Luma3DS/blob/c7790ee1d79574471f948e1078bb6f2c5c620e9b/arm9/source/firm.c#L40-L113) rejects overlap with its input at `0x20001000`. The packer checks that the complete source file ends below `0x200C0000`. After the FIRM takes control the menu may overwrite the old input. [Luma's launch code](https://github.com/LumaTeam/Luma3DS/blob/c7790ee1d79574471f948e1078bb6f2c5c620e9b/arm9/source/start.s#L146-L148) writes the ARM11 entry word at `0x1FFFFFFC` before handoff. Applications may map [AXI WRAM](docs/SDK_3DS_GUIDE.md#scratchpad-memory) at `[0x1FF80000, 0x1FFFF000)`. The final page remains reserved for boot.

## 3DOX file

The file has a fixed **64 KiB header** followed by the exact payload at byte offset `0x10000`. The first 512 bytes form the boot descriptor. All integers are little-endian. CRC-32 uses the convention of Python's `zlib.crc32`.

| Offset | Type | Value |
| --- | --- | --- |
| 0x00 | 4 bytes | ASCII `3DOX` |
| 0x04 | u16 | 3 |
| 0x06 | u16 | Header length in 512-byte sectors, exactly 128 |
| 0x08 | u32 | Load address, `0x20100000` for an application or `0x20000000` for a menu |
| 0x0C | u32 | Entry address, equal to the load address |
| 0x10 | u32 | Payload length, 4 bytes through the size of the selected slot |
| 0x14 | u32 | Flags, exactly 0 for an application or 1 for a menu |
| 0x18 | u32 | CRC-32 of the payload alone |
| 0x1C | u32 | BSS byte offset from the load address |
| 0x20 | u32 | BSS byte length |
| 0x24 | u32 | CRC-32 of header bytes 0 through 35 |
| 0x28 | 4 bytes | ASCII `D3I1` for a 24 × 24 ARGB1555 icon, or zero |
| 0x2C | u32 | Icon CRC-32, or zero without an icon |
| 0x30 | 464 bytes | Zero |
| 0x200 | 1,152 bytes | Optional icon, 576 little-endian pixels |
| 0x680 | 63,872 bytes | Reserved for future metadata, written as zero |
| 0x10000 | Payload length | Flat executable bytes |

The role flag and both addresses must agree. Both SD loaders check the descriptor and file length, then seek to `0x10000`. Only the executable bytes are loaded into the destination slot. There are no relocations, runtime imports or signatures. Rebuild older images with the v3 packer.

The browser reads the descriptor and any icon on the current page. Pixel order is left to right, top to bottom. Bit 15 is opacity, bits 14–10 red, bits 9–5 green and bits 4–0 blue. The browser checks the icon CRC independently and uses a type icon on failure. Launching from SD does not read the icon or reserved area. The host validates any icon before upload and sends only the descriptor and payload. See [application icons](sdk/README.md#application-icons).

### BSS

Use offset and length `(0, 0)` for an empty BSS. Otherwise the offset must be at least the payload length and the exclusive end must be at most `0x07F00000` bytes from the application base or `0x000C0000` bytes from the menu base. The BSS occupies no file space. There is no rounding to a word, sector or page boundary. Both loaders reject an invalid range before accepting any payload bytes.

Only the declared range is zeroed. The alignment gap, heap, stack, `.noinit` and other memory outside the payload and BSS have unspecified contents at entry. They can contain data from an earlier failed load. A verified USB upload waiting for Execute has not initialized BSS yet.

Both SD and USB accept only 3DOX v3. The USB protocol version is independent of the file version.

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

Application images may opt into [small-page mappings](sdk/src/mmu.rs) for guest data. The virtual ranges are `0x00010000..0x10000000` and `0x30000000..0x80000000`. A static coarse table maps 256 pages in one section. The SDK rejects unaligned addresses and occupied entries, cleans table writes and invalidates the MVA before returning. The caller must exclusively own and initialize the chosen FCRAM page. These mappings do not survive a new SDK startup.

Only ARM11 core 0 initializes shared state. The SDK wakes core 1 on demand and leaves cores 2 and 3 in reset. On retail LGR2, when the extra cores are powered down, the SDK requests SoC mode 5 before enabling the MMU. The transition uses WFI, interrupt 88 and a private timer deadline. Failure restores the previous settings. A recognized PL310 is initialized with invalidated ways. The SDK keeps the common FCRAM map on both generations.

The private timer counts once per approximate microsecond at 268 MHz and twice at 804 MHz. This free-running counter drives `d3_time_us()` independently of interrupt delivery. A warm return keeps the selected clock. Cacheable FCRAM uses write-back mappings. VRAM is non-cacheable and peripheral registers are Device memory. For CSND and other hardware reads the SDK cleans the affected L1 data, issues a DSB, then cleans and synchronizes any enabled PL310. An entire-cache operation masks IRQs to exclude competing monitor maintenance.

The [ARM11 physical map](https://www.3dbrew.org/wiki/Memory_layout) lists one 6 MiB VRAM range at `[0x18000000, 0x18600000)`. The [FW37 mapping](https://www.3dbrew.org/wiki/Virtual_address_mapping_FW37) uses a virtual address of `0xD8000000` with inner write-back and outer non-cacheable attributes on a single mapping. 3DOS uses an identity mapping. Keep cache attributes consistent across aliases of any physical page, as required by the [ARM11 MPCore manual](https://support.arm.com/documentation/ddi0360/f/memory-management-unit/memory-attributes-and-types).

### Protected I/O

Core 0 splits the MiB at `0x10100000` into 4 KiB Device pages. The [I2C](https://www.3dbrew.org/wiki/I2C) pages at `0x10144000` and `0x10161000` have no identity mapping. Only their aliases at `0xF0044000` and `0xF0061000` exist in [Domain 1](https://support.arm.com/documentation/ddi0360/f/memory-management-unit/memory-access-control/domains?lang=en). The [SPI](https://docs.mikage.app/SPI_Registers/) page at `0x10160000` stays unmapped. Core 1 has neither I/O table.

The [driver](boot/arm11/i2c.rs) checks the core and [allowed operations](boot/arm11/i2c_policy.rs) before touching the bus. A key selects a specific purpose. The register, direction, lengths and output values must match. A POWER mask update can only clear bit 0. With IRQ and FIQ masked, the driver changes DACR from `1` to `5` for one bounded operation, drains writes and restores `1` before restoring the interrupt mask. Both domains use client permissions. The tables stay fixed across calls. Fault handlers revoke access before entering Rust.

This catches accidental CPU accesses. Privileged code can reprogram the MMU and DMA uses physical addresses. Early FIRM runs with the MMU off and uses the same command checks. A live USB session negotiates guarded I/O through `D3D1` at `0x200C1028` and `INIT_GUARDED`. With an older monitor the SDK logs a warning and retains both I2C identity pages for its power and stereo handlers.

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

A standalone application uses its own high vector and the reserved IRQ stack. A debug session uses the FIRM vectors and the same stack, with separate FIRM storage for the service flags. Interrupts stay masked in the handler. Never commandeer the counter or leave IRQs masked with an active New 3DS barrier. The [driver](boot/arm11/barrier.rs) completes each polarity pair before applying a pending position. It starts at fixed position 13, accepts manual positions 0–11 and leaves the panel transparent during a debugger pause. Failure disables the drive. Old 3DS models use LCD PWM alone.

## Direct SD handoff

On cold boot `3dos.firm` accepts either role at `/3dos/menu.3dox`. This lets the assembly demo and Hello 3DOS run as standalone SD images. A menu with the integrated launcher has the menu role. From the menu the SDK accepts an application path. From a running game it accepts only `/3dos/menu.3dox` with the menu role. It rejects same-slot transitions before reading any executable bytes. Use the menu to change games or use USB Reset and upload another image from the host.

The browser passes the selected data file as a single absolute path argument to the [chosen subsystem](sdk/README.md#subsystem-associations). A Windows executable uses `/3dos/subsystems/wemu.3dox` by default. The application SDK remembers the selected file before calling `main`. On normal return it runs exit callbacks, closes files and reloads the menu with that path as the first extra argument. A failed flush or detach cancels the handoff. A direct cold boot or USB upload has no parent browser.

The SDK copies arguments into a 4096-byte block on its own stack. It checks the header, slot, file size and BSS bounds, reads the body straight to the other image's link address, and checks its CRC. A development session also checks the target's debug marker. Neither direction needs a second payload buffer, a separate loader file or a relocation pass. The menu is loaded afresh on return. Its previous stack or static data is never resumed.

The FIRM uses read-only FatFs. The SDK builds separate read/write objects. It flushes newlib output before acquiring the launch guard. A flush error cancels the launch. The loader closes its dedicated file even after a short read or invalid CRC. Directory scans close their directory handle. Game streams share the mount and keep independent cursors across scans and failed verification.

Each PIO command transfers at most 32 sectors. The SDK checks the card's CSD protection flags and the slot's write-protect switch. For CMD24 or CMD25 it waits for a transmit request per sector, acknowledges it and sends 256 halfwords through the 16-bit FIFO. The controller automatically stops multi-block transfers. A successful write requires DATAEND, an idle controller and CMD13 reporting TRAN with READY_FOR_DATA. Each wait has a deadline. `CTRL_SYNC` reports the result of completed writes, including errors in the mirror FAT and FSInfo sectors. The SDK synchronizes every successful nonempty write using `f_sync`.

A verified launch closes all files before detaching. Each attempted `f_mount`, including a failed immediate mount, is paired with `f_unmount`. Teardown checks TMIO BUSY, gates the clock and issues a data synchronization barrier. A failure resets the controller and cancels the launch. The SDK declines USB pause, reset and new input during active SD operations. Local I/O can continue if the host disconnects.

After successful teardown the SDK waits for any active control transfer. It masks interrupts, stops CSND, restores the 2D BGR8 boot displays, stops the timer and copies the argument block. It cleans all of L1 D-cache, cleans and invalidates every active PL310 way, synchronizes and disables L2. This publishes both the new payload and arguments. The [handoff code](sdk/handoff.S) runs in the outgoing slot, disables the MMU and data cache, invalidates stale translations and clears exactly the target BSS. It branches to the verified entry using the register contract above.

A failed read, verification or teardown leaves the previous argument block and running program intact. The destination slot may contain an incomplete image. A successful branch never returns. Privileged programs must confine their own allocations and stacks to their slot.

### D3AR argument block

The block starts at `0x200E0000`. Its vector at `0x200E0020` remains valid until the next successful switch.

| Offset | Type | Value |
| --- | --- | --- |
| 0x00 | 4 bytes | ASCII `D3AR` |
| 0x04 | u32 | Verified target load and entry address |
| 0x08 | u32 | Exact payload length |
| 0x0C | u32 | BSS byte offset relative to the target load address |
| 0x10 | u32 | BSS byte count |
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

The read-only high vector alias points to `0x200C1000` in a debug launch and to the current image's first page in a standalone launch. The ARM branch at `0x200C1020` dispatches SDK calls using the [shared ABI](boot/arm11/debug_abi.rs). The next branch saves the foreground poll context. Both use the reserved FIRM stack. IRQ and fault entry use their own banked stacks. The monitor receives the current image's private range and SD ownership flag during initialization. It rejects memory transfers overlapping the boot and service area and writes to the active page tables or private SDK state.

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

Debug status retains the loader record layout. Stages are 5 running, 6 paused and 7 stopped. The four values after the stage are the stop code, the wrapping end cursor for a 4096-byte log, payload length and the original CRC-32. The CRC identifies the uploaded file and stays constant when RAM changes. Stop codes are 1 undefined instruction, 2 prefetch abort, 3 data abort, 4 panic and 5 return from main. A stopped app can be inspected and replaced. Resume is only valid for a nonfatal pause.

Memory, registers and framebuffer addresses require a paused or stopped application. The 72-byte frame contains 18 little-endian u32 words in the order CPSR, SVC SP, SVC LR, stop code, r0 through r12, PC. For a cooperative poll the PC is the polling return site. The interrupted context is available on a timer interrupt. The synthetic panic and main-return records carry a stop code with zeroed registers.

Framebuffer reports start with the selected RGB565 top and bottom addresses. The long form adds the right-eye address (zero outside stereo) and top width (400 or 800). Both displays are 240 pixels high. A stereo eye is 400 pixels wide. CPU writes use the native rotated layout described in the [SDK guide](sdk/README.md#drawing).

On stop code 5 the monitor saves the final framebuffer report, restores the 400-column 2D loader on both BGR8 VRAM pages and displays `APP EXITED`. The USB link and debug session stay live. The host can still read the log and capture the application's RGB565 pages in FCRAM. The host tools validate a new image before issuing Reset and Begin. Exceptions and panics keep their fault indicators until an explicit reset or reload.

Pause, Resume and Reset take effect on completion of their EP0 IN status packet. A new SETUP or a bus reset cancels any incomplete operation. A bus reset preserves the application and its pause state, then the monitor handles re-enumeration. The SDK can pass an in-image storage cleanup function as the third INIT argument. After a Reset acknowledgement, the monitor mutes CSND and calls this function for a running or paused client. It avoids re-entering a faulted program. A normally returned main already released its files. The monitor disables the debug timer, drains L1 and L2, disables L2, restores the 400-column 2D boot environment and reuses the existing DSpico link. It skips ARM9, SD and USB controller initialization. Reset does not power-cycle the console.

### Console transactions

Console status uses `<4sHHIIII`. The fields are ASCII `D3C1`, maximum line length (64), queue capacity (8), accepted and consumed line counters, session number and flags. Counters wrap at 32 bits. A new debug launch increments the session number, even for an identical image, and starts with an empty queue and log. Flag bit 0 means an SD operation owns the controller. Bit 1 means the application has read a command and has yet to reach its next foreground poll. IRQ servicing and internal launch polls leave bit 1 intact.

An OUT line excludes CR, LF and NUL. The device validates its size and UTF-8 and publishes it only after EP0 IN status completion. A superseding SETUP or USB bus reset discards an unacknowledged command. Pause, an active SD operation, invalid data or a full queue cause a stall. The host never automatically resends an uncertain command. A waiting host watches the consumed counter and flags, or detects a new session after a successful launch.

The application can start SD work between a console status check and the next OUT packet. A stalled endpoint must leave local file access available. Only a pending Pause or Reset prevents the running application from taking the SD guard. Image handoff still requires a configured, idle endpoint.

Earlier monitors blocked SD access until the next SETUP after a stall. The PC tool sends one read-only Status request immediately after a non-Status control stall and reports the original error. A disconnected host cannot provide this recovery. To update the monitor, replace [`/luma/payloads/3dos.firm`](docs/USB_DEBUG.md#update-the-usb-monitor) and reboot through Luma. USB Reset reuses the monitor in RAM.

### Console SD transfer application

[The host](tools/transfer.py) appends a request batch to the [debug helper](sdk/examples/transfer.rs) at its next 512-byte boundary. The linker reserves 512 bytes plus 16 MiB before the helper's BSS using `D3_PAYLOAD_BYTES`. Both BSS fields remain unchanged. The host updates the payload length and both CRCs and uploads the resulting standard 3DOX v3 image. The helper checks the debug launch source and exact length from r2 before accessing the request. An unmodified template or an SD launch cannot replay stale requests.

Each record starts with a 512-byte header. The first 32 bytes are little-endian `<4s7I` with magic `D3T1`, operation (1 list, 2 pull, 3 push, 4 mkdir), replacement flag, temporary filename token, offset, file size, data length and data CRC-32. A NUL-terminated absolute ASCII path follows, with zero padding. Push records carry their exact data bytes immediately after the header. One batch contains either a single list or pull request, or a sequence of mkdir and push records.

The helper returns from main after releasing its mount. The host checks the image identity, stop code 5 and the `D3T1 OK` log record containing output length, total and CRC. An error record carries the zero-based command index and error name. List and pull output starts 512 bytes after `__d3_payload` and uses the existing debugger's memory read command. A list entry is `<IB33s2x` with file size, FAT attributes and name. The host verifies the returned bytes before Reset. No additional FIRM or DSpico endpoint is required.
