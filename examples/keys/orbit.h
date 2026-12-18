/* SPDX-License-Identifier: MIT OR GPL-3.0-only */
#pragma once

/* Render both eyes at the same instant. Disparity is in pixels at z = 120. */
void orbit_draw(float turns, int tilt, int roll, int disparity);
