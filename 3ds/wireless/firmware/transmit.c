// SPDX-License-Identifier: GPL-3.0-only
// A single acknowledged DATA queue. The hardware retries each frame before
// returning its completion record, so only one TX descriptor is needed.
#include "chip.h"
#include "rates.h"

typedef unsigned (*AllocateQueue)(unsigned);
typedef void (*Properties)(unsigned, const uint32_t *, unsigned);
typedef void (*Setup)(volatile uint32_t *, unsigned, unsigned, unsigned, unsigned,
                      unsigned, unsigned, unsigned, unsigned, unsigned, unsigned,
                      unsigned, uintptr_t, unsigned, unsigned, unsigned);
typedef void (*Head)(unsigned, volatile uint32_t *);
typedef void (*Start)(unsigned);
typedef unsigned (*Status)(volatile uint32_t *, uintptr_t, unsigned, unsigned,
                           unsigned, uint32_t *);

enum { QUEUES=5, QUEUE_BYTES=56, DCUS=10, AIFS=2, CW_MIN=31, CW_MAX=1023 };

// Linux v6.12 ath5k/reg.h, QCU TXE/TXD, queue pending count and DCU local IFS.
static int idle(unsigned q)
{
    uintptr_t base = PAGE(0x20000) + 0x800;
    return !((word(base+0x40) | word(base+0x80)) & (1u<<q)) &&
           !(word(base+0x200+4*q) & 3);
}

static int arbitrates(unsigned dcu, unsigned q)
{
    uintptr_t base = PAGE(0x21000) + 4*dcu;
    uint32_t mask = word(base), ifs = word(base+0x40);
    return mask < (1u<<DCUS) && (mask & (1u<<q)) && (ifs & 1023) == CW_MIN &&
           ((ifs>>10) & 1023) == CW_MAX && ((ifs>>20) & 255) == AIFS;
}

// The on-chip mixed-mode table has a count, a 48-byte header and 56-byte
// rows. Reject ambiguous codes and check the units against the 802.11 IE.
static int supported(unsigned code, unsigned phy, unsigned dot)
{
#define MATCH(mbps, id) if (code == id) return phy == (mbps != 2) && dot == 2*mbps;
    WLAN_RATES(MATCH)
#undef MATCH
    return 0;
}

static int rates(Radio *r)
{
    Queue *q = &r->q;
    uintptr_t link = object(r, word(r->mac+0xaf4), 4);
    if (!link) return 0;
    uint32_t source = word(link);
    uintptr_t directory = object(r, source ? source : word(r->device+0x244), 8);
    if (!directory) return 0;
    q->rate_ref = directory+4;
    q->table = word(q->rate_ref);
    uintptr_t table = object(r, q->table, 48);
    if (!table) return 0;
    unsigned count = word(table);
    if (!count || count > 256 || !object(r,q->table,48+56*count)) return 0;

    uintptr_t app = PAGE(MAC_CONTEXT) + (MAC_CONTEXT & 4095);
    unsigned allowed = *(volatile uint16_t *)(app+0x1370);
    unsigned modes = word(0x2a200);
    if ((modes & 0x60) || !(modes & 5)) return 0;
    q->flags = modes;
    unsigned seen = 0, duplicates = 0;
    for (unsigned i=0; i<count && i<16; ++i) {
        uintptr_t row = table + 56*i;
        if (word(row+48) != 1 || (allowed && !(allowed & (1u<<i)))) continue;
        unsigned code = *(volatile uint8_t *)(row+62);
        unsigned dot = *(volatile uint8_t *)(row+64) & 127;
        unsigned phy = word(row+52);
        if (*(volatile uint16_t *)(row+56) != dot*500) continue;
        if (!supported(code,phy,dot) || (phy && !(modes & 4))) continue;
        duplicates |= seen & (1u<<code);
        seen |= 1u<<code;
        q->masks[code] = 1u<<i;
    }
    mailbox()->rates = seen & ~duplicates;
    return (mailbox()->rates >> 0x1a) & 1;
}

int prepare_tx(Radio *r)
{
    Queue *q = &r->q;
    uintptr_t ops = q->methods;
    if (!callable(word(ops+0x1ec)) || !callable(word(ops+0x1e4)) ||
        !callable(word(ops+0x1f8)) || !callable(word(ops+0x1fc)) ||
        !callable(word(ops+0x200)) || !callable(word(ops+0x208))) return 0;
    q->queues = object(r,word(r->device+0x254),QUEUE_BYTES*QUEUES);
    if (q->queues < PAGE(RAM) || !rates(r)) return 0;
    // Only claim a queue on a fresh, idle MAC.
    for (unsigned i=0; i<QUEUES; ++i)
        if (word(q->queues+QUEUE_BYTES*i) || !idle(i)) return 0;
    unsigned id = ((AllocateQueue)word(ops+0x1ec))(1);
    if (id >= QUEUES || word(q->queues+QUEUE_BYTES*id) != 1 || !idle(id)) return 0;
    uint32_t settings[14];
    for (unsigned i=0; i<14; ++i) ((volatile uint32_t *)settings)[i]=0;
    settings[5]=AIFS;
    settings[6]=CW_MIN;
    settings[7]=CW_MAX;
    ((Properties)word(ops+0x1e4))(id,settings,1);
    for (unsigned i=0; i<DCUS; ++i) {
        if (arbitrates(i,id)) {
            q->number = id;
            q->dcu = i;
            return idle(id);
        }
    }
    return 0;
}

unsigned transmit(volatile WlanExchange *x)
{
    Radio *r = radio();
    Queue *q = &r->q;
    uintptr_t ram = PAGE(RAM), ops = q->methods;
    unsigned id = q->number, code = x->request_code, bytes = x->tx_len;
    if (code >= 32 || !((x->rates >> code) & 1) || !q->masks[code] ||
        address(word(ram+0x2658)) != ops || address(word(ram+HI_BOARD)) != r->board ||
        word(ram+HI_BOARD_READY) != 1 || word(q->rate_ref) != q->table ||
        address(word(r->device+0x254)) != q->queues || word(q->queues+QUEUE_BYTES*id) != 1 ||
        ((word(0x2a200) ^ q->flags) & 0x65) || !arbitrates(q->dcu,id) || !idle(id))
        return WLAN_BAD_TX;

    volatile uint32_t *d = ((volatile DmaBuffers *)x->dma)->tx;
    for (unsigned i=0; i<20; ++i) d[i] = 0;
    uintptr_t data = PAGE(WLAN_TX);
    *(volatile uint16_t *)((uintptr_t)d+74) = bytes;
    d[19] = data;
    ((Setup)word(ops+0x200))(d,bytes+WLAN_FCS,bytes,0,50,code,4,UINT32_MAX,
                             0,3,0,0,q->table,0,q->masks[code],0);
    d[0] = 0;
    d[1] = data;
    // Linux ath5k/desc.h, AR5K_5212_TX_DESC_CTL1_NOACK and XMIT_TRIES0.
    uint32_t no_ack;
    __asm__("movi %0, 1\n\tslli %0, %0, 24" : "=a"(no_ack));
    d[3] &= ~no_ack;
    x->tx_code = d[5] & 31;
    if ((d[2]&4095) != bytes+WLAN_FCS || (d[3]&8191) != bytes ||
        (d[4]>>16) != 4 || x->tx_code != code || (d[10]&1)) return WLAN_BAD_TX;
    barrier();
    ((Head)word(ops+0x1f8))(id,d);
    barrier();
    ((Start)word(ops+0x1fc))(id);
    unsigned start = ticks();
    while (!(d[10]&1)) if ((ticks()-start)>>24) return WLAN_STALLED;
    barrier();
    uint32_t result = 0;
    unsigned status = ((Status)word(ops+0x208))(d,ram+(MAC_CONTEXT-RAM),0,0,(d[16]>>3)&1,&result);
    x->tx_status[0] = d[9];
    x->tx_status[1] = d[10];
    if (!status && (d[9]&1)) ++x->acked;
    else ++x->missed;
    while (!idle(id)) if ((ticks()-start)>>24) return WLAN_STALLED;
    return WLAN_RUNNING;
}
