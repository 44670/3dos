// SPDX-License-Identifier: GPL-3.0-only
// Check rounding against a synthetic AP without touching the radio.
#include <assert.h>
#include <limits.h>
#include "../wireless/ar6014/rates.h"

int main(void)
{
    const uint8_t all[] = {0x84,0x8c,18,0x98,36,0xb0,72,96,108};
    const uint8_t sparse[] = {0x84,0x8c,48};
    const uint8_t codes[] = {26,11,15,10,14,9,13,8,12};
    for (unsigned i=0; i<sizeof(all); ++i) {
        unsigned mbps = (all[i]&127)/2;
        Rate r = choose_rate(mbps, 1u<<codes[i], all, sizeof(all));
        assert(r.mbps == mbps && r.code == codes[i]);
    }
    assert(choose_rate(20, UINT32_MAX, all, sizeof(all)).mbps == 18);
    assert(choose_rate(21, UINT32_MAX, all, sizeof(all)).mbps == 18);
    assert(choose_rate(20, UINT32_MAX, sparse, sizeof(sparse)).mbps == 24);
    assert(choose_rate(0, UINT32_MAX, all, sizeof(all)).mbps == 2);
    assert(choose_rate(-1, UINT32_MAX, all, sizeof(all)).mbps == 0);
    assert(choose_rate(INT_MAX, UINT32_MAX, all, sizeof(all)).mbps == 54);
    assert(choose_rate(6, 0, all, sizeof(all)).mbps == 0);
    assert(ack_duration(2, all, sizeof(all)) == 258);
    assert(ack_duration(6, all, sizeof(all)) == 60);
    assert(ack_duration(18, all, sizeof(all)) == 48);
    assert(ack_duration(54, all, sizeof(all)) == 44);
    return 0;
}
