# USB debugging with DSpico

Use a DSpico cartridge to load applications, inspect a running game or transfer files to the console SD card. Run the host commands from the root of the 3DOS source tree.

## Test the USB route

1. On Linux, install the libusb 1.0 shared library. Open your [3DOS checkout](https://github.com/44670/3dos) or the source linked in the release notes. The Python host tools need no additional packages. Run `make` with the [build dependencies](BUILD_AND_TEST.md#building) to build the examples, or use an existing v4 image.
2. Insert a DSpico with a USB data port, a readable FAT32 microSD and LNH-compatible firmware with USB commands. Plug it into a trusted computer with a data cable. The loader accepts privileged native code without authentication.
3. In the [3DOS browser](../../README.md#quick-start), press **START**, select **USB Debug** and press **A**. A failed probe leaves the browser available. A successful probe enters `USB WAIT`.
4. If you use a VM, pass device `cafe:3d05` through to the guest. When the host configures the device, the loader shows `USB READY` and dims both screens.

`3dos.firm` also enters the USB loader if the SD menu is missing or invalid. A debug reset waits for a new upload without reading the menu again.

On a Debian host or guest with a `plugdev` group, run `make install-udev` once. The rule grants group members access to USB device `cafe:3d05` with manufacturer `3DOS`. It also applies to an already connected loader. Check membership with `id -nG` and verify the connection with `python3 3ds/tools/d3ox.py status`. The separate RP2040 BOOTSEL interface is unaffected.

### Start a debug session

Launch Hello 3DOS from the host.

```sh
python3 3ds/tools/d3ox.py console build/hello.3dox
```

Try these lines in order. The application handles plain text. Commands beginning with a colon run on the PC.

```text
state
press A
press START
press START
tap 112 175
:screen bottom build/keyboard.png
:restart
:reload build/menu.3dox
help
:reset
:quit
```

`:reset` returns to USB Ready. `:restart` uses the last image uploaded by this console, even after an SD switch. `:reload` rereads that file or accepts a new path. Use `:help` for inspection commands. `:quit` releases the USB interface and leaves the current program running. An active USB session carries over to SD applications built with `D3_DEBUG=1`. The SDK refuses to switch to an incompatible image while debugging.

After a normal exit, both screens return to the USB loader. The top screen shows `APP EXITED` and the image CRC. The host can inspect the log, memory and last application frame until the next reset or upload. Press **SELECT** in a directly uploaded Hello 3DOS session or **START + SELECT** in a directly uploaded wemu session to try it. At the wemu selection prompt, enter `run /3dos/games/windows/demos/winmine.exe` or another absolute path in the USB console. Use `continue` to accept interpreter mode. When launched from the file browser, these controls return to the browser.

### Run individual commands

For separate invocations, use `reload` on the first debug launch and every USB replacement. The host verifies the running image size and CRC. Both application and menu images can be explicitly uploaded from the computer. A menu uploaded over USB waits for input before scanning the SD card. Press **X** or **A**, or tap the file list, to open `/3dos`. The menu command `sticks` opens stick calibration and reads the saved settings from SD.

```sh
python3 3ds/tools/d3ox.py reload build/hello.3dox
python3 3ds/tools/d3ox.py command state
python3 3ds/tools/d3ox.py logs
python3 3ds/tools/d3ox.py reload build/menu.3dox
python3 3ds/tools/d3ox.py reset
```

Use `python3 3ds/tools/d3ox.py logs -f --reconnect 15` to follow one debug
image across a temporary USB interruption. The host waits up to 15 seconds
after a failed read for the device to reappear. It checks the size, CRC
and log cursor before reading more data. Replacing the image or losing
unread bytes from the 4096-byte log ring ends the stream. The loader has
no unique launch identifier, so a fresh run of an identical image can be
indistinguishable if the cursor also matches. This option only retries
status and log reads. It never repeats a command or resets the application.

### Profile core 0

Use an [updated FIRM](#update-the-usb-monitor) and an SDK application
rebuilt with `D3_DEBUG=1`. Start it with `reload` or `console`. Sampling
requires the debug timer. A standalone launch or a polling-only session
has no profiler.

```sh
python3 3ds/tools/d3ox.py profile --elf build/hello.elf
python3 3ds/tools/d3ox.py profile --stall --elf build/hello.elf -o build/stall.csv
```

In the console use `:profile` and `:profile --stall` with the same options.
The live command takes up to 128 samples since the previous capture, about
1.28 seconds at 10 ms per tick. A request with no new samples returns the
previous snapshot. USB reads leave the application and timer running.

`--stall` reads a separate snapshot taken when input goes unchecked for
500 ms. It survives recovery and live captures until the next stall or
application launch. A gap that ends between ticks is recorded when input
resumes. If interrupts were masked, there may be no samples during the gap.
Use the peak tick interval to spot late interrupts. An intentional debugger
pause discards the unfinished interval. Monitoring starts at the first
input check and restarts at the first check after resume.

Use the exact application ELF to group samples by function. Without symbols,
the tool counts individual PCs. Percentages are shares of observed samples.
The CSV gives the wrapping microsecond clock, PC, LR, SP, cooperative thread
ID and time since each of the following events on core 0.

- A full input scan or a physical button peek.
- A scheduling decision after yield, sleep, join or thread exit.
- Entry to a wrapped `d3_net_poll()` call. This includes time spent inside it.

An empty age means the event has not been seen. Session peaks include
sampled input ages and completed gaps of at least 500 ms. A large input
age with regular ticks means the timer kept running while the application
went without checking buttons. Compare the other ages and PCs to investigate.

During a stall, hold **L + R + START + SELECT** together for two more
seconds to request a normal exit. Only the next foreground input scan or
console poll can start cleanup. The interrupt never runs an application
callback. If the foreground cannot recover, collect the profile and use
`reset` while the monitor can still service USB. A lockup that blocks
interrupts and foreground polls can also block USB.

### Check the New 3DS barrier

Run `python3 3ds/tools/d3ox.py barrier` or `:barrier` in a live debug session. The command keeps the application running. For each of four consecutive PPI 30 interrupts, compare the requested mask with the [expander](https://www.ti.com/lit/ds/symlink/tca6416a.pdf) output latch and input pins. With a fixed viewing position the low 13 bits alternate between `0x0E0F` and `0x11F0` about 10 ms apart. The readback covers the digital pins only.

In the 2D browser expect `off` and PWM zero. GPIO3.11 is the raw pin state and can be high before the first stereo session. A debugger pause reports `suspended` and cuts the drive until resume. An in-game pause leaves the timer running. Old 3DS models use LCD PWM alone.

On a New 3DS XL, 96 samples in Exozone Racing (268 MHz, L2 off) and Hello 3DOS matched the requested masks at both the latch and pins. The 72 intervals within captures were 9.990–10.009 ms. USB pause and return to the browser both left PWM and GPIO3.11 low.

### Patch read-only memory

Use `write` for writable data or VRAM. To edit the active program's code or constants in RAM, add `--unlock-ro` to that command. Use the address from the matching ELF or map file.

```sh
python3 3ds/tools/d3ox.py write "$ADDRESS" --unlock-ro --file patch.bin
```

The interactive form is `:write ADDRESS --unlock-ro --hex "01 02"`. The host pauses the program, checks the full range, verifies each write and restores the previous pause state on success. A failed patch leaves the program paused. Inspect the bytes before resuming or reload the image to discard all patches. Use an updated [FIRM monitor](#update-the-usb-monitor) and a rebuilt debug image. The option never permits access to FIRM, the inactive menu or runtime tables.

The [Rust examples](../sdk/README.md#rust-examples) and [CPU framebuffer benchmark](../sdk/README.md#measuring-cpu-rendering) can run entirely from USB.

## Transfer files to the console SD

Run `make sdk` in the source tree and choose **START → USB Debug** in the browser. Each command **replaces the running app**, uploads [transfer.3dox](../sdk/examples/transfer.rs) from the host, closes the SD session and returns to USB Ready. No helper file needs to be installed on either card. Save any in-game progress before starting.

```sh
python3 3ds/tools/d3ox.py ls /
python3 3ds/tools/d3ox.py push build/hello.3dox /3dos/hello.3dox
python3 3ds/tools/d3ox.py push assets/ /games/assets/
python3 3ds/tools/d3ox.py pull /games/save.dat ./save.dat
```

Use absolute FAT paths. A trailing slash on a file upload appends the local filename. A directory upload copies its contents recursively and creates missing directories. Downloads take one file. Existing destinations require `--force`. In the interactive console use `:ls`, `:push` and `:pull`, then `:restart` to reload the last debug image.

The host batches uploads into 16 MiB windows. Larger files span multiple launches. The helper closes each temporary file and rereads the uploaded bytes before renaming it. Downloads use the slower 64-byte debug reads and the host checks each window's CRC before publishing the local file. A batch can complete some files before failing. Keep backups. Interrupted updates can leave `XXXXXXXX.TMP` (new data) or `XXXXXXXX.BAK` (previous file) in the target directory. Check both before retrying. FAT cannot guarantee an atomic replacement across power loss.

## Update the USB monitor

For a file format upgrade, install the complete [SD package](../../README.md#quick-start). For a monitor update within v4, start at `USB READY` with matching host tools. These commands update the 3DOS payload and verify its contents after reopening the SD card.

```sh
make build/3dos.firm
python3 3ds/tools/d3ox.py push --force build/3dos.firm /luma/payloads/3dos.firm
python3 3ds/tools/d3ox.py pull /luma/payloads/3dos.firm build/3dos-readback.firm
cmp build/3dos.firm build/3dos-readback.firm
```

After a successful comparison, power off, hold START while powering on and select `3dos.firm` in Luma. Choose **START → USB Debug** to reconnect. USB reset and reload keep the previous monitor in RAM. Leave the root `boot.firm` untouched.

## Standalone USB launch

Use `send` for a one-way launch from USB Ready. It disconnects the monitor. The demonstration app draws a blue ramp.

```sh
python3 3ds/tools/d3ox.py status
python3 3ds/tools/d3ox.py send build/demo.3dox
```

To inspect the upload before starting it, use these commands.

```sh
python3 3ds/tools/d3ox.py send build/demo.3dox --no-run
python3 3ds/tools/d3ox.py status
python3 3ds/tools/d3ox.py run
```

After a failed transfer, send the complete file again. A normal launch requires restarting the loader to upload another file. A zero-length status acknowledgement confirms the launch request. Only the display or an application-specific signal can confirm that the application started.

## Troubleshooting

If a debug application appears frozen, run `python3 3ds/tools/d3ox.py status`. Stop `05` means the application returned from `main`. The loader shows `USB READY` while connected or `USB WAIT` while disconnected. Use `reload` to launch again. A red screen signals a CPU exception. Save `logs` and `regs` before resetting. See the [stop codes](../BOOT.md#debug-handoff).

### Boot error codes

The upper screen shows hexadecimal results. The loader falls back to DSpico if it cannot read or verify the SD menu.

| Code or message | Meaning |
| --- | --- |
| `04` | The menu file or its directory is missing. |
| `20` | ARM9 could not route the external SD slot to ARM11. |
| `30` / `31` / `32` | Short header, invalid descriptor or target, or invalid file size. |
| `33` / `34` | Payload read failed, nonzero segment padding or payload CRC mismatch. |
| `35` | Invalid segment table. Check file offsets, permissions, overlaps and slot bounds. |
| `36` / `37` / `38` | File close failed, volume detach failed, or TMIO did not become idle. |
| `41` / `43` / `45` / `47` | ARM9 mailbox timeout at startup, power, command preparation or parking. |
| `50` / `51` | Slot power error or waiting for a cartridge. |
| `52` | NTR bus command timeout. |
| `53` | Normal-mode ID check failed. The probe tries up to 40 reads for a silent card. LNH firmware reports `800000C2` or `C00000C2`. |
| `54` / `55` | Card identification failed during or after the mode switch. |
| `56` / `58` | Invalid USB reply length or unavailable local initialization data. |
| `USB EVENT RETRY 57` | The DSpico USB event read returned all ones repeatedly after cartridge identification. Record `LAST EVENT`, `LAST SETUP` and `BUS ID`. |
| `60` / `61` / `62` | Unexpected upload state, short USB block or invalid padding. |
| `100`–`13F` | SD initialization failed. Subtract 0x100 to get the hexadecimal command number. |
| `200` + result | FatFs mount or open error, e.g. `20D` means no recognized filesystem. |
| `FF` | Loader panic. |
| `USB WAIT` | Waiting for enumeration. Check the cable, host passthrough, card firmware and microSD. |

### DSpico connection issues

The monitor handles USB bus resets on the core 0 service timer. The host
needs a working USB link to send `reset`. If `cafe:3d05` is missing in a
guest, check the host's USB list and reconnect passthrough first. If the
device is present but libusb reports `BUSY`, let the current client finish.
Reopening a handle cannot restore power or restart the cartridge firmware.

Before USB configuration, an idle interval of 500 ms displays the last nonzero event and setup request. `LAST SETUP` combines bmRequestType, bRequest and wValue. For example, `80060100` requests the device descriptor. `00000000` means no complete request has been observed. During error `57`, a valid `BUS ID` shows the card still answers an independent ID query. `FFFFFFFF` on both reads indicates loss of the cartridge response. The loader waits for the link to recover without issuing another USB INIT.

For error `53` with ID `00000000` or `FFFFFFFF`, the slot saw no usable reply in 40 attempts. Check for `RP2 Boot` (`2e8a:0003`) or an `RPI-RP2` drive on the host. The [LNH firmware](https://github.com/LNH-team/dspico-firmware/blob/472c9d8e9957ad18df367f14b9cc337b9b887e65/src/main.cpp#L126-L160) enters BOOTSEL if it cannot mount the cartridge microSD. Fully power off the console, disconnect USB, insert a readable FAT32 microSD in the DSpico, reconnect USB and start the payload again. USB development requires no 3DOS files on the cartridge microSD. For other IDs or errors `54` and `55`, record the displayed ID and error code together.

If the microSD is already readable and the PC sees `RP2 Boot`, keep USB connected. On the host, identify the cartridge with `picotool info --bus BUS --address ADDR`. Substitute its USB bus and device numbers. If the program name is `DSpico`, try `picotool reboot -a --bus BUS --address ADDR` to restart the cartridge firmware. Retry **USB Debug** from the menu or restart the console after a boot error. Never format the `RPI-RP2` firmware drive.

Physical unplug/replug and repeated warm boots can leave some DSpico firmware versions unresponsive. Disconnect USB and fully power off the console to let the cartridge lose power. The loader initializes USB only once per boot. See [the LNH notice](https://github.com/LNH-team/dspico-usb-examples) and [the upstream IRQ fix proposal](https://github.com/LNH-team/dspico-firmware/pull/29).
