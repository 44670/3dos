/* SPDX-License-Identifier: MIT OR GPL-3.0-only */
/* Hello 3DOS. Interactive sound, stereo and input demos with no external assets. */
#include <3dos.h>
#include "orbit.h"

#define INK D3_RGB(19, 23, 38)
#define PANEL D3_RGB(34, 41, 63)
#define GRID D3_RGB(51, 61, 83)
#define QUIET D3_RGB(160, 174, 199)
#define MILK D3_RGB(251, 247, 228)
#define JADE D3_RGB(74, 232, 191)
#define LEAF D3_RGB(32, 126, 120)
#define PEACH D3_RGB(255, 147, 103)
#define GOLD D3_RGB(255, 208, 99)
#define LILAC D3_RGB(187, 162, 255)
#define KEY_SHADOW D3_RGB(162, 159, 150)

enum { T = D3_TOP, B = D3_BOTTOM, KEY_WIDTH = 38, KEY_TOP = 51, KEY_END = 201 };
static const char *const names[] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B", "C"
};
static const uint16_t tenths[] = {
    2616, 2772, 2937, 3111, 3296, 3492, 3700, 3920, 4153, 4400, 4662, 4939, 5233
};
static const int white[] = {0, 2, 4, 5, 7, 9, 11, 12};
static const int black[] = {1, 3, -1, 6, 8, 10, -1};
static const int8_t wave[] = {
    0, 16, 31, 45, 59, 71, 81, 89, 95, 99, 100, 99, 95, 89, 81, 71, 59, 45, 31, 16,
    0,-16,-31,-45,-59,-71,-81,-89,-95,-99,-100,-99,-95,-89,-81,-71,-59,-45,-31,-16
};

enum { LENGTH = 8000 };
_Alignas(32) static int16_t pluck[LENGTH];
static int note, octave = 4, last_touch = -1;
static bool pulse, sounding;
static bool launched, input_shortcut, menu_error;
static unsigned phase;
static uint32_t status;
enum Demo { GALLERY, PIANO, ORBIT, INPUTS };
static enum Demo demo, selected = PIANO, previous = PIANO;
static const char *const titles[] = {"Hello 3DOS", "Piano", "3D Orbit", "Input monitor"};
static const d3_color colors[] = {MILK, JADE, LILAC, GOLD};
static bool paused, stereo, adjustable, eye_check;
static int disparity = 20, position = D3_BARRIER_FIXED;
static enum { NONE, DEPTH, POSITION } drag;
static uint32_t last_time, elapsed;

static void prepare_audio(void) {
    /* Exactly 40 samples per period. Change pitch with the hardware timer. */
    for (int i = 0; i < LENGTH; i++) {
        int amplitude = (LENGTH - i) * 256 / LENGTH;
        int attack = i < 36 ? i : 36;
        int v = wave[i % 40] * 145 + wave[i * 2 % 40] * 40 + wave[i * 3 % 40] * 18;
        pluck[i] = (int16_t)((v * amplitude / 256) * amplitude * attack / (256 * 36));
    }
}

static int pitch(void) {
    return (tenths[note] << (octave - 3)) / 2;
}

static void stop(void) {
    d3_audio_stop(0);
    d3_audio_stop(8);
    sounding = false;
}

static void play(void) {
    stop();
    phase = 0;
    int hz = pitch();
    if (pulse)
        sounding = d3_audio_tone(8, (hz + 5) / 10, 35, 35);
    else
        sounding = d3_audio_play(0, pluck, LENGTH, hz * 4, 167, 167, false);
    d3_debug_log(pulse ? "Pulse " : "Pluck ");
    d3_debug_log(names[note]);
    char end[] = "0\n";
    end[0] += octave + (note == 12);
    d3_debug_log(end);
}

static int key_at(int x, int y) {
    if (y < KEY_TOP || y >= KEY_END || x < 8 || x >= 312) return -1;
    if (y < KEY_TOP + 88) {
        for (int i = 0; i < 7; i++) {
            int left = 8 + KEY_WIDTH * (i + 1) - 11;
            if (black[i] >= 0 && x >= left && x < left + 22) return black[i];
        }
    }
    return white[(x - 8) / KEY_WIDTH];
}

static void piano_input(const d3_input *in) {
    int old = note, oct = octave;
    bool touch = (in->held & D3_KEY_TOUCH) != 0;
    int hit = touch ? key_at(in->x, in->y) : -1;
    bool down = (in->pressed & D3_KEY_TOUCH) && in->y < KEY_TOP;
    if ((in->pressed & (D3_KEY_L | D3_KEY_DOWN)) || (down && in->x < 72)) {
        if (octave > 3) octave--;
    }
    if ((in->pressed & (D3_KEY_R | D3_KEY_UP)) || (down && in->x >= 248)) {
        if (octave < 5) octave++;
    }
    if (in->pressed & D3_KEY_LEFT) note = (note + 12) % 13;
    if (in->pressed & D3_KEY_RIGHT) note = (note + 1) % 13;
    if (hit >= 0) note = hit;
    bool change_voice = in->pressed & D3_KEY_X;
    if (change_voice) {
        stop();
        pulse = !pulse;
    }
    bool held = hit >= 0 || (in->held & D3_KEY_A);
    bool trigger = (in->pressed & D3_KEY_A) || (hit >= 0 && hit != last_touch);
    if ((in->held & D3_KEY_B) || (pulse && !held && sounding)) stop();
    else if (trigger || (held && (old != note || oct != octave || change_voice))) play();
    if (sounding && !d3_audio_playing(pulse ? 8 : 0)) sounding = false;
    last_touch = hit;
    if (sounding) phase = (phase + 1) % 40;
}

static void show(enum Demo next) {
    if (demo == PIANO) stop();
    if (demo == ORBIT && stereo) d3_set_top_mode(D3_TOP_2D);
    if (next == INPUTS) previous = demo;
    demo = next;
    last_touch = -1;
    if (demo == ORBIT) {
        stereo = d3_set_top_mode(D3_TOP_3D);
        adjustable = stereo && d3_set_barrier_position(position);
        eye_check = false;
        drag = NONE;
        last_time = d3_time_us();
    }
    d3_debug_log(demo == PIANO ? "Keyboard" : titles[demo]);
    d3_debug_log("\n");
}

static void move_barrier(int next) {
    if (next == position || !d3_set_barrier_position(next)) return;
    position = next;
    if (position == D3_BARRIER_FIXED) {
        d3_debug_log("Barrier fixed\n");
    } else {
        char line[] = "Barrier 00\n";
        line[8] += position / 10;
        line[9] += position % 10;
        d3_debug_log(line);
    }
}

static int depth_y(void) { return adjustable ? 82 : 115; }

/* Both tracks run from x = 40 to x = 280. Round to the nearest stop. */
static int slider_value(int x, int steps) {
    if (x <= 40) return 0;
    if (x >= 280) return steps;
    return ((x - 40) * steps + 120) / 240;
}

static void orbit_input(const d3_input *in) {
    if (in->pressed & D3_KEY_B) { show(GALLERY); return; }
    if (in->pressed & D3_KEY_A) paused = !paused;
    if (!stereo) return;
    if (in->pressed & (D3_KEY_START | D3_KEY_X)) {
        eye_check = !eye_check;
        d3_debug_log(eye_check ? "Eye check\n" : "3D Orbit\n");
    }
    if ((in->pressed & D3_KEY_L) && disparity > 0) disparity -= 2;
    if ((in->pressed & D3_KEY_R) && disparity < 24) disparity += 2;
    if (adjustable) {
        /* The fixed slit lies between positions 5 and 6. */
        if (in->pressed & D3_KEY_LEFT)
            move_barrier(position == D3_BARRIER_FIXED ? 5 : (position + 11) % 12);
        if (in->pressed & D3_KEY_RIGHT)
            move_barrier(position == D3_BARRIER_FIXED ? 6 : (position + 1) % 12);
    }
    if (!(in->held & D3_KEY_TOUCH)) { drag = NONE; return; }
    if (in->pressed & D3_KEY_TOUCH) {
        drag = NONE;
        if (in->y >= depth_y() - 21 && in->y <= depth_y() + 19) drag = DEPTH;
        if (adjustable && in->y >= 136 && in->y < 177) drag = POSITION;
        if (adjustable && in->y >= 105 && in->y < 136 && in->x >= 224 && in->x < 306)
            move_barrier(D3_BARRIER_FIXED);
    }
    if (drag == DEPTH) disparity = 2 * slider_value(in->x, 12);
    if (drag == POSITION) move_barrier(slider_value(in->x, 11));
}

static void update(const d3_input *in) {
    if (in->pressed & D3_KEY_Y) {
        if (demo != GALLERY) show(GALLERY);
    } else if ((in->pressed & D3_KEY_START) && !(demo == ORBIT && stereo)) {
        show(demo == INPUTS ? previous : INPUTS);
    } else if (demo == GALLERY) {
        if (in->pressed & D3_KEY_UP) selected = selected == PIANO ? INPUTS : selected - 1;
        if (in->pressed & D3_KEY_DOWN) selected = selected == INPUTS ? PIANO : selected + 1;
        bool open = in->pressed & D3_KEY_A;
        if ((in->pressed & D3_KEY_TOUCH) && in->x >= 12 && in->x < 308 &&
                in->y >= 40 && in->y < 206 && (in->y - 40) % 58 < 50) {
            selected = PIANO + (in->y - 40) / 58;
            open = true;
        }
        if (open) show(selected);
    } else if (demo == PIANO) {
        piano_input(in);
    } else if (demo == ORBIT) {
        orbit_input(in);
    }
}

static bool same(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static int coordinate(const char **text, int limit) {
    const char *p = *text;
    if (*p < '0' || *p > '9') return -1;
    int v = 0;
    while (*p >= '0' && *p <= '9') {
        v = v * 10 + *p++ - '0';
        if (v >= limit) return -1;
    }
    *text = p;
    return v;
}

static void open_menu(void) {
    const char *args[] = {input_shortcut ? "inputs" : "keys"};
    int result = d3_return_to_menu(1, args);
    menu_error = true;
    d3_debug_log(result == D3_EXEC_NOT_FOUND ? "Missing /3dos/menu.3dox\n" :
                 "Could not start SD menu\n");
}

/* Exercise the normal input path from the host without touching the device. */
static void console_input(d3_input *in) {
    static const char *const buttons[] = {
        "A", "B", "SELECT", "START", "RIGHT", "LEFT", "UP", "DOWN", "R", "L", "X", "Y"
    };
    char line[D3_DEBUG_LINE_SIZE];
    int n = d3_debug_readline(line, sizeof(line));
    if (n <= 0) return;
    if (same(line, "help")) {
        d3_debug_log("press BUTTON | tap X Y | state | menu | help\n");
        return;
    }
    if (same(line, "menu")) {
        open_menu();
        return;
    }
    if (same(line, "state")) {
        static const char *const names[] = {"Demos\n", "Keyboard\n", "3D Orbit\n", "Inputs\n"};
        d3_debug_log(demo == ORBIT && eye_check ? "Eye check\n" : names[demo]);
        d3_debug_log(pulse ? "Voice pulse\n" : "Voice pluck\n");
        return;
    }
    uint32_t mask = 0;
    if (n > 6 && line[3] != ' ' && line[5] == ' ') {
        line[5] = 0;
        if (same(line, "press")) {
            for (int i = 0; i < 12; i++)
                if (same(line + 6, buttons[i])) mask = 1u << i;
        }
    } else if (n >= 7 && line[3] == ' ') {
        line[3] = 0;
        const char *args = line + 4;
        int x = coordinate(&args, D3_BOTTOM_WIDTH);
        int y = (x >= 0 && *args++ == ' ') ? coordinate(&args, D3_HEIGHT) : -1;
        if (same(line, "tap") && y >= 0 && !*args) {
            mask = D3_KEY_TOUCH;
            in->x = x;
            in->y = y;
            last_touch = -1;
        }
    }
    if (!mask) {
        d3_debug_log("Invalid command. Try help.\n");
        return;
    }
    in->pressed |= mask;
    in->held |= mask;
    in->released &= ~mask;
    d3_debug_log("Input accepted\n");
}

static void box(int screen, int x, int y, int w, int h, int r, d3_color color) {
    d3_fill_rect(screen, x + r, y, w - 2 * r, h, color);
    d3_fill_rect(screen, x, y + r, w, h - 2 * r, color);
    for (int i = 0; i < 4; i++)
        d3_fill_circle(screen, x + ((i & 1) ? w - 1 - r : r),
                      y + ((i & 2) ? h - 1 - r : r), r, color);
}

static void number(int screen, int x, int y, int scale, int value, d3_color color) {
    char s[12];
    int pos = 11;
    unsigned n = value < 0 ? 0u - (unsigned)value : (unsigned)value;
    s[pos] = 0;
    do {
        s[--pos] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    if (value < 0) s[--pos] = '-';
    d3_text(screen, x, y, scale, color, s + pos);
}

static void heading(const char *name) {
    int heights[] = {6, 14, 22, 10, 16};
    for (int i = 0; i < 5; i++) {
        d3_fill_rect(T, 17 + 5 * i, 23 - heights[i] / 2, 3, heights[i], JADE);
    }
    d3_text(T, 51, 16, 2, MILK, name);
    bool live = d3_debug_active();
    box(T, 291, 12, 92, 22, 9, PANEL);
    d3_fill_circle(T, 303, 23, 3, live ? JADE : GOLD);
    d3_text(T, 314, 20, 1, MILK, live ? "USB DEBUG" :
            d3_boot_source() == D3_BOOT_USB ? "USB BOOT" : "SD CARD");
}

static void button(int x, const char *key, const char *label, d3_color color) {
    int w = key[1] ? 40 : 20;
    box(T, x, 193, w, 20, 6, color);
    d3_text(T, x + (w == 20 ? 7 : 5), 200, 1, INK, key);
    d3_text(T, x + w + 7, 200, 1, MILK, label);
}

static void illustration(void) {
    box(T, 234, 57, 138, 108, 9, INK);
    if (selected == PIANO) {
        for (int i = 0; i < 8; i++) {
            int x = 248 + 14 * i;
            box(T, x, 79, 12, 64, 2, i == 2 ? JADE : MILK);
        }
        for (int i = 0; i < 7; i++)
            if (black[i] >= 0) box(T, 257 + 14 * i, 79, 8, 37, 2, INK);
        d3_fill_circle(T, 282, 132, 2, LEAF);
    } else if (selected == ORBIT) {
        d3_fill_circle(T, 303, 110, 32, LEAF);
        d3_fill_circle(T, 299, 106, 28, JADE);
        d3_fill_circle(T, 255, 78, 3, LILAC);
        d3_fill_circle(T, 348, 137, 6, PEACH);
        for (int i = 0; i < 5; i++) {
            d3_line(T, 249, 129 + i, 279, 129 + i, GOLD);
            d3_line(T, 279, 129 + i, 341, 105 + i, GOLD);
            d3_line(T, 341, 105 + i, 356, 91 + i, GOLD);
        }
    } else {
        box(T, 250, 82, 106, 58, 16, GRID);
        d3_fill_rect(T, 264, 107, 27, 9, MILK);
        d3_fill_rect(T, 273, 98, 9, 27, MILK);
        for (int i = 0; i < 4; i++) {
            const int x[] = {316, 329, 329, 342}, y[] = {111, 98, 124, 111};
            d3_fill_circle(T, x[i], y[i], 5, colors[i]);
        }
    }
}

static void gallery(void) {
    static const char *const detail[] = {
        "", "Play the touch keyboard", "Tilt a ringed planet", "Check buttons and touch"
    };
    static const char *const feature[] = {
        "", "SOUND  /  CSND", "STEREO  /  RGB565", "CONTROLS  /  ADC"
    };
    box(T, 15, 45, 370, 132, 10, PANEL);
    d3_text(T, 31, 69, 1, colors[selected], feature[selected]);
    d3_text(T, 30, 98, 2, MILK, titles[selected]);
    d3_text(T, 31, 140, 1, QUIET, detail[selected]);
    illustration();
    button(23, "A", "Open", JADE);
    button(135, "Y", "Demos", LILAC);
    button(268, "START", "Inputs", GOLD);
    d3_text(B, 15, 14, 2, MILK, "Choose a demo");
    for (enum Demo item = PIANO; item <= INPUTS; item++) {
        int y = 40 + (item - PIANO) * 58;
        bool active = selected == item;
        d3_color accent = colors[item];
        box(B, 12, y, 296, 50, 8, active ? accent : PANEL);
        box(B, 22, y + 9, 32, 32, 6, INK);
        number(B, 33, y + 18, 2, item, accent);
        d3_text(B, 68, y + 18, 2, active ? INK : MILK, titles[item]);
        if (active) d3_text(B, 281, y + 18, 2, INK, ">");
    }
    d3_text(B, 15, 220, 1, QUIET, "D-pad  Select");
    d3_text(B, 189, 220, 1, QUIET, "Tap a demo to open");
}

static void eye_chart(int screen, bool left) {
    d3_rect(screen, 18, 18, 364, 204, GRID);
    d3_fill_rect(screen, 198, 112, 4, 16, JADE);
    d3_fill_rect(screen, 192, 118, 16, 4, JADE);
    d3_text(screen, left ? 78 : 259, 76, 12, MILK, left ? "L" : "R");
    d3_text(screen, 125, 184, 1, JADE, "Close one eye at a time.");
}

static void slider(int y, int steps, int value, d3_color accent) {
    int x = 40 + (value * 240 + steps / 2) / steps;
    d3_fill_rect(B, 40, y - 3, 240, 6, GRID);
    if (value > 0) d3_fill_rect(B, 40, y - 3, x - 40, 6, accent);
    for (int i = 0; i <= steps; i++)
        d3_fill_circle(B, 40 + (i * 240 + steps / 2) / steps, y, 2, INK);
    if (value >= 0) {
        d3_fill_circle(B, x, y, 9, MILK);
        d3_fill_circle(B, x, y, 5, accent);
    }
}

static void orbit(const d3_input *in) {
    uint32_t now = d3_time_us(), delta = now - last_time;
    last_time = now;
    stereo = d3_top_mode() == D3_TOP_3D;
    if (!stereo) eye_check = adjustable = false;
    if (eye_check) {
        eye_chart(D3_TOP, true);
        eye_chart(D3_TOP_RIGHT, false);
    } else {
        if (!paused) elapsed = (elapsed + (delta > 50000 ? 50000 : delta)) % 24000000;
        orbit_draw(elapsed / 24000000.0f, in->circle_y, in->circle_x, disparity);
    }
    d3_text(B, 18, 18, 2, MILK, eye_check ? "Eye check" : "3D Orbit");
    box(B, 197, 12, 106, 26, 9, PANEL);
    d3_text(B, 217, 22, 1, stereo ? JADE : GOLD, stereo ? "STEREO 3D" : "2D PREVIEW");
    if (stereo) {
        int y = depth_y();
        box(B, 14, y - 38, 292, 58, 9, PANEL);
        d3_text(B, 28, y - 26, 1, QUIET, "L / R   Ring disparity");
        number(B, 243, y - 30, 2, disparity, LILAC);
        d3_text(B, 273, y - 24, 1, LILAC, "px");
        slider(y, 12, disparity / 2, LILAC);
        if (adjustable) {
            bool fixed = position == D3_BARRIER_FIXED;
            box(B, 14, 107, 292, 68, 9, PANEL);
            d3_text(B, 28, 118, 1, QUIET, "Barrier position");
            if (!fixed) number(B, 166, 114, 2, position, JADE);
            box(B, 229, 111, 71, 22, 7, fixed ? JADE : GRID);
            d3_text(B, 250, 118, 1, fixed ? INK : MILK, "Fixed");
            slider(149, 11, fixed ? -1 : position, JADE);
            d3_text(B, 36, 162, 1, QUIET, "0");
            d3_text(B, 275, 162, 1, QUIET, "11");
        }
    } else {
        box(B, 14, 54, 292, 94, 10, PANEL);
        d3_text(B, 32, 78, 1, GOLD, "Stereo display unavailable");
        d3_text(B, 32, 111, 1, MILK, "Showing a single camera view.");
    }
    d3_text(B, 18, 186, 1, JADE, paused ? "A  Resume" : "A  Pause");
    if (stereo) d3_text(B, 100, 186, 1, LILAC, eye_check ? "START / X  Orbit" : "START / X  Eye check");
    d3_text(B, 257, 186, 1, PEACH, "B  Back");
    d3_text(B, 18, 207, 1, MILK, eye_check ? "Left eye  L      Right eye  R" : "Circle Pad  Tilt");
    if (adjustable && !eye_check) d3_text(B, 163, 207, 1, MILK, "Left / Right  Position");
}

static void scope(void) {
    d3_color trace = pulse ? PEACH : JADE;
    box(T, 15, 48, 370, 125, 9, PANEL);
    d3_text(T, 30, 63, 1, QUIET, "NOTE");
    d3_text(T, 28, 84, 6, MILK, names[note]);
    number(T, names[note][1] ? 98 : 65, 105, 3, octave + (note == 12), trace);
    number(T, 30, 145, 1, (pitch() + 5) / 10, QUIET);
    d3_text(T, 60, 145, 1, QUIET, "Hz");
    box(T, 132, 60, 241, 101, 6, INK);
    for (int y = 79; y < 156; y += 10)
        for (int x = 143; x < 370; x += 10) d3_pixel(T, x, y, GRID);
    d3_text(T, 144, 70, 1, trace, pulse ? "PULSE" : "PLUCK");
    d3_text(T, 314, 70, 1, (status & D3_READY_AUDIO) ? QUIET : PEACH,
            !(status & D3_READY_AUDIO) ? "NO AUDIO" : sounding ? "PLAYING" : "READY");
    int previous = 118;
    for (int x = 0; x < 219; x++) {
        int i = (x * 40 / 92 + (int)phase) % 40;
        int signal = pulse ? (i < 20 ? 90 : -90) : wave[i] + wave[(i * 2) % 40] / 4;
        int y = 118 - signal * (sounding ? 28 : 19) / 100;
        if (x % 4 == 0)
            d3_line(T, 143 + x, 118, 143 + x, y, pulse ? GRID : D3_RGB(24, 72, 78));
        if (x) {
            d3_line(T, 142 + x, previous, 143 + x, y, trace);
            d3_line(T, 142 + x, previous + 1, 143 + x, y + 1, trace);
        }
        previous = y;
    }
    button(18, "A", "Play", JADE);
    button(102, "B", "Stop", PEACH);
    button(185, "X", "Voice", LILAC);
    button(276, "START", "Inputs", GOLD);
}

static void keyboard(const d3_input *in) {
    box(B, 10, 11, 58, 28, 7, PANEL);
    box(B, 252, 11, 58, 28, 7, PANEL);
    d3_text(B, 22, 18, 2, JADE, "L -");
    d3_text(B, 264, 18, 2, JADE, "+ R");
    d3_text(B, 113, 18, 2, MILK, "Octave");
    number(B, 196, 18, 2, octave, JADE);
    for (int i = 0; i < 8; i++) {
        int x = 9 + i * KEY_WIDTH;
        bool selected = white[i] == note;
        bool active = selected && sounding;
        box(B, x, KEY_TOP, 36, 150, 4, active ? LEAF : KEY_SHADOW);
        box(B, x, KEY_TOP, 36, active ? 147 : 143, 4, active ? JADE : MILK);
        d3_text(B, x + 13, 168 + active * 4, 2, INK, names[white[i]]);
        if (selected) d3_fill_circle(B, x + 18, 155, 4, active ? INK : LEAF);
    }
    for (int i = 0; i < 7; i++) {
        if (black[i] < 0) continue;
        int x = 8 + (i + 1) * KEY_WIDTH - 11;
        bool selected = black[i] == note;
        box(B, x, KEY_TOP, 22, 88, 3, INK);
        box(B, x + 2, KEY_TOP + 2, 18, 78, 2, selected && sounding ? JADE : PANEL);
        if (selected) d3_fill_circle(B, x + 11, 119, 3, sounding ? INK : JADE);
    }
    d3_text(B, 13, 218, 1, QUIET, "D-pad  Select");
    d3_text(B, 197, 218, 1, in->adc ? QUIET : PEACH, in->adc ? "Tap or slide to play" : "Touch offline");
}

static void inputs(const d3_input *in) {
    static const char *const key[] = {
        "A", "B", "SELECT", "START", "RIGHT", "LEFT",
        "UP", "DOWN", "R", "L", "X", "Y"
    };
    for (int i = 0; i < 12; i++) {
        int x = 16 + 62 * (i % 6);
        int y = 50 + 35 * (i / 6);
        unsigned bit = 1u << i;
        d3_color bg = (in->pressed & bit) ? GOLD : (in->held & bit) ? JADE :
                      (in->released & bit) ? PEACH : PANEL;
        box(T, x, y, 56, 28, 5, bg);
        int n = 0;
        while (key[i][n]) n++;
        d3_text(T, x + 28 - n * 3, y + 11, 1, bg == PANEL ? MILK : INK, key[i]);
    }
    d3_text(T, 17, 133, 1, QUIET, "CIRCLE PAD");
    number(T, 17, 151, 2, in->circle_x, MILK);
    number(T, 17, 174, 2, in->circle_y, MILK);
    d3_fill_circle(T, 135, 159, 36, PANEL);
    d3_fill_circle(T, 135 + in->circle_x / 68, 159 - in->circle_y / 68, 6, JADE);
    d3_text(T, 200, 133, 1, QUIET, "TOUCH");
    d3_text(T, 293, 133, 1, QUIET, "RAW ADC");
    number(T, 200, 151, 2, in->x, MILK);
    number(T, 200, 174, 2, in->y, MILK);
    number(T, 293, 151, 2, in->raw_x, LILAC);
    number(T, 293, 174, 2, in->raw_y, LILAC);
    d3_text(T, 17, 212, 1, GOLD, "START  Back");
    d3_text(T, 200, 212, 1, in->adc ? JADE : PEACH,
            !in->adc ? "ADC OFFLINE" : in->adc == D3_ADC_FRESH ? "ADC FRESH" : "ADC WAITING");
    d3_text(T, 293, 212, 1, (status & D3_READY_AUDIO) ? JADE : PEACH,
            (status & D3_READY_AUDIO) ? "AUDIO READY" : "AUDIO OFFLINE");
    for (int x = 0; x < 320; x += 20) d3_line(B, x, 0, x, 239, PANEL);
    for (int y = 0; y < 240; y += 20) d3_line(B, 0, y, 319, y, PANEL);
    d3_rect(B, 0, 0, 320, 240, GRID);
    if (in->held & D3_KEY_TOUCH) {
        d3_line(B, in->x, 0, in->x, 239, JADE);
        d3_line(B, 0, in->y, 319, in->y, JADE);
        d3_fill_circle(B, in->x, in->y, 5, GOLD);
    } else {
        box(B, 73, 102, 174, 36, 7, PANEL);
        d3_text(B, 83, 113, 2, MILK, "Touch to test");
    }
}

int main(int argc, char **argv) {
    status = d3_status();
    d3_debug_log("Hello 3DOS / Pocket Keys\n");
    launched = argc > 0;
    input_shortcut = argc > 1 && same(argv[1], "inputs");
    if (input_shortcut) demo = INPUTS;
    else if (argc > 1 && same(argv[1], "keys")) demo = PIANO;
    for (int i = 0; i < argc; i++) {
        d3_debug_log("Arg ");
        d3_debug_log(argv[i]);
        d3_debug_log("\n");
    }
    d3_debug_log(status & D3_READY_AUDIO ? "CSND ready\n" : "Audio offline\n");
    d3_debug_log(status & D3_READY_ADC ? "ADC ready\n" : "ADC offline\n");
    prepare_audio();
    bool reported = false;
    /* A launch gesture must not reach the next screen. */
    uint32_t carried = launched ? D3_KEY_A | D3_KEY_TOUCH | D3_KEY_SELECT : 0;
    for (;;) {
        d3_input in = d3_process_events_and_scan_input();
        carried &= in.held;
        in.held &= ~carried;
        in.pressed &= ~carried;
        if (d3_debug_active()) console_input(&in);
        if (in.pressed & D3_KEY_SELECT) {
            if (launched) open_menu();
            else if (d3_debug_active()) return 0;
        }
        enum Demo before = demo;
        update(&in);
        if (before != demo) carried |= in.held & (D3_KEY_TOUCH | D3_KEY_A);
        d3_begin_frame(demo == ORBIT ? D3_RGB(10, 15, 36) : INK, INK);
        if (demo == ORBIT) {
            orbit(&in);
        } else {
            heading(demo == PIANO ? "Pocket Keys" : titles[demo]);
            if (demo == GALLERY) gallery();
            else if (demo == INPUTS) inputs(&in);
            else {
                scope();
                keyboard(&in);
            }
            if (demo != GALLERY) d3_text(T, 17, 231, 1, LILAC, "Y  Demos");
        }
        int footer = demo == ORBIT ? B : T;
        if (menu_error) d3_text(footer, 170, 229, 1, PEACH, "Menu launch failed");
        else if (launched) d3_text(footer, 170, 229, 1, QUIET, "SELECT  Menu");
        else if (d3_debug_active()) d3_text(footer, 170, 229, 1, QUIET, "SELECT  Exit to USB");
        if (!d3_present() && !reported) {
            d3_debug_log("Timed display fallback\n");
            reported = true;
        }
    }
}
