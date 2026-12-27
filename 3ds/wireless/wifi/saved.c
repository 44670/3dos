// SPDX-License-Identifier: GPL-3.0-only
// Ordinary applications consume the network selected in Menu settings.
#include "d3_wifi.h"
#include "d3_net.h"
#include "netif.h"

extern void __d3_core0(void);
extern int32_t wifi_saved_state;

#ifdef D3_WIFI_HAS_ADAPTER
#include "adapter.h"
#include "radio.h"
#include "setup/profile.h"

static bool foreground_close;

static void stop(void)
{
    if (wifi_saved_state==D3_WIFI_CONNECTING || wifi_saved_state==D3_WIFI_ONLINE)
        wifi_adapter_stop(foreground_close);
    wifi_saved_state=D3_WIFI_OFF;
}

static void release(void)
{
    foreground_close=true;
    d3_3ds_radio_release();
    foreground_close=false;
}
#endif

int32_t d3_3ds_wifi_open_saved(bool (*cancel)(void))
{
    __d3_core0();
#ifdef D3_WIFI_HAS_ADAPTER
    // Refuse another owner before accessing the SD card or the session RNG.
    if (wifi_net_status()!=D3_NET_OFFLINE || d3_3ds_radio_claim(stop))
        return D3_NET_BUSY;
    WifiProfile profile;
    uint8_t seed[64];
    int present=read_profile(&profile);
    int rc=D3_NET_OFFLINE;
    if (present==1 && next_seed(seed)) {
        wifi_saved_state=D3_WIFI_CONNECTING;
        rc=wifi_adapter_join(&profile,seed,cancel);
        if (rc>0 || (!rc && wifi_net_status()!=1)) rc=D3_NET_OFFLINE;
    }
    wipe(seed,sizeof(seed));
    wipe(&profile,sizeof(profile));
    if (rc) {
        release();
        wifi_saved_state=present==0 ? D3_WIFI_NOT_CONFIGURED : D3_WIFI_DISCONNECTED;
    } else {
        wifi_saved_state=D3_WIFI_ONLINE;
    }
    return rc;
#else
    (void)cancel;
    return D3_NET_OFFLINE;
#endif
}

void d3_3ds_wifi_close(void)
{
    __d3_core0();
#ifdef D3_WIFI_HAS_ADAPTER
    if (wifi_saved_state==D3_WIFI_ONLINE) release();
#endif
}

int32_t d3_3ds_wifi_random(void *out, uint32_t size)
{
    __d3_core0();
    if (!out || !size || size>256) return D3_NET_INVALID;
#ifdef D3_WIFI_HAS_ADAPTER
    if (wifi_saved_state==D3_WIFI_ONLINE && wifi_net_status()==1) {
        if (!os_get_random(out,size)) return 0;
        wipe(out,size);
    }
#endif
    return D3_NET_OFFLINE;
}

int d3_3ds_wifi_set_tx_rate(int mbps)
{
    __d3_core0();
    if (mbps < 0) return D3_NET_INVALID;
#ifdef D3_WIFI_HAS_ADAPTER
    if (wifi_saved_state == D3_WIFI_ONLINE && wifi_net_status() == 1)
        return wifi_adapter_set_rate(mbps);
#endif
    return D3_NET_OFFLINE;
}
