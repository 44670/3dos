// SPDX-License-Identifier: GPL-3.0-only
// Exercise the actual settings UI and SD operations in the simulator.
#include <3dos.h>
#include <string.h>
#include "setup/setup.h"

uint32_t wifi_net_millis(void) { return d3_time_us()/1000; }

int setup_scan(unsigned channel)
{
    const WifiNetwork rows[]={
        {{'G','a','r','d','e','n'},6,1,WIFI_OFFER_SAE},
        {{'S','t','u','d','i','o'},6,5,WIFI_OFFER_PSK},
        {{'G','a','r','d','e','n'},6,6,WIFI_OFFER_SAE},
        {{'W','o','r','k','s','h','o','p'},8,6,WIFI_OFFER_PSK|WIFI_OFFER_SAE},
        {{0xe5,0xae,0xb6},3,11,WIFI_OFFER_PSK},
        {{'A','t','t','i','c'},5,11,WIFI_OFFER_PSK},
        {{'P','o','r','c','h'},5,11,WIFI_OFFER_SAE},
    };
    for (unsigned i=0;i<sizeof(rows)/sizeof(*rows);++i)
        if (rows[i].channel==channel) setup_found(&rows[i]);
    return 0;
}

int setup_test(const WifiProfile *p, uint8_t seed[64])
{
    setup_status("Getting IP address");
    if (!memcmp(seed,(uint8_t[64]){0},64)) return -1;
    return p->pass_len==8 && !memcmp(p->pass,"12345678",8) ? 0 : -1;
}
