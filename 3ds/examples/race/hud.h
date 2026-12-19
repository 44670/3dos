// SPDX-License-Identifier: GPL-3.0-only
// One native-resolution overlay shared by both eyes.
#pragma once
#include "batch.h"

static const Texture atlas = {0x18070000, 256, 128, 0, GPU_RGBA4};
static const char glyphs[64][7] = {
    ['0' - 32] = {14, 17, 17, 17, 17, 17, 14}, ['1' - 32] = {4, 12, 4, 4, 4, 4, 14},
    ['2' - 32] = {14, 17, 1, 6, 8, 16, 31},    ['3' - 32] = {30, 1, 1, 14, 1, 1, 30},
    ['4' - 32] = {2, 6, 10, 18, 31, 2, 2},     ['5' - 32] = {31, 16, 16, 30, 1, 1, 30},
    ['6' - 32] = {14, 16, 16, 30, 17, 17, 14}, ['7' - 32] = {31, 1, 2, 4, 8, 8, 8},
    ['8' - 32] = {14, 17, 17, 14, 17, 17, 14}, ['9' - 32] = {14, 17, 17, 15, 1, 1, 14},
    ['A' - 32] = {14, 17, 17, 31, 17, 17, 17}, ['B' - 32] = {30, 17, 17, 30, 17, 17, 30},
    ['C' - 32] = {15, 16, 16, 16, 16, 16, 15}, ['D' - 32] = {30, 17, 17, 17, 17, 17, 30},
    ['E' - 32] = {31, 16, 16, 30, 16, 16, 31}, ['F' - 32] = {31, 16, 16, 30, 16, 16, 16},
    ['G' - 32] = {15, 16, 16, 19, 17, 17, 15}, ['H' - 32] = {17, 17, 17, 31, 17, 17, 17},
    ['I' - 32] = {14, 4, 4, 4, 4, 4, 14},      ['J' - 32] = {1, 1, 1, 1, 17, 17, 14},
    ['K' - 32] = {17, 18, 20, 24, 20, 18, 17}, ['L' - 32] = {16, 16, 16, 16, 16, 16, 31},
    ['M' - 32] = {17, 27, 21, 21, 17, 17, 17}, ['N' - 32] = {17, 25, 21, 19, 17, 17, 17},
    ['O' - 32] = {14, 17, 17, 17, 17, 17, 14}, ['P' - 32] = {30, 17, 17, 30, 16, 16, 16},
    ['Q' - 32] = {14, 17, 17, 17, 21, 18, 13}, ['R' - 32] = {30, 17, 17, 30, 20, 18, 17},
    ['S' - 32] = {15, 16, 16, 14, 1, 1, 30},   ['T' - 32] = {31, 4, 4, 4, 4, 4, 4},
    ['U' - 32] = {17, 17, 17, 17, 17, 17, 14}, ['V' - 32] = {17, 17, 17, 17, 17, 10, 4},
    ['W' - 32] = {17, 17, 17, 21, 21, 21, 10}, ['X' - 32] = {17, 17, 10, 4, 10, 17, 17},
    ['Y' - 32] = {17, 17, 10, 4, 4, 4, 4},     ['Z' - 32] = {31, 1, 2, 4, 8, 16, 31},
    ['/' - 32] = {1, 1, 2, 4, 8, 16, 16},      [':' - 32] = {0, 4, 4, 0, 4, 4, 0},
    ['.' - 32] = {0, 0, 0, 0, 0, 6, 6},        ['-' - 32] = {0, 0, 0, 31, 0, 0, 0}};
static void bake_atlas(void) {
    static _Alignas(32) u16 pixels[256 * 128];
    for (int i = 0; i < 64; i++)
        for (int y = 0; y < 7; y++)
            for (int x = 0; x < 5; x++) {
                if (glyphs[i][y] & (16 >> x))
                    pixels[tile_offset(8 * (i % 16) + x, 10 * (i / 16) + y, 256)] = 0xffff;
            }
    // Chamfered numerals for speed and race position.
    const u8 segments[10] = {0x77, 0x24, 0x5d, 0x6d, 0x2e, 0x6b, 0x7b, 0x25, 0x7f, 0x6f};
    for (int n = 0; n < 10; n++)
        for (int y = 0; y < 19; y++)
            for (int x = 0; x < 13; x++) {
                unsigned mask = (y < 3 ? 1 : y >= 16 ? 64 : y >= 8 && y < 11 ? 8 : 0);
                mask |= x < 3 ? (y < 9 ? 2 : 16) : x >= 10 ? (y < 9 ? 4 : 32) : 0;
                bool corner = (x < 2 ? x : 12 - x) + (y < 2 ? y : 18 - y) < 2 &&
                              (x < 2 || x > 10) && (y < 2 || y > 16);
                if ((segments[n] & mask) && (!corner || n == 1))
                    pixels[tile_offset(16 * n + x, 64 + y, 256)] = 0xffff;
            }
    // A hot lamp, a halo and a solid region for flat panels.
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            float r = sqrtf(sq(x - 31.5f) + sq(y - 31.5f)) / 32;
            int glow = nearest(15 * sq(saturate(1 - r)));
            int face = nearest(15 * saturate(23 * (1 - r)));
            int l = nearest(15 * saturate(1.12f - .38f * r + .26f * falloff(16 * (r - .86f))));
            pixels[tile_offset(192 + x, y, 256)] = 0xfff0 | glow;
            pixels[tile_offset(128 + x, y, 256)] = (0x1110 * l) | face;
            pixels[tile_offset(192 + x, 64 + y, 256)] = 0xffff;
        }
    memcpy((void *)atlas.address, pixels, sizeof(pixels));
    drain();
}
#define WHITE 0xf5fcffffu
#define AQUA 0x61fbffffu
#define AMBER 0xff913effu
#define INK 0x030f26ddu
BATCH(overlay, 512);
static Mesh hud;
static void sprite(int x, int y, int w, int h, int tilt, int u, int v, int du, int dv, u32 color) {
    Vertex *p = reserve_quad(&overlay);
    int s = 16 * u, t = 4096 - 32 * v, end = 16 * (u + du), bottom = t - 32 * dv;
    p[0] = point((x + tilt) * 32, y * 32, 0, color, s, t);
    p[1] = point((x + tilt + w) * 32, y * 32, 0, color, end, t);
    p[2] = point((x + w) * 32, (y + h) * 32, 0, color, end, bottom);
    p[3] = point(x * 32, (y + h) * 32, 0, color, s, bottom);
}
static void strip(int x, int y, int w, int h, int lean, u32 c) {
    sprite(x, y, w, h, lean, 202, 72, 2, 2, c);
}
static void label(int x, int y, const char *s, int scale, u32 c) {
    for (; *s; s++) {
        unsigned i = *s - 32;
        if (i && i < 64)
            sprite(x, y, 5 * scale, 7 * scale, 0, 8 * (i % 16), 10 * (i / 16), 5, 7, c);
        x += 6 * scale;
    }
}
static void digit(int x, int y, unsigned n, u32 c) {
    sprite(x, y, 13, 19, 4, n % 10 * 16, 64, 13, 19, c);
}
static void stamp(int x, int y, unsigned ticks, u32 c) {
    unsigned cs = (unsigned)(ticks * (dt * 100) + .5f);
    char clock[] = "0:00.00";
    clock[0] += cs / 6000 % 10;
    clock[2] += cs / 1000 % 6;
    clock[3] += cs / 100 % 10;
    clock[5] += cs / 10 % 10;
    clock[6] += cs % 10;
    label(x, y, clock, 1, c);
}
static void start_lights(int state) {
    strip(141, 20, 110, 34, 8, 0x04122bf4);
    strip(147, 18, 110, 2, 1, 0xbde2f4ff);
    strip(141, 54, 110, 1, 0, 0x5dd4edff);
    for (int i = 0; i < 3; i++) {
        int x = 170 + 30 * i;
        u32 color = state == 4 ? 0x21ff95ff : 0xff3321ff;
        sprite(x - 13, 24, 26, 26, 0, 128, 0, 64, 64, 0x445978ff);
        sprite(x - 12, 25, 24, 24, 0, 128, 0, 64, 64, 0x010819ff);
        sprite(x - 10, 27, 20, 20, 0, 128, 0, 64, 64, i < state ? color : 0x28324aff);
        if (i < state) {
            sprite(x - 22, 15, 44, 44, 0, 192, 0, 64, 64, color);
            sprite(x - 6, 29, 12, 5, 0, 128, 0, 64, 64, 0xffeee18c);
        }
    }
    strip(154, 56, 87, 13, 3, INK);
    label(160, 59, state == 4 ? "    GO       " : "  TIDELOCK   ", 1, state == 4 ? AQUA : WHITE);
}
static void end_card(void) {
    strip(90, 37, 199, 161, 21, 0x03132bf2);
    strip(111, 34, 199, 3, 0, AQUA);
    strip(90, 198, 199, 2, 0, AMBER);
    label(135, 53, race.rank == 1 ? "FIRST PLACE" : "RACE RESULT", 2, WHITE);
    char pos[] = "P0 / 5";
    pos[1] += race.rank;
    label(135, 79, pos, 1, AMBER);
    stamp(222, 79, race.ticks, AQUA);
    for (int i = 0; i < LAPS; i++) {
        char lap[] = "LAP 1";
        lap[4] += i;
        label(135, 101 + i * 16, lap, 1, WHITE);
        stamp(222, 101 + i * 16, race.splits[i] - (i ? race.splits[i - 1] : 0), WHITE);
    }
    strip(124, 154, 142, 1, 0, 0x4a7996ff);
    label(130, 170, "X RETRY    SELECT LEAVE", 1, AQUA);
}
static void update_hud(void) {
    overlay.used = 0;
    const Craft *v = &race.craft[0];
    if (race.lap == LAPS) {
        end_card();
    } else {
        strip(-10, 7, 65, 26, 6, INK);
        strip(56, 7, 3, 26, 6, AMBER);
        digit(9, 10, race.rank, WHITE);
        label(31, 20, "/ 5", 1, AQUA);
        strip(326, 7, 82, 26, 6, INK);
        char lap[] = "LAP 1/3";
        lap[4] += race.lap;
        label(344, 10, lap, 1, AQUA);
        stamp(344, 22, race.ticks, WHITE);
        int speed = nearest(v->speed * 3.6f);
        strip(312, 196, 94, 36, 9, INK);
        for (int i = 0; i < 3; i++, speed /= 10)
            digit(352 - 15 * i, 200, speed, v->boost > .12f ? AQUA : WHITE);
        label(371, 212, "KM/H", 1, WHITE);
        for (int i = 0; i < 16; i++)
            strip(315 + 5 * i, 223, 4, 5, 1,
                  v->charge * 16 >= i + 1 ? (i < 8 ? 0x2eeefbff : AMBER) : 0x354963ff);
        if (race.drafting || v->charge >= .5f) {
            strip(330, 182, 81, 13, 4, INK);
            label(340, 185, race.drafting ? "IN TOW" : "R BOOST", 1, AQUA);
        }
        if (race.paused) {
            strip(87, 67, 210, 99, 16, 0x03132bf2);
            label(164, 79, "PAUSED", 2, WHITE);
            label(113, 109, "A GAS    B BRAKE    R BOOST", 1, AQUA);
            label(113, 127, "X RESTART", 1, AQUA);
            label(113, 145, "START RESUME   SELECT LEAVE", 1, WHITE);
        } else if (lamps())
            start_lights(lamps());
    }
    hud = seal(&overlay);
}
static void draw_hud(void) {
    C3D_Mtx m;
    Mtx_OrthoTilt(&m, 0, 400, 240, 0, -1, 1, true);
    depth(false, false);
    set_material(&atlas);
    draw_mesh(&m, hud);
}
