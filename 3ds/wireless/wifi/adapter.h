// SPDX-License-Identifier: GPL-3.0-only
// Internal platform boundary for a saved-network session.
#pragma once
#include "station.h"

// The SDK owns the radio and these temporary buffers. Consume them during
// this call. Return zero only after attaching the stack and obtaining DHCP.
int wifi_adapter_join(WifiProfile *profile, uint8_t seed[64], bool (*cancel)(void));

// Release even a partially started link. Direct handoff passes false and
// requires bounded cleanup without files, console I/O or interrupts.
void wifi_adapter_stop(bool foreground);

// Select the nearest supported rate on an active hardware station.
int wifi_adapter_set_rate(int mbps);
