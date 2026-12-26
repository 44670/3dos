// SPDX-License-Identifier: GPL-3.0-only
// Synthetic driver for exercising the status app and SD profile boundary.
#include <3dos.h>
#include <string.h>
#include "adapter.h"
#include "d3_net.h"
#include "d3_wifi.h"
#include "netif.h"

static bool active;
static volatile unsigned attempts;
static volatile unsigned closes;

int wifi_adapter_join(WifiProfile *profile, uint8_t seed[64], bool (*cancel)(void)) {
    ++attempts;
    if (active || d3_3ds_wifi_status() != D3_WIFI_CONNECTING ||
        profile->ssid_len != 6 || memcmp(profile->ssid, "Studio", 6) ||
        profile->pass_len != 8 || memcmp(profile->pass, "12345678", 8) ||
        profile->mode != WIFI_PERSONAL_2 || profile->channel != 5 ||
        !memcmp(seed, (uint8_t[64]){0}, 64) || (cancel && cancel()))
        return D3_NET_OFFLINE;
    active = true;
    return 0;
}

void wifi_adapter_stop(bool foreground) {
    if (foreground) ++closes;
    active = false;
}

uint32_t wifi_net_millis(void) { return d3_time_us() / 1000; }
int32_t wifi_net_status(void) { return active ? 1 : D3_NET_OFFLINE; }
int32_t d3_net_poll(d3_pollfd *fds, int32_t count, int32_t timeout) {
    (void)fds;
    (void)count;
    (void)timeout;
    return active ? 0 : D3_NET_OFFLINE;
}

int wifi_adapter_set_rate(int mbps) {
    return active && mbps >= 0 ? 2 : D3_NET_OFFLINE;
}
