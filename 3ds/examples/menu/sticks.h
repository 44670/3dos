/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once

#include "../controls.h"

/* Keep reading the same input snapshot while the calibration page is open. */
void sticks_open(void);
bool sticks_input(const Controls *in);
void sticks_draw(void);
