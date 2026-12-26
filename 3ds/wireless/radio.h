// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Internal platform driver API, core 0 only. Claim before applying power.
 * A second owner or a missing stop routine is rejected. Stop must quiesce
 * the device with interrupts masked, without filesystem or event calls.
 * Release also runs at exit, on POWER and before a successful handoff. */
int32_t d3_3ds_radio_claim(void (*stop)(void));
void d3_3ds_radio_release(void);

#ifdef __cplusplus
}
#endif
