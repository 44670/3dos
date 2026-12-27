# Wi-Fi on Nintendo 3DS

The [latest SD ZIP](https://github.com/44670/3dos/releases/latest/download/3dos-3ds-copy-to-sd.zip)
includes both the Menu settings app and the ARM library for developers.
Wi-Fi has been tested on New 3DS with the AR6014 reporting BMI version
`0x2300006f`. It supports visible 2.4 GHz networks on channels 1–11 using
WPA2 or WPA3 Personal with CCMP. Keep the 2 Mb/s basic rate enabled on
the access point. The SDK provides IPv4 DNS, TCP and UDP.

## Wi-Fi settings

Extract the ZIP at the root of the SD card. Preserve `3dos/__sys/wifi.dat`
and `3dos/__sys/wifi.seed` on upgrades. On a new card, generate a unique
64-byte seed once from the SD root using Python 3 on your computer.
This command refuses to replace an existing file.

```sh
python3 -c 'import secrets; open("3dos/__sys/wifi.seed", "xb").write(secrets.token_bytes(64))'
```

In Menu choose **START → Wi-Fi**. Select a network with the D-pad or touch,
enter the password and press START to test and save. X rescans the list,
Y opens the saved network and B returns to settings. The password is stored
in clear text. Keep both [per-card files](wifi/README.md#foreground-wi-fi-settings)
on that card.

The browser launches `/3dos/__sys/wifi.3dox` only when you open Wi-Fi
settings. The helper powers down between scans, during password entry and
after testing DHCP. Ordinary applications control their own sessions.

## Build an application without Xtensa

Download [3dos-3ds-copy-to-sd.zip](https://github.com/44670/3dos/releases/latest/download/3dos-3ds-copy-to-sd.zip)
and use the matching SDK source revision linked in the release. After
installing the [normal 3DS SDK prerequisites](../docs/BUILD_AND_TEST.md#building),
run these commands from the 3DOS checkout with the ZIP in that directory.

```sh
make sdk
unzip -jo 3dos-3ds-copy-to-sd.zip 3dos/__sys/libd3wifi.a -d build/sdk/lib
touch build/sdk/lib/libd3wifi.a
make -C 3ds/examples/wifi d3app
```

For your own app, set `D3_WIRELESS := wifi` before including `3dos.mk`.
The default is `none`. The SDK detects `build/sdk/lib/libd3wifi.a`.
To link from another directory pass `D3_WIFI_LIB=/absolute/path/to/libd3wifi.a`.
The archive contains the driver, embedded radio firmware, authentication
and the IPv4 stack. This path needs no Xtensa installation or separate
Wi-Fi dependency builds. The console runs the linked 3DOX. It never
reads the static archive at runtime.

## Use a saved network

The [status example](../examples/wifi/main.c) uses the network selected
in Menu. It displays the connection state and exits with B. Apps can
call `d3_3ds_wifi_open_saved(NULL)` on core 0, use TCP, UDP and DNS
after a successful open, then call `d3_3ds_wifi_close()`.
[`d3_3ds_wifi_status()`](wifi/d3_wifi.h) reads the last observed state
without starting the radio or reading the card. Service the link with
`d3_net_poll(NULL, 0, 0)` between transfers. Use one array for
[TCP](wifi/d3_tcp.h) and [UDP](wifi/d3_udp.h) readiness. Both headers
include [d3_net.h](wifi/d3_net.h) for the shared poll and DNS functions.

After opening a connection, call
[`d3_3ds_wifi_set_tx_rate(20)`](wifi/README.md#select-a-transmit-rate)
to request the nearest supported data rate. The return value is the selected
rate in Mb/s, or a negative error. Closing the session resets the preference.

With an active saved connection, `d3_3ds_wifi_random(out, size)` fills
1 to 256 bytes using the existing session generator on core 0. The return
value is zero on success. Discard the output on any error. This API
does not start the radio or read files.

## Radio ownership

The [platform driver interface](radio.h) reserves one physical radio on
core 0. Call `d3_3ds_radio_claim(stop)` before enabling hardware. A null
callback and a second claim both fail. When finished, drain normal traffic
and call `d3_3ds_radio_release()`. A repeat release is harmless.

The SDK also consumes the callback on normal exit, POWER and a successful
application handoff, including an explicit return to the menu. A failed
image load leaves the current session intact. The callback runs before
the incoming application starts. It must switch off the radio without
waiting on interrupts, files, the console or the event loop. The SDK does
not run driver callbacks in the USB monitor's interrupt handler.

## Station firmware

The [firmware Makefile](firmware/Makefile) builds a single `wifi.bin`
from the startup, transmit and station sources. The ARM11 [SDIO driver](ar6014/boot.h)
reads the console's EEPROM, verifies its checksum and uses the chip's ROM
regulatory database. It checks the uploaded code and mailbox before starting
the wireless CPU. The [station](firmware/station.c) services RX DMA, BSSID
filtering, a 16-slot queue and the [command mailbox](firmware/exchange.h).
A passive scan accepts beacons and rejects transmit commands.

To rebuild the image from the repository root, put the
[Xtensa tools](https://github.com/espressif/crosstool-NG/releases/tag/esp-15.2.0_20251204)
on PATH or set `XTENSA` to the full compiler prefix ending in `xtensa-esp32-elf-`.

```sh
python3 3ds/tools/wifi_release.py --compile
python3 3ds/tools/wifi_release.py --verify
make check-release
```

The [release build](../RELEASING.md) verifies the cache and the pinned source
archives. It links the same image into the settings helper and the application
library. To build the drivers separately, run `make sdk` followed by
`make -C 3ds/wireless/firmware` and `make -C 3ds/wireless/ar6014`. The
[settings example](../examples/menu/wifi/Makefile) uses the resulting
`libd3wifi-settings.a`. A source build can point `D3_WIFI_ADAPTER` at
the absolute path to `station-driver.a`.

To test a custom transport, install the [source dependencies](wifi/README.md#build-and-test)
and run the optional simulator checks from the repository root.

```sh
make 3ds sdk
PYTHONPATH=3ds/tools:tmp/test-tools python3 3ds/tests/check_wireless.py
```

## Hardware references

* Linux v6.12 [ath6kl/target.h](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/ath/ath6kl/target.h#L159-L222),
  [init.c](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/ath/ath6kl/init.c#L1216-L1301)
  and [sdio.c](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/ath/ath6kl/sdio.c#L965-L1057)
  describe the host interest fields, board upload and diagnostic windows.
* Linux [ath5k rate codes](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/ath/ath5k/ath5k.h#L898-L910)
  and [descriptor fields](https://github.com/torvalds/linux/blob/v6.12/drivers/net/wireless/ath/ath5k/desc.h#L234-L257)
  document the related MAC. The [AR6014 memory layout](firmware/layout.h)
  and chip service addresses apply to the checked BMI revision only.
* The Atheros [DataSet IDs](https://chromium.googlesource.com/chromiumos/third_party/atheros/+/d6e9690105064eb4171d986aa4c6c5d9e3056727/files/include/dsetid.h)
  identify the regulatory database. The open [allocator interface](https://github.com/qca/open-ath9k-htc-firmware/blob/e888634a85e7e4e3197b42ab3daa33de5c1744fd/target_firmware/magpie_fw_dev/target/inc/allocram_api.h)
  describes allocation within an explicit or default RAM extent.
