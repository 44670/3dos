// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "../firmware/rates.h"

// Linux v6.12 ath5k/ath5k.h, ATH5K_RATE_CODE_* for long CCK and ERP-OFDM.
// The supported rates IE uses half Mb/s and marks basic rates in bit 7.
typedef struct { uint8_t mbps, code; } Rate;
static const Rate rates[] = {
#define ROW(speed, id) {speed, id},
    WLAN_RATES(ROW)
#undef ROW
};

static inline Rate choose_rate(int requested, uint32_t mask, const uint8_t *peer, unsigned n)
{
    Rate best = {0,0};
    unsigned distance = UINT32_MAX;
    if (requested < 0) return best;
    if (!requested) requested = 2;
    for (unsigned i=0; i<sizeof(rates)/sizeof(*rates); ++i) {
        Rate r = rates[i];
        if (!((mask>>r.code)&1)) continue;
        unsigned j=0;
        while (j<n && (peer[j]&127) != r.mbps*2) ++j;
        if (j==n) continue;
        unsigned delta = requested > r.mbps ? requested-r.mbps : r.mbps-requested;
        // Ascending table and strict comparison break ties toward the lower rate.
        if (delta<distance) { distance=delta; best=r; }
    }
    return best;
}

// As in mac80211's ieee80211_duration, reserve SIFS and an ACK at the
// highest compatible basic rate. ERP includes the 6 us signal extension.
static inline unsigned ack_duration(unsigned mbps, const uint8_t *peer, unsigned n)
{
    if (mbps==2) return 258; // 10 us SIFS, 192 us preamble/PLCP and 14 bytes
    unsigned ack = 0;
    for (unsigned i=0; i<n; ++i) {
        if (!(peer[i]&128)) continue;
        for (unsigned j=1; j<sizeof(rates)/sizeof(*rates); ++j) {
            unsigned r = rates[j].mbps;
            if ((peer[i]&127)==2*r && r<=mbps && r>ack) ack=r;
        }
    }
    if (!ack) ack=mbps>=24 ? 24 : mbps>=12 ? 12 : 6;
    unsigned bits_per_symbol=4*ack;
    return 10+6+20+4*((16+14*8+6+bits_per_symbol-1)/bits_per_symbol);
}
