# Optional 3DS Wi-Fi

Applications build with `D3_WIRELESS=none` by default. To enable the
IPv4 TCP interface, set `D3_WIRELESS := wifi` before including the SDK's
`3dos.mk`, or pass `D3_WIRELESS=wifi` when building the app. The SDK
installs these sources with `make sdk`. Enabling Wi-Fi leaves the
bootloader, menu, shared library and other applications unchanged.

See the [Wi-Fi guide](wifi/README.md) for the dependency versions,
blocking and asynchronous APIs, tests and link callbacks. The SDK searches
`refs/research` in the 3DOS checkout for wpa_supplicant and wolfSSL. Set
`HOSTAP` and `WOLF` to use other source directories. The SDK ships the
original integration code. The build obtains Rust dependencies using
the [lockfile](wifi/Cargo.lock). The external C dependencies and toolchains
are supplied separately.

After installing the dependencies, run the optional integration test
from the 3DOS repository root. It builds one app in both modes and boots
the images in the ARM simulator. It uses a synthetic Ethernet link with
no DHCP reply to check asynchronous polling and cancellation.

```sh
make 3ds sdk
PYTHONPATH=3ds/tools:tmp/test-tools python3 3ds/tests/check_wireless.py
```

## Station firmware

The Xtensa station loop handles receive DMA, BSSID filtering, a bounded
frame queue and host commands. Its [mailbox](firmware/exchange.h) is the
boundary with a platform driver. The platform supplies radio startup, the
TX callback, the mailbox and the aligned frame buffers. The entry uses
the windowed ABI at offset zero. The image has no external data section.

Build from this directory with Espressif's
[Linux x86-64 toolchain](https://github.com/espressif/esp-idf/blob/v6.0/tools/tools.json#L181-L187)
on the search path.

```sh
make -C firmware
sha256sum firmware/build/wifi-station.bin
```

The firmware has its own build so that ordinary app changes do not require
the Xtensa compiler. The default SD package contains no wireless payload.
The host and firmware must agree on the mailbox layout. Reserve 16 RX
slots of 1604 bytes each. Keep a matching firmware image with the platform
adapter when building an application.

A New 3DS with a separate platform adapter joined an ESP32-S31 access
point and verified DHCP and 2 MiB TCP echoes over WPA2 and WPA3. The
SDK still needs an adapter for a live connection. TCP calls return
`D3_TCP_OFFLINE` without an active link.
