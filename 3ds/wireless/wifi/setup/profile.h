// SPDX-License-Identifier: GPL-3.0-only
// One removable SD card profile. The passphrase is stored in clear text.
#pragma once
#include <3dos.h>
#include <string.h>
#include "setup.h"
#include "../port/entropy.h"

#define PROFILE_FILE "/3dos/__sys/wifi.dat"
#define SEED_FILE "/3dos/__sys/wifi.seed"
extern int os_get_random(unsigned char *,size_t);

typedef struct { uint8_t version[4]; WifiProfile network; } SavedWifi;
_Static_assert(sizeof(SavedWifi)==104,"Wi-Fi profile layout");

static bool valid_profile(const WifiProfile *p)
{
    return p->channel && p->channel<=11 && p->ssid_len && p->ssid_len<=32 &&
           !memchr(p->ssid,0,p->ssid_len) &&
           (p->mode==WIFI_PERSONAL_2 || p->mode==WIFI_PERSONAL_3) &&
           p->pass_len>=(p->mode==WIFI_PERSONAL_2 ? 8 : 1) && p->pass_len<=63 &&
           !memchr(p->pass,0,p->pass_len);
}

// A malformed file must not be mistaken for an empty card.
static int read_profile(WifiProfile *out)
{
    SavedWifi file;
    wipe(out,sizeof(*out));
    int rc=d3_read_file(PROFILE_FILE,&file,sizeof(file));
    int result=rc==D3_EXEC_NOT_FOUND ? 0 : -1;
    if (rc==sizeof(file) && !memcmp(file.version,"D3W1",4)) {
        if (!memcmp(&file.network,&(WifiProfile){0},sizeof(WifiProfile))) result=0;
        else if (valid_profile(&file.network)) {
            *out=file.network;
            result=1;
        }
    }
    wipe(&file,sizeof(file));
    return result;
}

// The installer supplies a unique 64-byte OS seed. Advance it on disk
// before releasing a fresh session seed. A read-only card cannot join.
static bool next_seed(uint8_t session[64])
{
    uint8_t state[64];
    bool ok=d3_read_file(SEED_FILE,state,sizeof(state))==sizeof(state) &&
            !wifi_entropy_begin(state) && !os_get_random(state,sizeof(state)) &&
            !os_get_random(session,64) && !d3_replace_file(SEED_FILE,state,sizeof(state));
    wifi_entropy_end();
    wipe(state,sizeof(state));
    if (!ok) wipe(session,64);
    return ok;
}
