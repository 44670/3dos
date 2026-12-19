/* SPDX-License-Identifier: GPL-3.0-only */
#include "sticks.h"
#include <stddef.h>

#define BG D3_RGB(19, 23, 38)
#define CARD D3_RGB(35, 44, 65)
#define TEXT D3_RGB(251, 247, 228)
#define GRAY D3_RGB(168, 185, 208)
#define MINT D3_RGB(74, 232, 191)
#define GOLD D3_RGB(255, 208, 99)
#define RED D3_RGB(255, 132, 108)

enum Step { READY, CENTER, RANGE, PREVIEW, RESET };
static enum Step step;
static bool right, extra, available;
static const char *notice;
static d3_stick_calibration trial;
static int16_t raw[2];
static int dot[2], sum[2], samples;
static unsigned directions;

void sticks_open(void) {
    extra = d3_3ds_enable_new3ds_inputs();
    step = READY;
    notice = NULL;
    right = available = false;
    dot[0] = dot[1] = 0;
}

static void measure_center(void) {
    /* Discard a moving window. A large sustained deflection is not neutral. */
    int limit = right ? 64 : 512, jitter = right ? 8 : 24;
    for (int i = 0; i < 2; ++i) {
        if (raw[i] < -limit || raw[i] > limit) {
            samples = 0;
            return;
        }
        if (samples && (raw[i] - trial.low[i] > jitter || trial.high[i] - raw[i] > jitter))
            samples = 0;
    }
    for (int i = 0; i < 2; ++i) {
        if (!samples) {
            sum[i] = 0;
            trial.low[i] = trial.high[i] = raw[i];
        }
        sum[i] += raw[i];
        if (raw[i] < trial.low[i]) trial.low[i] = raw[i];
        if (raw[i] > trial.high[i]) trial.high[i] = raw[i];
    }
    if (++samples < 16) return;
    for (int i = 0; i < 2; ++i) {
        int mean = (sum[i] + (sum[i] < 0 ? -8 : 8)) / 16;
        trial.low[i] = trial.center[i] = trial.high[i] = mean;
    }
    step = RANGE;
    directions = 0;
}

static void extend(void) {
    int minimum = right ? 112 : 640;
    for (int i = 0; i < 2; ++i) {
        if (raw[i] < trial.low[i]) trial.low[i] = raw[i];
        if (raw[i] > trial.high[i]) trial.high[i] = raw[i];
        if (trial.center[i] - trial.low[i] >= minimum) directions |= 1u << (2*i);
        if (trial.high[i] - trial.center[i] >= minimum) directions |= 2u << (2*i);
    }
}

static int preview(int i) {
    int d = raw[i] - trial.center[i];
    int span = d < 0 ? trial.center[i] - trial.low[i] : trial.high[i] - trial.center[i];
    if (d <= -span) return -32768;
    if (d >= span) return 32767;
    return d * (d < 0 ? 32768 : 32767) / span;
}

bool sticks_input(const Controls *in) {
    bool tap = in->tapped && in->x >= 16 && in->x < 304;
    bool accept = (in->pressed & D3_BUTTON_A) || (tap && in->y >= 128 && in->y < 168);
    if (in->pressed & D3_BUTTON_START) return false;
    if ((in->pressed & D3_BUTTON_B) || (tap && in->x > 226 && in->y < 36)) {
        if (step == READY) return false;
        step = READY;
        notice = NULL;
        return true;
    }
    if (step == READY && extra) {
        bool old = right;
        if (in->pressed & (D3_BUTTON_DPAD_LEFT | D3_BUTTON_DPAD_RIGHT)) right = !right;
        if (tap && in->y >= 43 && in->y < 87) right = in->x >= 160;
        if (right != old) notice = NULL;
    }
    available = d3_3ds_stick_raw(right, raw);
    dot[0] = right ? in->rx : in->lx;
    dot[1] = right ? in->ry : in->ly;
    if (step == READY) {
        if ((in->pressed & D3_BUTTON_X) || (tap && in->y >= 182 && in->y < 222)) {
            notice = NULL;
            step = RESET;
        } else if (accept) {
            notice = NULL;
            samples = 0;
            step = CENTER;
        }
    } else if (step == CENTER) {
        if (available) measure_center();
    } else if (step == RANGE) {
        if (available) extend();
        if (accept && directions == 15) step = PREVIEW;
    } else {
        if (step == PREVIEW && available) {
            dot[0] = preview(0);
            dot[1] = preview(1);
        }
        if (accept) {
            if (d3_3ds_save_stick_calibration(right, step == PREVIEW ? &trial : NULL)) {
                notice = step == PREVIEW ? "Calibration saved" : "Defaults restored";
                step = READY;
            } else {
                notice = "SD write failed. Retry or cancel.";
            }
        }
    }
    return true;
}

static void axis_label(int y, const char *axis, int v) {
    char text[] = "      ";
    int n = v < 0 ? -v : v;
    int i = 6;
    do {
        text[--i] = '0' + n % 10;
        n /= 10;
    } while (n);
    if (v != 0) text[--i] = v < 0 ? '-' : '+';
    d3_text(D3_TOP, 222, y, 2, GRAY, axis);
    d3_text(D3_TOP, 256, y, 2, TEXT, text);
}

static void tile(int x, int y, int w, const char *label, d3_color color) {
    d3_fill_rect(D3_BOTTOM, x, y, w, 40, CARD);
    d3_fill_rect(D3_BOTTOM, x, y, 3, 40, color);
    d3_text(D3_BOTTOM, x + 14, y + 13, 2, color, label);
}

void sticks_draw(void) {
    static const char *const action[] = {"A  Calibrate", "Measuring center", "A  Preview", "A  Save", "A  Restore defaults"};
    const char *hint = "Release the stick before starting.";
    if (step == CENTER) hint = "Leave the stick at rest.";
    if (step == RANGE) hint = right ? "Push all four ways with comfortable pressure." :
                                     "Slowly trace the entire outer edge.";
    if (step == PREVIEW) hint = "Check full travel and center before saving.";
    if (step == RESET) hint = "Clear the saved settings for this stick?";
    d3_fill_rect(D3_TOP, 18, 45, 364, 143, CARD);
    d3_fill_circle(D3_TOP, 102, 116, 53, BG);
    d3_line(D3_TOP, 50, 116, 154, 116, CARD);
    d3_line(D3_TOP, 102, 64, 102, 168, CARD);
    for (int i = 0; i < 4; ++i) {
        static const int dx[] = {-59, 59, 0, 0}, dy[] = {0, 0, 59, -59};
        bool hit = directions & (1u << i);
        d3_fill_circle(D3_TOP, 102 + dx[i], 116 + dy[i], 4, step != RANGE ? GRAY : hit ? MINT : GOLD);
    }
    d3_fill_circle(D3_TOP, 102 + dot[0] * 47 / 32767, 116 - dot[1] * 47 / 32767, 5, right ? GOLD : MINT);
    d3_text(D3_TOP, 222, 65, 2, right ? GOLD : MINT, right ? "C-stick" : "Circle Pad");
    axis_label(105, "X", dot[0]);
    axis_label(134, "Y", dot[1]);
    d3_text(D3_TOP, 222, 163, 1, GRAY, step == PREVIEW ? "Preview" : "Current settings");
    d3_text(D3_TOP, 22, 206, 1, notice ? (step == READY ? MINT : RED) : TEXT, notice ? notice : hint);
    d3_text(D3_BOTTOM, 17, 17, 1, GRAY, "STICK CALIBRATION");
    d3_text(D3_BOTTOM, 244, 17, 1, MINT, step == READY ? "B  Back" : "B  Cancel");
    tile(16, 44, extra ? 142 : 288, "Circle Pad", right ? GRAY : MINT);
    if (extra) tile(162, 44, 142, "C-stick", right ? GOLD : GRAY);
    bool waiting = step == RANGE && directions != 15;
    if (step == CENTER) {
        d3_fill_rect(D3_BOTTOM, 16, 104, 288, 5, CARD);
        d3_fill_rect(D3_BOTTOM, 16, 104, samples * 18, 5, MINT);
    } else if (step == RANGE) {
        d3_text(D3_BOTTOM, 17, 102, 1, GRAY, "Reach each gold marker.");
    } else if (step == READY && extra) {
        d3_text(D3_BOTTOM, 17, 102, 1, GRAY, "Left / Right  Select stick");
    }
    tile(16, 128, 288, action[step], waiting || step == CENTER ? GRAY : MINT);
    if (step == READY) tile(16, 182, 288, "X  Restore defaults", GOLD);
    else if (step != RESET && !available)
        d3_text(D3_BOTTOM, 17, 198, 1, GRAY, "Waiting for input...");
}
