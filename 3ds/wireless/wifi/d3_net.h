// SPDX-License-Identifier: MIT OR GPL-3.0-only
#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    D3_NET_INVALID = -1, D3_NET_OFFLINE = -2, D3_NET_TIMEOUT = -3,
    D3_NET_RESOLVE = -4, D3_NET_CLOSED = -5, D3_NET_BUSY = -6,
    D3_NET_AGAIN = -7, D3_NET_MSGSIZE = -8
};

enum {
    D3_POLLIN = 0x01, D3_POLLOUT = 0x04, D3_POLLERR = 0x08,
    D3_POLLHUP = 0x10, D3_POLLNVAL = 0x20
};

typedef struct d3_pollfd {
    int32_t fd;
    uint16_t events;   /* Request D3_POLLIN and/or D3_POLLOUT. */
    uint16_t revents;  /* HUP, ERR and NVAL are always reported. */
    int32_t error;     /* Negative D3_NET_* for ERR or NVAL, otherwise zero. */
} d3_pollfd;

/* Resolve a name without opening an application socket. Returns the positive number
 * of distinct IPv4 addresses written, or a negative D3_NET_* error. Capacity
 * counts uint32_t entries. Each entry is in network byte order (sin_addr.s_addr).
 * A positive timeout covers DHCP and DNS. On failure the output is unchanged.
 * A dotted IPv4 literal needs no DNS request. */
enum { D3_DNS_MAX_ADDRESSES = 8 };
int32_t d3_dns_resolve_ipv4(const char *host, uint32_t *addresses, size_t capacity,
                            uint32_t timeout_ms);

/* One standalone lookup can run alongside all TCP connections. Start copies
 * the name and returns a positive request ID. Poll advances the network once
 * and returns D3_NET_AGAIN while pending. Only success writes addresses.
 * Poll through completion or cancel before starting the next lookup.
 * Request IDs are separate from the descriptors accepted by d3_net_poll. */
#define D3_DNS_ASYNC_IPV4 1
int32_t d3_dns_start_ipv4(const char *host, uint32_t timeout_ms);
int32_t d3_dns_poll_ipv4(int32_t request, uint32_t *addresses, size_t capacity);
int32_t d3_dns_cancel(int32_t request);

/* Advance DHCP, DNS, TCP and UDP together. Return the number of ready
 * entries, zero on timeout or a negative error for the entire call.
 * Negative fds are ignored. Mix TCP and UDP handles in the same array.
 * A timeout of 0 does one service pass, -1 waits indefinitely. Timeouts
 * do not cancel connections. Use (NULL, 0, 0) to service the network.
 * On TCP HUP drain data before EOF. Readiness is level-triggered. */
int32_t d3_net_poll(d3_pollfd *fds, int32_t count, int32_t timeout_ms);

#ifdef __cplusplus
}
#endif
