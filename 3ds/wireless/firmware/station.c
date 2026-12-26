// SPDX-License-Identifier: GPL-3.0-only
// One foreground station on the wireless CPU. The platform initializes
// the radio and supplies the mailbox, frame storage and transmit callback.
#define WLAN_FIRMWARE
#include "exchange.h"

#define LOCAL static WLAN_CODE __attribute__((noinline))
#define INLINE static inline __attribute__((always_inline))

_Static_assert((unsigned)WLAN_RX_BYTES<=WLAN_RX_ROOM && WLAN_RX_BYTES%4==0,"RX bounds");
_Static_assert((WLAN_SLOTS & (WLAN_SLOTS-1))==0,"RX queue mask");
_Static_assert((WLAN_RX_COUNT & (WLAN_RX_COUNT-1))==0,"descriptor mask");

INLINE void barrier(void) { __asm__ volatile("memw" ::: "memory"); }

INLINE unsigned ticks(void)
{
    unsigned value;
    __asm__ volatile("rsr %0, ccount" : "=a"(value) :: "memory");
    return value;
}

// Linux v6.12 ath5k/reg.h AR5K_CR, RXDP, STA_ID, BSS_ID, RX_FILTER and
// DIAG_SW. GBATEK documents the embedded MAC's 0x20000 and 0x28000 bases.
INLINE volatile uint32_t *dma(void)
{
    uintptr_t p;
    __asm__("movi %0, 0x20\n\tslli %0, %0, 12" : "=a"(p));
    return (volatile uint32_t *)p;
}

INLINE volatile uint32_t *pcu(void)
{
    uintptr_t p;
    __asm__("movi %0, 0x28\n\tslli %0, %0, 12" : "=a"(p));
    return (volatile uint32_t *)p;
}

enum { CR=2, RXDP=3, RXE=4, RXD=32, STA=0, BSS=2, FILTER=15, GROUP=16, DIAG=18 };
enum { UCAST=1, MCAST=2, BCAST=4, BEACON=16, NO_CRYPT=24, HALT=32 };

INLINE uint32_t low(const volatile uint8_t *addr)
{
    return addr[0] | (unsigned)addr[1]<<8 | (unsigned)addr[2]<<16 | (unsigned)addr[3]<<24;
}

INLINE uint32_t high(const volatile uint8_t *addr) { return addr[4] | addr[5]<<8; }

// Linux ath5k/base.c keeps a self-linked tail. Move it only after RXDP
// has passed the completed descriptor. RX status words here start at +20.
INLINE void arm_receive(volatile WlanReceive *slot)
{
    volatile uint32_t *d=slot->desc;
    d[0]=(uintptr_t)slot;
    d[1]=(uintptr_t)slot->frame;
    d[2]=0;
    d[3]=WLAN_RX_ROOM;
    d[4]=d[5]=d[6]=0;
}

LOCAL int start_rx(volatile WlanExchange *x, volatile WlanBuffers *b)
{
    volatile uint32_t *mac=pcu(), *engine=dma();
    if ((x->addr[0]&1) || !(low(x->addr)|high(x->addr)) || x->ssid_len>32) return 0;
    unsigned halt_mask, sta_flags;
    __asm__("movi %0, 1\n\tslli %0, %0, 25" : "=a"(halt_mask));
    __asm__("movi %0, 0x401\n\tslli %0, %0, 19" : "=a"(sta_flags));
    mac[DIAG]|=HALT;
    engine[CR]=RXD;
    unsigned n=0;
    while (engine[CR]&RXE) if (++n==1u<<17) return 0;
    for (unsigned i=0;i<WLAN_RX_COUNT;++i) {
        arm_receive(&b->rx[i]);
        if (i) b->rx[i-1].desc[0]=(uintptr_t)&b->rx[i];
    }
    mac[STA]=low(x->addr);
    mac[STA+1]=high(x->addr)|sta_flags; // preserve sequence, skip hardware key search
    mac[BSS]=UINT32_MAX;
    mac[BSS+1]=(uint16_t)UINT32_MAX;
    mac[GROUP]=mac[GROUP+1]=UINT32_MAX;
    mac[FILTER]=BEACON;
    barrier();
    engine[RXDP]=(uintptr_t)b;
    if (engine[RXDP]!=(uintptr_t)b) return 0;
    engine[CR]=RXE;
    mac[DIAG]=(mac[DIAG]&~(halt_mask|63u))|NO_CRYPT;
    return (mac[DIAG]&(HALT|2))==0;
}

LOCAL int select_ap(volatile WlanExchange *x)
{
    volatile uint32_t *mac=pcu();
    if ((x->bssid[0]&1) || !(low(x->bssid)|high(x->bssid)) || x->aid>2007) return 0;
    mac[BSS]=low(x->bssid);
    mac[BSS+1]=high(x->bssid)|(x->aid<<16);
    mac[FILTER]=BEACON|UCAST|MCAST|BCAST;
    return mac[BSS]==low(x->bssid) && (mac[BSS+1]&65535)==high(x->bssid);
}

LOCAL void receive(volatile WlanExchange *x, volatile WlanReceive *packet,
                   unsigned selected, volatile uint32_t *rx)
{
    unsigned info=packet->desc[5], status=packet->desc[6], n=info&4095;
    ++x->received;
    x->rx_status[0]=info;
    x->rx_status[1]=status;
    // Compare Linux v6.12 ath5k/desc.h AR5K_5212_RX_DESC_STATUS0_* and
    // STATUS1_*. Allow the decrypt flag only on protected traffic. The host
    // verifies the FCS and authenticates protected data with its own keys.
    if ((info&4096) || n<24+WLAN_FCS || n>WLAN_RX_BYTES || (status&20) ||
        (!(status&2) && !((status&8) && (packet->frame[1]&64)))) {
        ++x->bad;
        return;
    }
    if (!wlan_match(x,selected,packet->frame,n-WLAN_FCS)) {
        ++x->skipped;
        return;
    }
    unsigned seq=x->produced, index=seq&(WLAN_SLOTS-1);
    if (seq-x->consumed>=WLAN_SLOTS) {
        ++x->overflow;
        return;
    }
    volatile uint32_t *out=rx+(WLAN_RX_BYTES/4)*index;
    const volatile uint32_t *in=(const volatile uint32_t *)packet->frame;
    for (unsigned i=0;i<(n+3)/4;++i) out[i]=in[i];
    x->length[index]=n;
    barrier();
    x->produced=seq+1;
}

// Keep the windowed entry at byte zero and all calls inside this image
// PC-relative. The host can place the image in any aligned code window.
__attribute__((section(".text.station_entry")))
void wlan_station(volatile WlanExchange *x, const volatile uint8_t *tx,
                  volatile uint32_t *rx, WlanSend send)
{
    if (!x || x->state!=WLAN_STARTING) return;
    volatile WlanBuffers *b=(volatile WlanBuffers *)x->dma;
    unsigned state=b && tx && rx && send && start_rx(x,b) ? WLAN_RUNNING : WLAN_BAD_SETUP;
    unsigned head=0, tail=WLAN_RX_COUNT-1, selected=0, last=0;
    unsigned passive=x->ssid_len==WLAN_PASSIVE;
    unsigned ping=x->heartbeat, start=ticks();
    x->state=state;
    while (state==WLAN_RUNNING) {
        unsigned heartbeat=x->heartbeat;
        if (heartbeat!=ping) { start=ticks(); ping=heartbeat; }
        if (ticks()-start>=1u<<30) { state=WLAN_EXPIRED; break; }
        volatile WlanReceive *p=&b->rx[head];
        if ((p->desc[6]&1) && dma()[RXDP]!=(uintptr_t)p) {
            barrier();
            receive(x,p,selected,rx);
            arm_receive(p);
            barrier();
            b->rx[tail].desc[0]=(uintptr_t)p;
            tail=head;
            head=(head+1)&(WLAN_RX_COUNT-1);
        }
        unsigned seq=x->serial;
        if (seq==last) continue;
        barrier();
        if (seq!=last+1) state=WLAN_BAD_COMMAND;
        else if (x->op==WLAN_STOP) state=WLAN_STOPPED;
        else if (passive) state=WLAN_BAD_COMMAND;
        else if (x->op==WLAN_SELECT && select_ap(x)) selected=1;
        else if (x->op==WLAN_SEND && selected)
            state=wlan_outgoing(x,tx,x->tx_len) ? send(x) : WLAN_BAD_TX;
        else state=WLAN_BAD_COMMAND;
        if (state!=WLAN_RUNNING) break;
        last=seq;
        barrier();
        x->done=last;
    }
    pcu()[DIAG]|=HALT;
    dma()[CR]=RXD;
    barrier();
    x->state=state;
    x->done=x->serial;
}
