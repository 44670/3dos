# USB debugging with DSpico

Use a DSpico cartridge to load applications, inspect a running game or transfer files to the console SD card. Run the host commands from the root of the 3DOS source tree.

## Test the USB route

1. On Linux, install the libusb 1.0 shared library. Use a checkout or extract `/3dos/3dos-source.zip` on the computer and open the extracted `3dos` directory. The Python host tools need no additional packages. Run `make` with the [build dependencies](BUILD_AND_TEST.md#building) to build the examples, or use an existing v3 image.
2. Insert a DSpico with a USB data port, a readable FAT32 microSD and LNH-compatible firmware with USB commands. Plug it into a trusted computer with a data cable. The loader accepts privileged native code without authentication.
3. In the [3DOS browser](../../README.md#quick-start), press **START**, select **USB Debug** and press **A**. A failed probe leaves the browser available. A successful probe enters `USB WAIT`.
4. If you use a VM, pass device `cafe:3d05` through to the guest. When the host configures the device, the loader shows `USB READY` and dims both screens.

For a dedicated development setup, run `make build/3dos-usb.firm` and copy the result to `/luma/payloads/3dos-usb.firm`. Select it in Luma to skip the SD menu and go straight to USB. It can coexist with the regular payload. Both USB paths wait for a host upload on debug reset.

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

For separate invocations, use `reload` on the first debug launch and every USB replacement. The host verifies the running image size and CRC. Both application and menu images can be explicitly uploaded from the computer. A menu uploaded over USB waits for input before scanning the SD card. Press **X** or **A**, or tap the file list, to open `/3dos`.

```sh
python3 3ds/tools/d3ox.py reload build/hello.3dox
python3 3ds/tools/d3ox.py command state
python3 3ds/tools/d3ox.py logs
python3 3ds/tools/d3ox.py reload build/menu.3dox
python3 3ds/tools/d3ox.py reset
```

The [Rust examples](../sdk/README.md#rust-examples) and [CPU framebuffer benchmark](../sdk/README.md#measuring-cpu-rendering) can run entirely from USB.

## Transfer files to the console SD

Run `make sdk` in the source tree and enter USB Debug from the browser or the dedicated payload. Each command **replaces the running app**, uploads [transfer.3dox](../sdk/examples/transfer.rs) from the host, closes the SD session and returns to USB Ready. No helper file needs to be installed on either card. Save any in-game progress before starting.

```sh
python3 3ds/tools/d3ox.py ls /
python3 3ds/tools/d3ox.py push build/hello.3dox /3dos/hello.3dox
python3 3ds/tools/d3ox.py push assets/ /games/assets/
python3 3ds/tools/d3ox.py pull /games/save.dat ./save.dat
```

Use absolute FAT paths. A trailing slash on a file upload appends the local filename. A directory upload copies its contents recursively and creates missing directories. Downloads take one file. Existing destinations require `--force`. In the interactive console use `:ls`, `:push` and `:pull`, then `:restart` to reload the last debug image.

The host batches uploads into 16 MiB windows. Larger files span multiple launches. The helper closes each temporary file and rereads the uploaded bytes before renaming it. Downloads use the slower 64-byte debug reads and the host checks each window's CRC before publishing the local file. A batch can complete some files before failing. Keep backups. Interrupted updates can leave `XXXXXXXX.TMP` (new data) or `XXXXXXXX.BAK` (previous file) in the target directory. Check both before retrying. FAT cannot guarantee an atomic replacement across power loss.

## Update the USB monitor

Start at `USB READY` with the matching host tools and a local build of `3dos-usb.firm`. The following commands replace only the 3DOS USB payload and verify its contents after reopening the SD card.

```sh
python3 3ds/tools/d3ox.py push --force build/3dos-usb.firm /luma/payloads/3dos-usb.firm
python3 3ds/tools/d3ox.py pull /luma/payloads/3dos-usb.firm build/usb-readback.firm
cmp build/3dos-usb.firm build/usb-readback.firm
```

After a successful comparison, power off, hold START while powering on and select `3dos-usb.firm` in Luma. USB reset and reload keep the previous monitor in RAM. Leave the root `boot.firm` untouched.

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

The upper screen shows hexadecimal results. In `3dos.firm` a missing or invalid menu leads to the DSpico path. The USB-only build skips the SD checks. Neither loader executes a rejected image.

| Code or message | Meaning |
| --- | --- |
| `04` | The menu file or its directory is missing. |
| `20` | ARM9 could not route the external SD slot to ARM11. |
| `30` / `31` / `32` | Short header, invalid header, or invalid file size. |
| `33` / `34` | Payload read failed or payload CRC mismatch. |
| `35` | Invalid BSS offset or length. Check payload overlap and the bounds of the selected image slot. |
| `36` / `37` / `38` | File close failed, volume detach failed, or TMIO did not become idle. |
| `41` / `43` / `45` / `47` | ARM9 mailbox timeout at startup, power, command preparation or parking. |
| `50` / `51` | Slot power error or waiting for a cartridge. |
| `52` | NTR bus command timeout. |
| `53` | Normal-mode ID check failed. The USB debugger displays `RETRY DSPICO` and keeps probing for a silent card. Other invalid IDs stop the boot. LNH firmware reports `800000C2` or `C00000C2`. |
| `54` / `55` | Card identification failed during or after the mode switch. |
| `56` / `58` | Invalid USB reply length or unavailable local initialization data. |
| `USB EVENT RETRY 57` | The DSpico USB event read returned all ones repeatedly after cartridge identification. Record `LAST EVENT`, `LAST SETUP` and `BUS ID`. |
| `60` / `61` / `62` | Unexpected upload state, short USB block or invalid padding. |
| `100`–`13F` | SD initialization failed. Subtract 0x100 to get the hexadecimal command number. |
| `200` + result | FatFs mount or open error, e.g. `20D` means no recognized filesystem. |
| `FF` | Loader panic. |
| `USB WAIT` | Waiting for enumeration. Check the cable, host passthrough, card firmware and microSD. |

### DSpico connection issues

Before USB configuration, an idle interval of 500 ms displays the last nonzero event and setup request. `LAST SETUP` combines bmRequestType, bRequest and wValue. For example, `80060100` requests the device descriptor. `00000000` means no complete request has been observed. During error `57`, a valid `BUS ID` shows the card still answers an independent ID query. `FFFFFFFF` on both reads indicates loss of the cartridge response. The loader waits for the link to recover without issuing another USB INIT.

For error `53` with ID `00000000` or `FFFFFFFF`, the slot saw no usable reply in 40 attempts. Check for `RP2 Boot` (`2e8a:0003`) or an `RPI-RP2` drive on the host. The [LNH firmware](https://github.com/LNH-team/dspico-firmware/blob/472c9d8e9957ad18df367f14b9cc337b9b887e65/src/main.cpp#L126-L160) enters BOOTSEL if it cannot mount the cartridge microSD. Fully power off the console, disconnect USB, insert a readable FAT32 microSD in the DSpico, reconnect USB and start the payload again. USB development requires no 3DOS files on the cartridge microSD. For other IDs or errors `54` and `55`, record the displayed ID and error code together.

If the microSD is already readable and the debugger shows `RETRY DSPICO`, keep USB connected. On the host, identify the cartridge with `picotool info --bus BUS --address ADDR`. Substitute its USB bus and device numbers. If the program name is `DSpico`, try `picotool reboot -a --bus BUS --address ADDR` to restart the cartridge firmware. The debugger keeps probing while it waits. Never format the `RPI-RP2` firmware drive.

Physical unplug/replug and repeated warm boots can leave some DSpico firmware versions unresponsive. Disconnect USB and fully power off the console to let the cartridge lose power. The loader initializes USB only once per boot. See [the LNH notice](https://github.com/LNH-team/dspico-usb-examples) and [the upstream IRQ fix proposal](https://github.com/LNH-team/dspico-firmware/pull/29).
