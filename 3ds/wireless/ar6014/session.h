// SPDX-License-Identifier: GPL-3.0-only
// Common SDK ownership for foreground settings and saved-profile apps.
#pragma once
#include "connection.h"

// Called with interrupts masked during handoff. No SD, USB or input here.
static void power_down(void)
{
    close_session();
    wipe(&driver,sizeof(driver));
    wifi_net_stop();
    wifi_leave();
    wifi_entropy_end();
}

static bool radio_off(void)
{
    return !(WIFI_POWER&1) && !(WIFI_RESET&1) && !TMIO(0x24);
}

static int start_claimed(unsigned channel)
{
    old_select=WIFI_SELECT&1;
    boot_channel=channel;
    return start_station();
}
