# Wi-Fi station and IPv4 sockets

Include [d3_tcp.h](d3_tcp.h) for TCP and [d3_udp.h](d3_udp.h) for UDP.
Both include [d3_net.h](d3_net.h) for DNS, errors and `d3_net_poll`.
One foreground thread on core 0 owns four outgoing TCP sockets with
8 KiB buffers in each direction and four independent UDP sockets.
The stack handles DHCPv4, ARP and DNS A queries. TCP accepts a hostname
or IPv4 literal and a separate port. IPv6 literals return `D3_TCP_INVALID`.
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

[Install the prebuilt ARM archive from the latest SD ZIP](../README.md#build-an-application-without-xtensa)
to build without Xtensa, wpa_supplicant or wolfSSL source trees.

```sh
make d3app D3_WIRELESS=wifi
make d3app D3_WIRELESS=none
```

Guard the include and calls with `#ifdef D3_WIRELESS_WIFI` for a common
source tree. To opt into a [source build](#build-and-test), pass
`D3_WIFI_LIB=` and supply a [driver](#driver-integration).
A port can set `D3_WIFI_SOURCES` to additional driver C or object files.
Opening a saved connection without an adapter returns `D3_NET_OFFLINE`.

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
`d3_net_poll(NULL, 0, 0)` regularly while idle. Close sockets before closing
the link. Repeated closes are safe. A second open on a live link returns
`D3_NET_BUSY`.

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
open returns `D3_NET_OFFLINE` without reading the card. A custom transport
can continue to use `wifi_net_attach` and the socket APIs independently.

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
include `D3_NET_INVALID`, `D3_NET_OFFLINE`, `D3_NET_BUSY`, `D3_NET_TIMEOUT`
and `D3_NET_RESOLVE`. The blocking lookup services pending traffic and
uses its own query slot. All eight application slots remain available. For
nonblocking connections, pass the hostname to `d3_tcp_connect_async`
directly and poll for completion.

Use `d3_dns_start_ipv4(host, timeout_ms)` for a standalone lookup in an
interactive application. It copies the name and returns a positive ID.
Call `d3_dns_poll_ipv4(id, addresses, capacity)` until the result differs
from `D3_NET_AGAIN`. Each call does at most one service pass and releases
the network before returning. The caller can run its input loop or yield
between passes. A successful result uses the same count and byte order
as the blocking API. Invalid output arguments leave the request pending.

There is one standalone slot. Use `d3_dns_cancel(id)` when abandoning a
request. A cancelled or completed ID becomes invalid. The TCP and UDP
poll array does not accept lookup IDs.

## Foreground event loop

`d3_net_poll` accepts TCP and UDP handles in the same `d3_pollfd` array.
Use it once per frame with timeout zero. The event bits and return values
are the same for both transports. A single deadline covers the whole array.
Each handle is unique until closed. A stale handle sets `D3_POLLNVAL`.
Existing `D3_TCP_*` errors have the same values as the shared `D3_NET_*` errors.

`d3_tcp_connect_async` copies the host name and returns a positive handle
without sending a packet. Call `d3_net_poll` regularly, including during DHCP.
Setup expires after 30 seconds. This example checks one pending connection
per frame. The caller keeps the handle on success and closes it on every
error or cancellation.

```c
#include "d3_tcp.h"

int connection_step(int fd)
{
    d3_pollfd p = {.fd = fd, .events = D3_POLLOUT};
    int n = d3_net_poll(&p, 1, 0);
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
connections intact. Use `d3_net_poll(NULL, 0, 0)` to service an idle link.

## UDP datagrams

Call `d3_udp_open(0)` for an ephemeral port or pass a fixed port to receive
unsolicited datagrams. Opening is immediate, even during DHCP. A port already
in use, the DHCP client port 68 or a fifth UDP socket returns `D3_NET_BUSY`.
Close with `d3_udp_close(fd)` to discard queued packets and release the port.

This example checks both open sockets and tries one UDP reply. The caller
handles the TCP event bits. The example drops the reply if the transmit
queue is busy. To retry, retain the payload and endpoint until `D3_POLLOUT`.

```c
#include "d3_udp.h"

int reply_if_ready(int tcp, int udp, uint16_t *tcp_events)
{
    d3_pollfd fds[2] = {
        {.fd = tcp, .events = D3_POLLIN},
        {.fd = udp, .events = D3_POLLIN},
    };
    int n = d3_net_poll(fds, 2, 0);
    if (n < 0) return n;
    *tcp_events = fds[0].revents;
    if (fds[1].error) return fds[1].error;
    if (!(fds[1].revents & D3_POLLIN)) return D3_NET_AGAIN;

    uint8_t data[D3_UDP_MAX_PAYLOAD];
    uint32_t address;
    uint16_t port;
    n = d3_udp_recvfrom(udp, data, sizeof(data), &address, &port, 0);
    if (n < 0) return n;
    return d3_udp_sendto(udp, data, n, address, port, 0);
}
```

| API | IPv4 word | Port |
| --- | --- | --- |
| `d3_dns_resolve_ipv4` | Network order | — |
| `d3_udp_open` and TCP connect | — | Host order |
| `d3_udp_sendto` and `d3_udp_recvfrom` | Network order | Host order |
| `d3_udp_getsockname` and `d3_tcp_getsockname` | Network order | Network order |

Each UDP socket has space for four received datagrams and one queued
transmit. A successful send accepts one complete datagram. Delivery,
ordering and duplicate suppression are up to the application. Send at
most 1472 bytes per packet on the 1500-byte IPv4 link. A longer path
with a smaller MTU may require shorter messages. IP fragmentation and
multicast group membership are unsupported.

An empty datagram returns zero and sets `D3_POLLIN` like any other packet.
If the buffer is too small, receive discards that datagram and returns
`D3_NET_MSGSIZE` without changing the buffer or source fields. Either
source pointer can be NULL. A zero timeout tries once and returns
`D3_NET_AGAIN` if the operation would block. A positive timeout waits
up to that many milliseconds. When idle, continue servicing the link.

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
handle. Continue polling to complete the FIN exchange. A new connection
uses a free slot first. If all four slots are occupied, it prefers a
closed handle whose peer has acknowledged all data and the FIN. If the
final FIN or its ACK is missing, the stack can reuse the slot three
seconds after close, provided the send queue is empty. Outstanding
application data keeps the full 30-second grace period.

## Select a transmit rate

After a successful `d3_3ds_wifi_open_saved()`, call
`int d3_3ds_wifi_set_tx_rate(int mbps)` on core 0. The default is 2 Mb/s
CCK. The OFDM choices are 6, 9, 12, 18, 24, 36, 48 and 54 Mb/s. Only
rates supported by both the chip and the selected access point qualify.
The nearest available rate wins, with ties going to the lower rate.

```c
int selected = d3_3ds_wifi_set_tx_rate(20);  // 18 when available
```

The return value is the selected physical rate in Mb/s. Pass zero to
restore the default. Negative input returns `D3_NET_INVALID`. Without an
active saved session the call returns `D3_NET_OFFLINE`. An error leaves
the last selection intact. Only subsequent data frames use the new rate.
This setting leaves management traffic and the receive path unchanged.
Closing Wi-Fi discards it. Application throughput also depends on signal
quality, retries and SDIO transfers.

## Build and test

Run from the repository root or a freshly extracted kit. Use a fresh build
directory when updating a kit since the archive has reproducible timestamps.
The native tests use a C compiler, Rust with Cargo, OpenSSL and libslirp
development files. The ARM builds use devkitARM, the 3DS mbedTLS port,
Rust nightly with rust-src, autoconf, automake, libtool and qemu-arm.

```sh
WIFI=3ds/wireless/wifi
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
answers, cancellation, four simultaneous TCP and four UDP sockets, TX
backpressure, clock wrap, link loss and closing with an unresponsive peer.
Another peer acknowledges the final byte and FIN but keeps its end open
until the next connection arrives. The tests also block transmission
during close and verify that pending application bytes keep their slot
after drained sockets become available.
The local UDP peer verifies the datagram checksum and reflects empty,
odd-length and maximum-size payloads. Two back-to-back batches verify
that the client drains buffered datagrams first. A separate test binds an
application to an in-flight DNS source port and checks both reply paths.
The ARM guest uses Linux system calls only in the test harness.

## Driver integration

For a custom saved-network driver, set `D3_WIFI_ADAPTER` to an ARM archive implementing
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
   thread. Avoid reentering the network API. Use `d3_net_poll(NULL, 0, 0)`
   to advance DHCP. `wifi_net_status()` reports 1 with an IPv4 lease,
   0 while acquiring and a negative error on loss.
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

After a successful `d3_3ds_wifi_open_saved`, applications can obtain 1 to
256 fresh bytes on core 0 with `d3_3ds_wifi_random(out, size)`. The call
uses the adapter's running HMAC DRBG. It returns zero on success,
`D3_NET_INVALID` for a null pointer or invalid size, and `D3_NET_OFFLINE`
if the saved session or generator is unavailable. Discard output on error.
Closing the session releases this source of randomness.

The current scope is one visible infrastructure network, legacy rates,
IPv4, outgoing TCP and UDP. There is no roaming, enterprise authentication,
TKIP or TCP listener. The portable tests do not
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
