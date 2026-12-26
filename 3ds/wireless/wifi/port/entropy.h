// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>
int wifi_entropy_begin(uint8_t seed[64]);
void wifi_entropy_end(void);
