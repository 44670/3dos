// SPDX-License-Identifier: GPL-3.0-only
// Settings UI and platform boundary. Both sides run on core 0.
#pragma once
#include "../station.h"

// The platform returns with the radio off, including on error or cancellation.
int setup_scan(unsigned channel);
int setup_test(const WifiProfile *profile, uint8_t seed[64]);
void setup_found(const WifiNetwork *network);
void setup_status(const char *message);
bool setup_cancelled(void);

static inline void wipe(void *data, size_t n)
{
    volatile uint8_t *p=data;
    while (n--) *p++=0;
}
