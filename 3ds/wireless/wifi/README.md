# Wi-Fi station and TCP client

Applications include [d3_tcp.h](d3_tcp.h). One foreground thread on core 0
owns four outgoing IPv4 TCP sockets with 8 KiB buffers in each direction.
The stack handles DHCPv4, ARP and DNS A queries. Pass a hostname or IPv4
literal and a separate port. IPv6 literals return `D3_TCP_INVALID`.
Applications that need TLS must provide it separately.

## Select Wi-Fi when building an app

The default `D3_WIRELESS=none` needs no wireless dependencies or driver.
Set `D3_WIRELESS := wifi` before including the SDK rules, or select it
on the Make command line. Only this app gets `D3_WIRELESS_WIFI=1`, the
include path and linker inputs. Switching modes needs no clean build.

```make
D3_APP := client
D3_SOURCES := main.c
D3_SDK := /path/to/sdk
D3_WIRELESS ?= none
include $(D3_SDK)/3dos.mk
```

For an SDK without built-in wireless rules, extract the source kit in the
application directory and add `include 3ds/wireless/wireless.mk` after
`3dos.mk`. See [wireless.mk](../wireless.mk). Build with the dependencies
listed below.

```sh
make d3app
make d3app D3_WIRELESS=wifi HOSTAP=/path/to/wpa_supplicant-2.12.2 WOLF=/path/to/wolfssl
make d3app D3_WIRELESS=none
```

Guard the include and calls with `#ifdef D3_WIRELESS_WIFI` for a common
source tree. A port can set `D3_WIFI_SOURCES` to additional driver C or
object files for Wi-Fi builds. The source kit contains the protocol stack.
The target supplies a radio adapter. TCP calls return `D3_TCP_OFFLINE`
until the link starts. Building an app never starts the radio or supplies
network credentials.

## Use the network saved in Menu

Applications can read [Wi-Fi status](d3_wifi.h) and use the saved network.
The settings app in Menu owns discovery, password entry, profile changes
and deletion. Reading status performs no I/O and never starts the radio.

```c
#include "d3_tcp.h"
#include "d3_wifi.h"

int lookup_example(uint32_t *address)
{
    int rc = d3_3ds_wifi_open_saved(NULL);
    if (rc < 0) return rc;
    rc = d3_dns_resolve_ipv4("example.com", address, 1, 5000);
    d3_3ds_wifi_close();
    return rc;
}
```

Open on core 0 at the point where the application needs a connection.
It blocks through association and DHCP. An optional cancellation callback
may service input while joining. Keep it out of network calls. Use
`d3_tcp_poll(NULL, 0, 0)` regularly while idle. Close sockets before closing
the link. Repeated closes are safe. A second open on a live link returns
`D3_TCP_BUSY`.

| `d3_3ds_wifi_status()` | Meaning |
| --- | --- |
| `D3_WIFI_OFF` | No active session |
| `D3_WIFI_CONNECTING` | Joining or waiting for DHCP |
| `D3_WIFI_ONLINE` | The current link has an IPv4 lease |
| `D3_WIFI_DISCONNECTED` | The link was lost or the last attempt failed |
| `D3_WIFI_NOT_CONFIGURED` | Open found no saved network |

The status reflects the last network service pass. An IPv4 lease alone
does not establish Internet access. Opening advances the per-card seed
without changing the profile. On a build without a saved-network adapter,
open returns `D3_TCP_OFFLINE` without reading the card. A custom transport
can continue to use `wifi_net_attach` and the TCP API independently.

## Resolve a name to IPv4

Call `d3_dns_resolve_ipv4` on the foreground thread for a standalone
lookup. The return value is the number of distinct addresses copied, up to
eight. Each word is in network byte order and can be assigned directly to
`sin_addr.s_addr`. Pass a capacity of one when only the first address is needed.

```c
#include <stdio.h>
#include "d3_tcp.h"

int lookup(void)
{
    uint32_t ip;
    int n = d3_dns_resolve_ipv4("example.com", &ip, 1, 5000);
    if (n < 0) return n;
    const unsigned char *b = (const unsigned char *)&ip;
    printf("%u.%u.%u.%u\n", b[0], b[1], b[2], b[3]);
    return 0;
}
```

Pass an ASCII hostname, optionally with a trailing dot, or a dotted IPv4
literal. A literal skips DNS. A positive timeout in milliseconds covers
DHCP and resolution. A failed call leaves the output untouched. Errors
include `D3_TCP_INVALID`, `D3_TCP_OFFLINE`, `D3_TCP_BUSY`, `D3_TCP_TIMEOUT`
and `D3_TCP_RESOLVE`. The blocking lookup services pending traffic and
uses its own query slot. All four TCP slots remain available. For
nonblocking connections, pass the hostname to `d3_tcp_connect_async`
directly and poll for completion.

## Foreground event loop

`d3_tcp_connect_async` copies the host name and returns a positive handle
without sending a packet. Call `d3_tcp_poll` regularly, including during DHCP.
Setup expires after 30 seconds. This example checks one pending connection
per frame. The caller keeps the handle on success and closes it on every
error or cancellation.

```c
#include "d3_tcp.h"

int connection_step(int fd)
{
    d3_pollfd p = {.fd = fd, .events = D3_POLLOUT};
    int n = d3_tcp_poll(&p, 1, 0);
    if (n < 0) return n;
    if (p.error) return p.error;
    if (p.revents & D3_POLLHUP) return D3_TCP_CLOSED;
    return (p.revents & D3_POLLOUT) != 0;
}
```

For example, start with `int fd = d3_tcp_connect_async("echo.test", 80)`
and check for a negative result before calling `connection_step(fd)`.
After connecting, request `D3_POLLIN` for reads and `D3_POLLOUT` only
while data is waiting to be sent. Pass zero to send and receive for
nonblocking operation. Retry `D3_TCP_AGAIN` on a later pass. Drain any
unread data on `D3_POLLHUP`. Errors in individual entries are in
`p.error`. A negative poll result applies to the whole call.

Poll returns the number of ready entries. A zero timeout processes up
to four incoming frames and one egress pass. A positive timeout waits up
to that many milliseconds and -1 waits indefinitely. A timeout leaves
connections intact. Use `d3_tcp_poll(NULL, 0, 0)` to service an idle link.

## Local TCP endpoint

`d3_tcp_getsockname(fd, &address, &port)` reads the local endpoint of a
TCP handle without polling the network. Both fields use network byte order.
For example, a socket wrapper can pass `&local.sin_addr.s_addr` and
`&local.sin_port` directly. The port supplied to `d3_tcp_connect` still
uses host byte order.

The result is zero once the first SYN has an assigned endpoint, including
while the handshake is pending. DHCP and DNS waits return `D3_TCP_AGAIN`.
An invalid or already released handle on a live link returns
`D3_TCP_INVALID`. Both pointers must be valid. Errors preserve the
previous values in both fields.

## Blocking calls

```c
#include "d3_tcp.h"

int send_all(int fd, const void *data, size_t length)
{
    const uint8_t *p = data;
    while (length) {
        int n = d3_tcp_send(fd, p, length, 3000);
        if (n <= 0) return n;
        p += n;
        length -= n;
    }
    return 0;
}
```

Call `d3_tcp_connect("192.168.4.1", 3737, 6000)` for the echo fixture.
A hostname uses the DNS server offered by DHCP. Connect requires a positive
timeout in milliseconds. Both send and receive can transfer fewer bytes than
requested. A send counts bytes accepted into the local TCP buffer. Receive
returns zero at EOF for a nonempty buffer. A zero I/O timeout polls once and
returns `D3_TCP_AGAIN` if no progress is possible. Close invalidates the
handle. Continue polling to complete the FIN exchange. The stack reclaims
unacknowledged closes after 30 seconds.

## Build and test

Run from the repository root or a freshly extracted kit. Use a fresh build
directory when updating a kit since the archive has reproducible timestamps.
The native tests use a C compiler, Rust with Cargo, OpenSSL and libslirp
development files. The ARM builds use devkitARM, the 3DS mbedTLS port,
Rust nightly with rust-src, autoconf, automake, libtool and qemu-arm.

```sh
WIFI=3dos/wifi
test -f "$WIFI/port.mk" || WIFI=3ds/wireless/wifi
mkdir -p refs/research
curl -fL https://w1.fi/releases/wpa_supplicant-2.12.2.tar.gz -o refs/research/wpa.tar.gz
echo '69355cba5418b1beefbb0ab1dee8516ad863b19abab942b22535b6cd113012c5  refs/research/wpa.tar.gz' | sha256sum -c -
tar -xzf refs/research/wpa.tar.gz -C refs/research
make -j4 -f "$WIFI/port.mk" check
git clone --depth 1 --branch v5.9.6-stable https://github.com/wolfSSL/wolfssl.git refs/research/wolfssl
test "$(git -C refs/research/wolfssl rev-parse HEAD)" = e45c9bb894c69176b7c1b8c45aa04fbe258a3370
make -j4 -f "$WIFI/port.mk" arm check-arm check-arm-tcp
```

Use `HOSTAP` and `WOLF` as Make variables to select existing source trees.
Cargo locks [smoltcp](https://docs.rs/smoltcp/0.14.0/smoltcp/) and its
dependencies. The native builds use OpenSSL. The ARM builds use wolfCrypt
with an mbedTLS HMAC-DRBG seeded by the platform. The tests run the upstream
[hostapd authenticator](https://w1.fi/hostapd/) in memory, exercise both
personal modes, mixed-mode selection, group rekeying and protected frames,
and connect through a local virtual Ethernet link to a loopback TCP server.
The peer drops a SYN and a data segment and withholds a DNS reply while a
second client completes an HTTP request. Tests also cover negative DNS
answers, cancellation, four simultaneous sockets, TX backpressure,
clock wrap, link loss and closing with an unresponsive peer.
The ARM guest uses Linux system calls only in the test harness.

## Driver integration

For saved-network apps, set `D3_WIFI_ADAPTER` to an ARM archive implementing
[the adapter interface](adapter.h). The SDK reserves the radio, validates
the profile and hands temporary credentials and a fresh seed to the adapter.
It clears the buffers on return and calls the adapter's stop function on
failed startup, close, exit and successful handoff. A handoff can run with
interrupts masked. Always bound any pending work and turn off the hardware
even if the AP is unreachable. The settings app uses a separate adapter.

For a custom build, link the `port.mk` outputs `$(ARM_STATION)`, `$(ARM_NET)`
and `$(ARM_LIBS)` in a linker group. Exclude the test programs. The security
state machines use [wpa_supplicant](https://w1.fi/wpa_supplicant/). The
target supplies a clock, a secure entropy source and frame I/O.

1. Pass 64 fresh bytes from a cryptographically secure generator to
   `wifi_entropy_begin` for each session. It clears the input. Fail closed if
   entropy is unavailable. Never reuse a seed or resume an old key state.
2. Call `wifi_join` with the station address, known channel, SSID, passphrase,
   mode and the two callbacks in [station.h](station.h). Clear the caller's
   passphrase buffer after the call. The mode selects WPA2-Personal PSK
   or WPA3-Personal SAE group 19. Both use CCMP-128. SAE requires PMF and
   accepts H2E or hunting-and-pecking. There is no automatic downgrade.
3. Provide verified, unfragmented three-address frames without FCS or DMA
   padding. The hardware handles ACK and retry timing. Keep calling
   `wifi_step` and `wifi_receive` until `WIFI_ONLINE`. Set the BSSID before
   authentication and then set the assigned association ID.
4. Implement [netif.h](netif.h) with a wrapping millisecond clock. On each
   read, service the station and return one complete Ethernet II frame,
   zero when idle, or a negative result on link loss. Write with
   `wifi_transmit`. Call `wifi_net_start` with a fresh nonzero random seed.
   Drivers that need to wait for TX completion can use `wifi_net_attach`
   with a readiness callback. It must also advance pending work when reads
   are deferred. Keep callbacks bounded because they run on the calling
   thread. Avoid reentering the TCP API. `wifi_net_poll` reports 1 when
   DHCP has configured IPv4, 0 while acquiring and a negative error on loss.
5. On a normal disconnect, finish pending TX, call `wifi_notify_leave`
   once while the station still owns its keys and drain the final send.
   Stop the hardware even if delivery fails. On every shutdown call
   `wifi_net_stop`, `wifi_leave` and `wifi_entropy_end`. Reopen sockets
   after reconnecting.

## Foreground Wi-Fi settings

The [settings app](setup/main.c) uses the [driver interface](setup/setup.h)
for passive scanning and a DHCP test. The driver supplies FCS-checked
beacons to `wifi_scan_beacon` and reports supported networks through
`setup_found`. Discovery neither authenticates nor sends probe requests.
Release the radio on each return, including errors and cancellation.

The [profile reader](setup/profile.h) accepts one versioned 104-byte
record in `/3dos/__sys/wifi.dat`. The password is stored in clear text.
The installer must provide a distinct 64-byte OS-generated seed on each
card in `/3dos/__sys/wifi.seed`. The app advances the seed before testing
a connection. A missing, invalid or unwritable seed prevents the attempt.
No settings or seed file belongs in the source kit.

The current scope is one visible infrastructure network, legacy rates,
IPv4 and outgoing TCP. There is no roaming, enterprise authentication,
TKIP, public UDP interface or TCP listener. The portable tests do not
exercise a physical radio.

## Public implementation references

Linux v6.12 documents [association rates](https://github.com/torvalds/linux/blob/v6.12/net/mac80211/mlme.c#L1262-L1294),
[association comeback timing](https://github.com/torvalds/linux/blob/v6.12/net/mac80211/mlme.c#L5815-L5833),
[local disconnect](https://github.com/torvalds/linux/blob/v6.12/net/mac80211/mlme.c#L6963-L6976),
[Ethernet address mapping](https://github.com/torvalds/linux/blob/v6.12/net/wireless/util.c#L599-L678),
[CCMP fields](https://github.com/torvalds/linux/blob/v6.12/net/mac80211/wpa.c#L318-L413)
and [BIP fields](https://github.com/torvalds/linux/blob/v6.12/net/mac80211/wpa.c#L794-L820).
The supplicant distinguishes the [SAE H2E membership selector](https://android.googlesource.com/platform/external/wpa_supplicant_8/+/refs/heads/main/wpa_supplicant/events.c#1051)
from required legacy data rates.
