// SPDX-License-Identifier: MIT OR GPL-3.0-only
#pragma once
#include "d3_net.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Existing TCP applications use the same error values as the shared API. */
enum {
    D3_TCP_INVALID = D3_NET_INVALID, D3_TCP_OFFLINE = D3_NET_OFFLINE,
    D3_TCP_TIMEOUT = D3_NET_TIMEOUT, D3_TCP_RESOLVE = D3_NET_RESOLVE,
    D3_TCP_CLOSED = D3_NET_CLOSED, D3_TCP_BUSY = D3_NET_BUSY,
    D3_TCP_AGAIN = D3_NET_AGAIN
};

/* IPv4 only. Pass an IPv4 literal or DNS name and a separate port.
 * IPv6 literals return D3_TCP_INVALID. One positive timeout covers DHCP,
 * DNS and the TCP handshake. A positive return value is a socket handle. */
int32_t d3_tcp_connect(const char *host, uint16_t port, uint32_t timeout_ms);

/* Copy the host name and return a positive pending handle without doing I/O.
 * Wait for POLLOUT or an error. Setup expires after 30 seconds. Close the
 * handle on cancellation or failure. All calls use one foreground thread. */
int32_t d3_tcp_connect_async(const char *host, uint16_t port);

/* Read the socket's local endpoint without doing I/O. On success return
 * zero and write both fields in network byte order, ready for sin_addr.s_addr
 * and sin_port. D3_TCP_AGAIN means DHCP or DNS is still pending. A failed
 * call leaves both fields unchanged. Both output pointers are required. */
int32_t d3_tcp_getsockname(int32_t socket, uint32_t *address, uint16_t *port);

/* Return bytes accepted or read, possibly fewer than requested. A receive
 * of zero with a nonempty buffer means EOF. A zero timeout polls once and
 * returns D3_TCP_AGAIN while connecting or when no progress is possible.
 * The caller retains ownership of both buffers. */
int32_t d3_tcp_send(int32_t socket, const void *src, size_t len, uint32_t timeout_ms);
int32_t d3_tcp_recv(int32_t socket, void *dst, size_t len, uint32_t timeout_ms);
int32_t d3_tcp_close(int32_t socket);

#ifdef __cplusplus
}
#endif
