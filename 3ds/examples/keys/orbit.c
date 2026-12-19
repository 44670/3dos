/* SPDX-License-Identifier: MIT OR GPL-3.0-only */
/* A small stereo software renderer. All geometry uses the same world space. */
#include "orbit.h"
#include <3dos.h>
#include <string.h>

typedef struct { float x, y, z; } Vec;
typedef struct { int r, g, b; } Color;
typedef struct {
    d3_color *pixels;
    float eye, tilt_s, tilt_c, roll_s, roll_c;
} View;

enum { W = D3_TOP_WIDTH, H = D3_HEIGHT, SEGMENTS = 24, RADIUS = 68 };
static uint16_t depth[W * H];

/* Angles are in turns. Fold onto a quarter turn before evaluating sine. */
static float sine(float t) {
    t -= (int)t;
    if (t < 0) t += 1;
    if (t > 0.5f) t -= 1;
    float x = 4 * t;
    if (x > 1) x = 2 - x;
    if (x < -1) x = -2 - x;
    float q = x * x;
    return x * (1.5707963f - q * (0.6459641f - q * (0.0796926f - q * 0.0046818f)));
}

static Vec rotate(const View *v, float x, float y, float z) {
    float h = y * v->tilt_c - z * v->tilt_s;
    return (Vec){x * v->roll_c - h * v->roll_s, x * v->roll_s + h * v->roll_c,
                 y * v->tilt_s + z * v->tilt_c};
}

static Vec project(const View *v, Vec p) {
    /* Parallel cameras converge on the LCD plane at z = 0. Reciprocal
     * distance is linear across each projected triangle. */
    float s = 460.0f / (460.0f - p.z);
    return (Vec){200 + (p.x - v->eye) * s + v->eye, 120 - p.y * s, 4194304 * s};
}

static int edge(float x, int end) {
    return x < 0 ? 0 : x >= end ? end : (int)(x + 0.5f);
}

static void triangle(const View *v, Vec a, Vec b, Vec c, d3_color color) {
    if (a.x > b.x) { Vec t = a; a = b; b = t; }
    if (b.x > c.x) { Vec t = b; b = c; c = t; }
    if (a.x > b.x) { Vec t = a; a = b; b = t; }
    float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (area > -0.05f && area < 0.05f) return;
    float dz = ((b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z)) / area;
    if (dz > 8388608 || dz < -8388608) return;
    float dy = (c.y - a.y) / (c.x - a.x);
    float slope = (c.z - a.z) / (c.x - a.x);
    /* Walk the long edge in X and fill contiguous LCD columns in Y. */
    for (int half = 0; half < 2; half++) {
        Vec p = half ? b : a, q = half ? c : b;
        int start = edge(p.x, W), end = edge(q.x, W);
        if (start == end) continue;
        float short_dy = (q.y - p.y) / (q.x - p.x);
        for (int x = start; x < end; x++) {
            float dx = x + 0.5f - a.x;
            float y = a.y + dx * dy, other = p.y + (x + 0.5f - p.x) * short_dy;
            int lo = edge(y, H), hi = edge(other, H);
            if (lo > hi) { int t = lo; lo = hi; hi = t; }
            if (lo == hi) continue;
            int z = (int)(a.z + dx * slope + (lo + 0.5f - y) * dz);
            int i = x * H + H - 1 - lo;
            for (int row = lo; row < hi; row++, i--, z += (int)dz) {
                if ((z >> 8) > depth[i]) {
                    depth[i] = z >> 8;
                    v->pixels[i] = color;
                }
            }
        }
    }
}

static float sunlight(Vec n) {
    return -0.64f * n.x + 0.60f * n.y + 0.48f * n.z;
}

static d3_color shade(Color color, float light) {
    float k = light < 0 ? 0.26f : 0.26f + 0.74f * light;
    return D3_RGB(color.r * k, color.g * k, color.b * k);
}

static void sphere(const View *v, Vec center, int radius, float spin, Color base) {
    static const Color bands[] = {
        {179,235,234}, {72,172,213}, {56,123,199}, {96,208,215},
        {59,179,203}, {39,138,185}, {57,201,195}, {96,229,205},
        {69,197,202}, {153,236,212}, {104,220,215}, {224,255,247}
    };
    int count = radius == RADIUS ? SEGMENTS : SEGMENTS / 2;
    Vec row[2][SEGMENTS + 1];
    for (int j = 0; j <= count / 2; j++) {
        float lat = (float)j / count - 0.25f;
        float h = sine(lat), r = sine(lat + 0.25f);
        Vec *lower = row[!(j & 1)], *upper = row[j & 1];
        for (int i = 0; i <= count; i++) {
            float angle = spin + (float)(i % count) / count;
            Vec n = rotate(v, r * sine(angle + 0.25f), h, r * sine(angle));
            upper[i] = project(v, (Vec){center.x + n.x * radius, center.y + n.y * radius,
                                       center.z + n.z * radius});
            if (!j || !i) continue;
            float mid = lat - 0.5f / count, az = angle - 0.5f / count;
            float ring = sine(mid + 0.25f);
            Vec normal = rotate(v, ring * sine(az + 0.25f), sine(mid), ring * sine(az));
            if (normal.z < -0.25f) continue;
            Color tint = radius == RADIUS ? bands[j - 1] : base;
            d3_color color = shade(tint, sunlight(normal));
            triangle(v, lower[i-1], lower[i], upper[i], color);
            triangle(v, lower[i-1], upper[i], upper[i-1], color);
        }
    }
}

static void rings(const View *v) {
    static const struct { int inner, outer; Color color; } belts[] = {
        {85, 88, {239,142,120}}, {91, 103, {255,176,118}},
        {103, 113, {255,219,146}}, {118, 123, {245,152,130}}, {126, 128, {255,218,171}}
    };
    for (unsigned j = 0; j < sizeof(belts) / sizeof(belts[0]); j++) {
        Vec a = {0}, b = {0};
        int r = belts[j].inner, s = belts[j].outer;
        for (int i = 0; i <= 48; i++) {
            Vec n = rotate(v, sine(i / 48.0f + 0.25f), 0, sine(i / 48.0f));
            Vec c = project(v, (Vec){n.x * r, n.y * r, n.z * r});
            Vec d = project(v, (Vec){n.x * s, n.y * s, n.z * s});
            if (i) {
                float dot = sunlight(n);
                float distance = (r + s) * 0.5f;
                bool shadow = dot < 0 && distance * distance * (1 - dot * dot) < RADIUS * RADIUS;
                d3_color color = shade(belts[j].color, shadow ? 0 : 0.87f + dot * 0.12f);
                triangle(v, a, b, c, color);
                triangle(v, b, c, d, color);
            }
            a = c;
            b = d;
        }
    }
}

static void sky(const View *v) {
    unsigned random = 421;
    for (int i = 0; i < 186; i++) {
        random = random * 1664525u + 1013904223u;
        int x = 2 + (random & 65535) % (W - 4) + (int)(v->eye * (i % 3 + 1) * 0.12f);
        int y = 2 + (random >> 16) % (H - 4);
        if (x < 1 || x >= W - 1) continue;
        d3_color *star = v->pixels + x * H + y;
        *star = i % 3 ? D3_RGB(91,111,159) : D3_RGB(242,224,193);
        if (i % 15 == 0) {
            star[1] = star[-1] = star[H] = star[-H] = D3_RGB(119,152,198);
        }
    }
}

void orbit_draw(float turns, int tilt, int roll, int disparity) {
    float pitch = 0.055f + tilt * 0.000030f;
    float bank = 0.047f + roll * 0.000035f;
    View v = {.tilt_s = sine(pitch), .tilt_c = sine(pitch + 0.25f),
              .roll_s = sine(bank), .roll_c = sine(bank + 0.25f)};
    int eyes = d3_3ds_top_mode() == D3_TOP_3D ? 2 : 1;
    /* At z = 120 near the front rim, the two projected x coordinates
     * differ by 2 * eye * 120 / (460 - 120) pixels. */
    float eye = eyes == 1 ? 0 : disparity * (340.0f / 240.0f);
    for (int i = 0; i < eyes; i++) {
        v.eye = i ? eye : -eye;
        v.pixels = d3_framebuffer(i ? D3_TOP_RIGHT : D3_TOP);
        memset(depth, 0, sizeof(depth));
        sky(&v);
        sphere(&v, (Vec){0}, RADIUS, turns, (Color){0});
        rings(&v);
        float t = turns * 2 + 0.04f;
        Vec moon = rotate(&v, 144 * sine(t + 0.25f), 14, 144 * sine(t));
        sphere(&v, moon, 14, turns, (Color){255,190,137});
        t = 0.56f - turns * 3;
        moon = rotate(&v, 154 * sine(t + 0.25f), 35, 154 * sine(t));
        sphere(&v, moon, 9, turns, (Color){208,181,255});
    }
}
