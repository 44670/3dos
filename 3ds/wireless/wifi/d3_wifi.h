// SPDX-License-Identifier: MIT OR GPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    D3_WIFI_OFF,
    D3_WIFI_CONNECTING,
    D3_WIFI_ONLINE,
    D3_WIFI_DISCONNECTED,
    D3_WIFI_NOT_CONFIGURED
};

/* Read the last observed status on core 0. No SD access or radio I/O.
 * ONLINE means an IPv4 lease is present. Keep serving the link with
 * d3_net_poll between transfers. */
int32_t d3_3ds_wifi_status(void);

/* Use the single network saved in Menu settings. The optional cancellation
 * callback runs on core 0 during the blocking join. It must not reenter the
 * network stack. Returns zero after DHCP or a negative D3_NET_* error.
 * Close only releases the session opened by this API. */
int32_t d3_3ds_wifi_open_saved(bool (*cancel)(void));
void d3_3ds_wifi_close(void);

/* Set the data TX rate after opening a saved network. Return the nearest
 * supported Mb/s, preferring the lower rate on ties, or a D3_NET_* error.
 * Zero requests the 2 Mb/s default. A negative argument is invalid.
 * Applies to future frames in this session only. */
int d3_3ds_wifi_set_tx_rate(int mbps);

#ifdef __cplusplus
}
#endif
