// SPDX-License-Identifier: GPL-3.0-only
// ARM11 / Xtensa mailbox for one associated station.
// The ARM publishes each command last. The radio publishes RX data before
// incrementing produced and never reuses it until consumed advances.
#pragma once
#include <stddef.h>
#include <stdint.h>

// Allow short bursts of data, TCP ACKs and beacons while the host is
// transferring another frame. The platform reserves the full queue.
enum { WLAN_SLOTS=16, WLAN_FRAME=1600, WLAN_FCS=4, WLAN_RX_BYTES=WLAN_FRAME+WLAN_FCS };
enum { WLAN_SELECT=1, WLAN_SEND, WLAN_STOP };
// A zero-length SSID selects passive discovery. This session can only stop.
enum { WLAN_PASSIVE=0 };
enum { WLAN_STARTING, WLAN_RUNNING, WLAN_STOPPED, WLAN_BAD_SETUP, WLAN_BAD_TX,
       WLAN_STALLED, WLAN_BAD_COMMAND, WLAN_EXPIRED };
typedef struct {
    uint32_t channel, dma, state;
    uint8_t addr[8], ssid[32];
    uint32_t ssid_len;
    uint8_t bssid[8];
    uint32_t aid, tx_len, op, serial, done, heartbeat;
    uint32_t consumed, produced, length[WLAN_SLOTS];
    uint32_t received, skipped, bad, overflow, acked, missed;
    uint32_t rx_status[2], tx_status[2];
    // The host selects a rate code for each TX. The target publishes
    // the supported set at startup and the actual descriptor code on TX.
    uint32_t rates, request_code, tx_code;
} WlanExchange;

enum { WLAN_RX_COUNT=8, WLAN_RX_ROOM=2048 };
typedef struct {
    uint32_t desc[16];
    uint8_t frame[WLAN_RX_ROOM];
} WlanReceive;
typedef struct { WlanReceive rx[WLAN_RX_COUNT]; } WlanBuffers;

// The platform owns TX and supplies the contiguous RX ring through x->dma.
// A send callback consumes the selected frame and returns a WLAN_* state.
typedef unsigned (*WlanSend)(volatile WlanExchange *x);
void wlan_station(volatile WlanExchange *x, const volatile uint8_t *tx,
                  volatile uint32_t *rx, WlanSend send);

#ifdef WLAN_FIRMWARE
#define WLAN_CODE __attribute__((section(".text.station")))
#else
#define WLAN_CODE
#endif

static inline WLAN_CODE int wlan_equal(const volatile uint8_t *a, const volatile uint8_t *b, unsigned n)
{
    for (unsigned i=0;i<n;++i) if (a[i]!=b[i]) return 0;
    return 1;
}

// Keep traffic to the configured network on the host side of SDIO.
static inline WLAN_CODE int wlan_match(const volatile WlanExchange *x, unsigned selected,
                                       const volatile uint8_t *f, unsigned n)
{
    if (n<24 || n>WLAN_FRAME) return 0;
    if (selected) return ((f[4]&1) || wlan_equal(f+4,x->addr,6)) && wlan_equal(f+10,x->bssid,6);
    if (f[0]!=0x80 || x->ssid_len>32) return 0;
    if (x->ssid_len==WLAN_PASSIVE) return n>=36 && !(f[1]&0x47);
    for (unsigned pos=36; pos+2<=n;) {
        unsigned len=f[pos+1];
        if (pos+2+len>n) return 0;
        if (!f[pos]) return len==x->ssid_len && wlan_equal(f+pos+2,x->ssid,len);
        pos+=2+len;
    }
    return 0;
}

static inline WLAN_CODE int wlan_outgoing(const volatile WlanExchange *x, const volatile uint8_t *f, unsigned n)
{
    if (n<24 || n>WLAN_FRAME || !wlan_equal(f+4,x->bssid,6) || !wlan_equal(f+10,x->addr,6))
        return 0;
    if (f[0]==8) return x->aid && (f[1]&3)==1;
    // Only the associated station may notify its own AP that it is leaving.
    if (f[0]==0xc0) return x->aid && wlan_equal(f+16,x->bssid,6) &&
        ((n==42 && f[1]==64) || (n==26 && !f[1] && f[24]==3 && !f[25]));
    return !(f[1]&3) && wlan_equal(f+16,x->bssid,6) &&
        (f[0]==0xb0 || f[0]==0 || (x->aid && f[0]==0xd0 && (f[1]&64)));
}
