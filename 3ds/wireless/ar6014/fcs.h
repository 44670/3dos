// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <string.h>
#include "layout.h"

// The MAC appends FCS on transmit. Check it on receive before parsing any
// network data. An aligned QoS payload may carry two bytes of DMA padding
// after its 26-byte header. They are excluded from the over-the-air CRC.
static inline int wlan_crc(const uint8_t *frame, unsigned len)
{
    uint32_t crc=UINT32_MAX;
    while (len--) {
        crc ^= *frame++;
        for (unsigned bit=0; bit<8; ++bit)
            crc=(crc>>1)^((0u-(crc&1))&0xedb88320u);
    }
    return crc==0xdebb20e3u;
}

static inline unsigned wlan_check_frame(uint8_t *f, unsigned n)
{
    if (n<24+WLAN_FCS || n>WLAN_RX_BYTES) return 0;
    if (wlan_crc(f,n)) return n-WLAN_FCS;
    if (f[0]!=0x88 || n<28+WLAN_FCS) return 0;
    memmove(f+26,f+28,n-28);
    return wlan_crc(f,n-2) ? n-2-WLAN_FCS : 0;
}
