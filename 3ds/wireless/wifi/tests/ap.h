// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "station.h"

void ap_connect(unsigned mode, bool pmf, bool h2e, bool mixed, uint32_t *clock);
void ap_check_leave(void);
void ap_beacon(void);
void ap_rekey(void);
void ap_check_data(void);
void ap_close(void);
int ap_downlink(const uint8_t *frame, size_t n, uint8_t *decoded);
int ap_uplink(const uint8_t *frame, size_t n, uint8_t *decoded);
