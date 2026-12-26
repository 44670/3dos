// SPDX-License-Identifier: GPL-3.0-only
// Link status queries independently of the saved-profile platform driver.
// An application may supply its own Ethernet transport.
#include "d3_wifi.h"
#include "d3_net.h"
#include "netif.h"

extern void __d3_core0(void);
int32_t wifi_saved_state;

int32_t d3_3ds_wifi_status(void)
{
    __d3_core0();
    if (wifi_saved_state==D3_WIFI_CONNECTING) return wifi_saved_state;
    switch (wifi_net_status()) {
    case 1: return D3_WIFI_ONLINE;
    case 0: return D3_WIFI_CONNECTING;
    case D3_NET_CLOSED: return D3_WIFI_DISCONNECTED;
    default: return wifi_saved_state==D3_WIFI_ONLINE ? D3_WIFI_DISCONNECTED : wifi_saved_state;
    }
}
