// SPDX-License-Identifier: GPL-3.0-only
// New 3DS platform adapter for the Wi-Fi settings application.
#include "boot.h"
#include "setup/setup.h"
#include "port/entropy.h"
#include "netif.h"
#include "radio.h"

extern int os_get_random(unsigned char *,size_t);

static bool cancelled(void) { return setup_cancelled(); }
static void show(unsigned step, const char *text)
{
    (void)step;
    setup_status(text);
}

#include "session.h"

static int release(int rc)
{
    driver_finish();
    d3_3ds_radio_release();
    bool off=radio_off();
    printf("WiFi channel=%u result=%d off=%d\n",boot_channel,rc,off);
    return off ? rc : -1;
}

static int acquire(unsigned channel)
{
    if (!channel || channel>11 || d3_3ds_radio_claim(power_down)) return -1;
    int rc=start_claimed(channel);
    return rc ? release(rc) : 0;
}

int setup_scan(unsigned channel)
{
    TRY(acquire(channel));
    int rc=driver_start(NULL,board+10);
    u32 start=wifi_net_millis(), last=start;
    while (!rc && wifi_net_millis()-start<235) {
        if (wifi_net_millis()-last>=16) {
            if (setup_cancelled()) { rc=-1; break; }
            last=wifi_net_millis();
        }
        int n=read_frame();
        if (n<0) { rc=n; break; }
        WifiNetwork network;
        if (n && wifi_scan_beacon(driver.packet,n,channel,&network)) setup_found(&network);
    }
    return release(rc);
}

int setup_test(const WifiProfile *profile, u8 seed[64])
{
    TRY(acquire(profile->channel));
    WifiProfile copy=*profile;
    u64 random;
    int rc=-1;
    if (!wifi_entropy_begin(seed) && !os_get_random((u8 *)&random,sizeof(random)))
        rc=join_station(&copy,random);
    wipe(&copy,sizeof(copy));
    return release(rc);
}
