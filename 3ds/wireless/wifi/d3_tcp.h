// SPDX-License-Identifier: MIT OR GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    D3_TCP_INVALID = -1, D3_TCP_OFFLINE = -2, D3_TCP_TIMEOUT = -3,
    D3_TCP_RESOLVE = -4, D3_TCP_CLOSED = -5, D3_TCP_BUSY = -6,
    D3_TCP_AGAIN = -7
};

enum {
    D3_POLLIN = 0x01, D3_POLLOUT = 0x04, D3_POLLERR = 0x08,
    D3_POLLHUP = 0x10, D3_POLLNVAL = 0x20
};

typedef struct d3_pollfd {
    int32_t fd;
    uint16_t events;   /* Request D3_POLLIN and/or D3_POLLOUT. */
    uint16_t revents;  /* HUP, ERR and NVAL are always reported. */
    int32_t error;     /* Negative D3_TCP_* for ERR or NVAL, otherwise zero. */
} d3_pollfd;

/* Resolve a name without opening a TCP socket. Returns the positive number
 * of distinct IPv4 addresses written, or a negative D3_TCP_* error. Capacity
 * counts uint32_t entries. Each entry is in network byte order (sin_addr.s_addr).
 * A positive timeout covers DHCP and DNS. On failure the output is unchanged.
 * A dotted IPv4 literal needs no DNS request. */
enum { D3_DNS_MAX_ADDRESSES = 8 };
int32_t d3_dns_resolve_ipv4(const char *host, uint32_t *addresses, size_t capacity,
                            uint32_t timeout_ms);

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

/* Advance all sockets. Return the number of ready entries, zero on timeout,
 * or a negative error for the entire call. Negative fds are ignored.
 * A timeout of 0 does one service pass, -1 waits indefinitely. Timeouts
 * do not cancel connections. Use (NULL, 0, 0) to service the network.
 * On HUP read remaining data before EOF. Readiness is level-triggered. */
int32_t d3_tcp_poll(d3_pollfd *fds, int32_t count, int32_t timeout_ms);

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
