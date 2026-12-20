/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include <3dos.h>

/* Collect all labels on the next page before the SD batch ends. */
void labels_reset(void);
void labels_add(const char *text);
bool labels_load(void);
void label(int screen, int x, int center_y, int width, bool enlarge, bool tail,
           d3_color color, const char *text);
