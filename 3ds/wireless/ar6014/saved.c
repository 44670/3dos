// SPDX-License-Identifier: GPL-3.0-only
// Use the settings app's network in a separate foreground application.
#include "boot.h"
#include "setup/setup.h"
#include "port/entropy.h"
#include "netif.h"
#include "radio.h"
#include "d3_net.h"
#include "adapter.h"
#include "rates.h"

extern int os_get_random(unsigned char *,size_t);

static bool (*opening_cancel)(void);
static bool cancelled(void) { return opening_cancel && opening_cancel(); }
static void show(unsigned step, const char *text)
{
    (void)step;
    printf("WiFi %s\n",text);
}

#include "session.h"

// Direct handoff skips the normal foreground close. Give the AP a chance
// to release the association, without waiting for interrupts or logging.
static u32 stop_start;

static bool expired(void)
{
    return (u32)(d3_time_us()-stop_start)>=12000;
}

static bool drained(void)
{
    while (!expired()) {
        int rc=driver_ready();
        if (rc) return rc>0;
    }
    return false;
}

void wifi_adapter_stop(bool foreground)
{
    if (foreground) {
        driver_finish();
    } else if (driver.online && wifi_stage()==WIFI_ONLINE) {
        stop_start=d3_time_us();
        hif_expired=expired;
        if (drained() && wifi_notify_leave()) (void)drained();
        hif_expired=NULL;
    }
    power_down();
    if (foreground) printf("WiFi channel=%u off=%d\n",boot_channel,radio_off());
}

int wifi_adapter_join(WifiProfile *profile, u8 seed[64], bool (*cancel)(void))
{
    u64 random;
    opening_cancel=cancel;
    int rc=D3_NET_OFFLINE;
    if (!wifi_entropy_begin(seed) && !os_get_random((u8 *)&random,sizeof(random)) &&
        !start_claimed(profile->channel) && !join_station(profile,random)) rc=0;
    opening_cancel=NULL;
    return rc;
}

int wifi_adapter_set_rate(int mbps)
{
    const uint8_t *common;
    unsigned count=wifi_station_rates(&common);
    if (!driver.online || !count) return D3_NET_OFFLINE;
    Rate selected=choose_rate(mbps,driver.rates,common,count);
    if (!selected.mbps) return D3_NET_INVALID;
    // An outstanding descriptor keeps its old rate. Only send_frame writes
    // the mailbox, after the preceding descriptor has been returned.
    driver.code=selected.code;
    driver.duration=ack_duration(selected.mbps,common,count);
    return selected.mbps;
}
