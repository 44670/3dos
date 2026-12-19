/* SPDX-License-Identifier: MIT OR GPL-3.0-only */
#ifndef EXAMPLE_CONTROLS_H
#define EXAMPLE_CONTROLS_H

#include <3dos.h>

/* The examples keep their own history of the primary controller and finger. */
typedef struct {
    uint64_t buttons;
    bool down;
    uint32_t finger;
} ControlHistory;

typedef struct {
    uint64_t held, pressed, released;
    bool down, tapped, connected, fresh;
    uint16_t x, y, raw_x, raw_y;
    int16_t lx, ly, rx, ry;
    bool right_stick, zl, zr;
} Controls;

static inline Controls read_controls(ControlHistory *last) {
    const d3_input in = d3_process_events_and_scan_input();
    const d3_gamepad *pad = &in.pad[0];
    const d3_touch *touch = &in.touch[0];
    const d3_finger *p = &touch->fingers[0];
    Controls controls = {
        .held = pad->buttons,
        .pressed = pad->buttons & ~last->buttons,
        .released = last->buttons & ~pad->buttons,
        .down = touch->down,
        .tapped = touch->down && (!last->down || last->finger != p->id),
        .connected = touch->connected,
        .fresh = touch->fresh,
        .x = p->x, .y = p->y, .raw_x = p->raw_x, .raw_y = p->raw_y,
        .lx = pad->lx, .ly = pad->ly, .rx = pad->rx, .ry = pad->ry,
        .right_stick = (pad->capabilities & D3_CAP_RIGHT_STICK) != 0,
        .zl = pad->lt != 0, .zr = pad->rt != 0,
    };
    *last = (ControlHistory){pad->buttons, touch->down, p->id};
    return controls;
}
#endif
