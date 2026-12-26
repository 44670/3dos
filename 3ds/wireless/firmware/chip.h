// SPDX-License-Identifier: GPL-3.0-only
// Windowed ABI for the on-chip services on BMI revision 0x2300006f.
#pragma once
#include "layout.h"

typedef unsigned (*WordCall)(unsigned);
typedef unsigned (*Allocate)(unsigned, unsigned);

typedef struct {
    WlanBuffers receive;
    uint32_t tx[20];
} DmaBuffers;

typedef struct {
    uintptr_t methods, queues, table, rate_ref;
    unsigned number, dcu, flags;
    uint16_t masks[32];
} Queue;

typedef struct {
    uintptr_t begin, end, scratch, board, device, mac;
    uint32_t settings, domain;
    Queue q;
} Radio;
_Static_assert(RADIO_STATE + sizeof(Radio) <= WLAN_TX, "radio state");
_Static_assert(sizeof(DmaBuffers) % 16 == 0, "DMA allocation");

// ROM code keeps LITBASE enabled. Form addresses without a literal pool.
#define INLINE static inline __attribute__((always_inline))
#define PAGE(base) ({ uintptr_t p_; \
    __asm__("movi %0, %1\n\tslli %0, %0, 12" : "=a"(p_) : "i"((base) >> 12)); p_; })
INLINE unsigned dma_bytes(void)
{
    unsigned n;
    __asm__("movi %0, %1\n\tslli %0, %0, 4" : "=a"(n) : "i"(sizeof(DmaBuffers)/16));
    return n;
}
INLINE uintptr_t address(uint32_t raw)
{
    uintptr_t bit;
    __asm__("movi %0, 1\n\tslli %0, %0, 22" : "=a"(bit));
    return raw | bit;
}
INLINE volatile WlanExchange *mailbox(void)
{
    return (volatile WlanExchange *)(PAGE(MAILBOX) + (MAILBOX & 4095));
}
INLINE Radio *radio(void) { return (Radio *)PAGE(RADIO_STATE); }
INLINE uint32_t word(uintptr_t p) { return *(volatile uint32_t *)p; }
INLINE void store(uintptr_t p, uint32_t v) { *(volatile uint32_t *)p = v; }
INLINE void barrier(void) { __asm__ volatile("memw" ::: "memory"); }
INLINE unsigned ticks(void)
{
    unsigned value;
    __asm__ volatile("rsr %0, ccount" : "=a"(value) :: "memory");
    return value;
}
INLINE int callable(uint32_t p)
{
    return !(p & 3) && (p >> 17) - ((ROM + CODE_ALIAS) >> 17) < 2;
}
INLINE int overlaps(uintptr_t p, uintptr_t limit, uintptr_t low, uintptr_t high)
{
    return p < high && low < limit;
}

uintptr_t object(Radio *r, uint32_t raw, unsigned bytes);
int prepare_tx(Radio *r);
unsigned transmit(volatile WlanExchange *x);
