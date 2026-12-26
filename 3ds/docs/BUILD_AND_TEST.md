# Build and test 3DOS

Run these commands from the root of the 3DOS source tree. To install the prebuilt SD package, follow the [quick start](../../README.md#quick-start).

## Building

Run `cargo test --offline --locked` or `make` for the shared SDK. Both use only the host Rust toolchain.

The 3DS build uses GNU Make, Python 3, Rust nightly with `rust-src`, and devkitARM. It was tested on Linux with rustc 1.98.0-nightly (d1fc603d1) and devkitARM GCC 15.2.0. Override `DEVKITARM` if it is installed outside `/opt/devkitpro/devkitARM`. Cargo may need network access on the first build to compile the Rust core library.

```sh
rustup component add --toolchain nightly rust-src
make -j2 3ds
make sdk
```

Run `make race` to build [Exozone Racing](../examples/race/README.md). The game and SD ZIP builds also need devkitPro's `3ds-dev` and `3ds-zlib` packages, NumPy and SciPy. Set `DEVKITPRO` for a custom installation.

To build the installable ZIP, clone [wemu](https://github.com/44670/wemu) into `../wemu-public-git` and run `make release` with Python 3.11 or later. You can also [build and publish on GitHub](../RELEASING.md#build-on-github) or [rebuild a release](../RELEASING.md#rebuild-a-release).

Run `make build/3dos.firm` to build the Luma payload alone. It includes the [USB debugger](USB_DEBUG.md#test-the-usb-route).

### Optional Wi-Fi

App developers can [extract `3dos/__sys/libd3wifi.a` from the latest SD ZIP](../wireless/README.md#build-an-application-without-xtensa)
and link it without installing Xtensa. Application builds default to `D3_WIRELESS=none`. To use the experimental
[IPv4 sockets](../wireless/wifi/README.md), set `D3_WIRELESS := wifi`
before including `3dos.mk` or run `make d3app D3_WIRELESS=wifi` in the app.
The [status example](../examples/wifi/main.c) opens the network saved in
Menu. It displays the connection state and closes Wi-Fi on exit. For
driver setup and the separate **START → Wi-Fi** settings app, see
[wireless setup](../wireless/README.md). TCP and [UDP](../wireless/wifi/README.md#udp-datagrams)
share `d3_net_poll` and [IPv4 lookup](../wireless/wifi/README.md#resolve-a-name-to-ipv4).
Both have a `getsockname` operation for the local address and port.

### Pack a 3DOX image

The [SDK build rules](../sdk/3dos.mk) package applications automatically. For a custom build, link an ARM-state entry at `0x20100000` with the entry instruction first. To build a custom menu, use `D3_MENU := 1` as in the [menu Makefile](../examples/menu/Makefile). Convert the result to a flat binary before wrapping it. See [the demo](../examples/demo.S), [the linker script](../examples/demo.ld) and the [handoff contract](../BOOT.md).

```sh
python3 3ds/tools/d3ox.py pack build/demo.bin build/test.3dox --bss-from-elf build/demo.elf
python3 3ds/tools/d3ox.py info build/test.3dox
```

The [v4 packer](../BOOT.md#load-segments) infers the image role from the ELF entry. It checks the flat binary against each initialized `PT_LOAD` segment and uses the linked virtual address as the destination. Collect all zero-initialized data in the writable `.bss` output section. Use a separate writable `NOLOAD` section named `.noinit` or `.noinit.*` for [untouched reservations](../BOOT.md#bss-and-noinit). The `info` command shows the complete static RAM span including these ranges. Each segment with initial data starts at a 512-byte file boundary regardless of its RAM alignment.

For a raw binary without an ELF, supply `--menu` only for a menu, `--bss-size` in bytes and, if there is an alignment gap, `--bss-offset` relative to the selected load address. The default offset for a nonempty BSS is the payload length. Omitting all BSS options declares an empty BSS.

Use a same-name [ARGB1555 bitmap](../sdk/README.md#application-icons) to embed an icon. The loader and host tools accept only v4 images. The loader clears only the declared BSS immediately before entry. Explicitly initialize other buffers before use.

## Verification

Use the [local ARM simulator](../tests/README.md) for single-app runs, scripted input, screenshots and SD images with disposable writes. Install Unicorn, then run Hello 3DOS for two frames and save the final screens. Choose a new output directory for each run.

```sh
python3 -m pip install --target tmp/test-tools unicorn==2.1.4
python3 3ds/tools/d3sim.py build/hello.3dox --frames 2 --out-dir tmp/keys
```

Run the test suite and check the SD release with the sibling wemu checkout.

```sh
make test
make check-release
```

The tests include native Rust tests and the ARM946E-S and ARM11 MPCore binaries from the FIRM sections. They run Rust and C applications through the loader. The harness maps the shared FCRAM mailbox. SDK tests back the 508 KiB AXI scratch range after boot. A [dual-core fixture](../tests/test_mp.py) checks the separate core 1 release word. It models SD reads and writes, DSpico transfers, USB, the touch ADC, CSND, display counters, model probes, clock acknowledgement and PL310 register operations. Tests trace direct load addresses, inject storage failures, deliver IRQ and abort exceptions and exercise the host transport. With `dosfstools` installed the suite also formats disposable FAT16 and FAT32 images and checks them with `fsck.fat -n`. The models omit physical cache contents, electrical timing, analog signals, the full RP2040 firmware, the USB host controller and the console boot ROMs.

`make test` also builds local SDK, SD and portable test archives. The single release download is `build/3dos-3ds-copy-to-sd.zip`. `make check-release` checks its exact file list, binaries and notices, then boots the packaged FIRM and applications in the ARM model.
