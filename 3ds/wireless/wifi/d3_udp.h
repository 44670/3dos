// SPDX-License-Identifier: MIT OR GPL-3.0-only
#pragma once
#include "d3_net.h"

#ifdef __cplusplus
extern "C" {
#endif

enum { D3_UDP_MAX_PAYLOAD = 1472 };

/* Bind a local port in host byte order. Zero picks an ephemeral port.
 * Returns a positive handle for d3_net_poll, or a negative D3_NET_* error.
 * Four sockets are available in addition to the four TCP sockets. */
int32_t d3_udp_open(uint16_t local_port);

/* Send one complete datagram. Use a network-order IPv4 word from DNS and
 * a host-order port. Success means the whole datagram entered the queue.
 * An oversized message returns D3_NET_MSGSIZE. Zero timeout tries once.
 * A positive timeout bounds the wait for DHCP and transmit queue space. */
int32_t d3_udp_sendto(int32_t socket, const void *src, size_t len,
                      uint32_t address, uint16_t port, uint32_t timeout_ms);

/* Consume one datagram. Optional source fields use the same byte order as
 * sendto so the caller can reply directly. Zero is a valid empty packet.
 * On a short buffer the packet is discarded and D3_NET_MSGSIZE is returned.
 * All errors leave outputs unchanged. A zero timeout returns D3_NET_AGAIN
 * if no packet is available. */
int32_t d3_udp_recvfrom(int32_t socket, void *dst, size_t capacity,
                        uint32_t *address, uint16_t *port, uint32_t timeout_ms);

/* Like TCP getsockname, both fields use network byte order for sockaddr_in.
 * Both pointers are required. Returns D3_NET_AGAIN before DHCP completes. */
int32_t d3_udp_getsockname(int32_t socket, uint32_t *address, uint16_t *port);

/* Discard queued datagrams and release the port immediately. */
int32_t d3_udp_close(int32_t socket);

#ifdef __cplusplus
}
#endif
