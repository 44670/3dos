// SPDX-License-Identifier: GPL-3.0-only
// Station setup for Menu and saved profiles.
#pragma once
#include "d3_net.h"
#include "driver.h"

uint32_t wifi_net_millis(void)
{
    static u32 last;
    static u64 us;
    u32 next=d3_time_us();
    us+=(u32)(next-last);
    last=next;
    return us/1000;
}

static int start_station(void)
{
    if (active || !boot_channel || boot_channel>11) return -1;
    active=true;
    return startRadio();
}

// The caller supplies fresh entropy and owns teardown on every path.
static int join_station(WifiProfile *p, u64 random)
{
    // GBATEK, Atheros EEPROM layout, byte offset 0x00a.
    const uint8_t *mac=board+10;
    const WifiRadio radio={send_frame,select_network};
    if (!wifi_join(p,mac,&radio)) return -1;
    TRY(driver_start(p,mac));
    wipe(p,sizeof(*p));
    enum WifiStage last=WIFI_OFF;
    const char *names[]={"Offline","Finding access point","Authenticating","Confirming SAE",
                         "Associating","Exchanging keys","Connected","Link failed"};
    while (wifi_stage()!=WIFI_ONLINE) {
        enum WifiStage stage=wifi_stage();
        if (stage!=last) { show(2,names[stage]); last=stage; }
        if (wifi_net_read(NULL,0)<0) return -1;
    }
    show(3,"Getting IP address");
    if (wifi_net_attach(mac,random,wifi_net_millis,wifi_net_read,wifi_net_write,driver_ready)) return -1;
    u32 time=wifi_net_millis();
    for (;;) {
        if (d3_net_poll(NULL,0,0)<0 || wifi_net_millis()-time>=12000) return -1;
        if (wifi_net_status()==1) break;
    }
    return 0;
}
