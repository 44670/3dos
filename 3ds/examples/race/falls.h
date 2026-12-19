// SPDX-License-Identifier: GPL-3.0-only
// Local-space spillways. A crossing opens the sheet, spreads light onto the
// circuit and launches ice along a precomputed ballistic path.
#pragma once
#include "water.h"

enum { SHARDS = 28, FLIGHT = 36 };
typedef struct {
    float x, y, z, w, lean;
} Shard;
static Shard burst[FLIGHT][SHARDS];
static Track anchor;
static float gate_yaw, gate_pitch;
static Mesh curtain, shafts;
static bool in_fall;
BATCH(sheet, 160);
BATCH(scatter, 512);

static void bake_burst(void) {
    for (int n = 0; n < SHARDS; n++) {
        u32 seed = hash_wave(n + 707);
        float dx = (seed & 255) / 255.f * 22 - 11;
        float dy = 3 + ((seed >> 8) & 255) / 17.f;
        float dz = 12 + ((seed >> 16) & 255) / 14.f;
        for (int f = 0; f < FLIGHT; f++) {
            float t = f * dt;
            burst[f][n] = (Shard){dx * (t + .11f), .64f + dy * t - 17 * sq(t), dz * t,
                                  (.036f + (seed >> 24) * .00046f) * (1 - .77f * t),
                                  .24f * sinf(.31f * f + n)};
        }
    }
}

static Vertex local_point(float x, float y, float z, u32 rgba) {
    return point(q5(x), q5(y + anchor.slope * x + gate_pitch * z), q5(z), rgba, 0, 0);
}
static void shards(const Impact *h, unsigned age, int pilot) {
    if (age >= FLIGHT)
        return;
    float fade = 1 - age / (float)FLIGHT;
    for (int i = pilot & 1; i < SHARDS; i += pilot ? 2 : 1) {
        Shard p = burst[age][i];
        float x = h->side + p.x, y = p.y, z = p.z * h->speed * .012f;
        if (y < 0 || fabsf(x) > 9)
            continue;
        Vertex *q = reserve_quad(&scatter);
        q[0] = local_point(x - p.w, y, z, rgba(0x4bcaff, 96 * fade));
        q[1] = local_point(x + p.lean, y + 2.6f * p.w, z + .20f, rgba(0xfffbda, 255 * fade));
        q[2] = local_point(x + p.w, y, z, rgba(0xeaffff, 252 * fade));
        q[3] = local_point(x - p.lean, y - 1.6f * p.w, z - .10f, rgba(0x45ffff, 90 * fade));
    }
}
static void sunbeam(const Impact *h, float light) {
    float t = (race.ticks - h->tick) / (float)FLIGHT;
    float width = 1.4f + t * 2.f, x = h->side + t * .75f;
    for (int i = 0; i < 3; i++) {
        float a = x - width + i * width * .86f;
        Vertex *q = reserve_quad(&scatter);
        q[0] = local_point(a, .13f, -10 - t * 6, 0x33bbff00);
        q[1] = local_point(a - 2, 3.8f, 0, rgba(0x65dfff, 63 * light));
        q[2] = local_point(a - 1.38f, 3.2f, 0, rgba(0xffedc5, 76 * light));
        q[3] = local_point(a + 1.8f, .13f, -10 - t * 6, 0x92ecff00);
        q = reserve_quad(&scatter);
        q[0] = local_point(a - 1, .18f, -11, 0x139aff00);
        q[1] = local_point(a - .7f, .18f, .5f, rgba(0x2cd6ff, 124 * light));
        q[2] = local_point(a + .05f, .18f, .5f, rgba(0xaffaff, 173 * light));
        q[3] = local_point(a + 1, .18f, -11, 0x139aff00);
    }
}
typedef struct {
    Vertex top, mid, lip, foot;
} Column;
static Column stream(int gate, float x, float alpha) {
    float open = 0;
    for (int j = 0; j < PILOTS; j++) {
        const Impact *h = &race.hit[gate][j];
        unsigned age = race.ticks - h->tick;
        if (h->tick && age < FLIGHT) {
            float t = age / (float)FLIGHT;
            float pulse = falloff(t) * saturate(.55f + t * 5.f);
            float hole = falloff((x - h->side) / (3.5f + 2 * t)) * pulse;
            if (hole > open)
                open = hole;
        }
    }
    float lip = 4.9f * open;
    float g = phase(((int)(11 * x) + race.ticks * 2) & 127) / 63.f;
    float h = 1 + sqrtf(sq(radius[gate]) - sq(x)) - anchor.slope * x;
    float crest = lip + 1.04f + .46f * g;
    float z = .32f * g + 2.1f * open;
    int u = nearest(x * 535), v = (race.ticks & 63) * 128;
    Column p = {local_point(x, h, 1, rgba(0xbeffff, 235 * alpha)),
                local_point(x, crest + 2.65f, .32f + z * .3f, rgba(0x36ccfc, 151 * alpha)),
                local_point(x, crest, z, rgba(0x95ffff, 167 * alpha)),
                local_point(x, lip, z + .15f, rgba(0xdfffff, alpha * (234 - 170 * open)))};
    p.top.u = p.mid.u = p.lip.u = p.foot.u = u;
    p.top.v = v + nearest(h * 530);
    p.mid.v = v + nearest((crest + 2.65f) * 530);
    p.lip.v = v + nearest(crest * 530);
    p.foot.v = v + nearest(lip * 530);
    return p;
}
static void connect(Vertex a, Vertex b, Vertex c, Vertex d) {
    Vertex *q = reserve_quad(&sheet);
    q[0] = a;
    q[1] = b;
    q[2] = c;
    q[3] = d;
}
static void update_falls(void) {
    const Craft *pilot = &race.craft[0];
    in_fall = false;
    for (int k = 0; k < FALL_COUNT; k++) {
        float ahead = gap(falls[k], pilot->distance);
        if (ahead < -22 || ahead > 137)
            continue;
        in_fall = true;
        anchor = sample(falls[k]);
        gate_yaw = atan2f(anchor.s, anchor.c);
        gate_pitch = (sample(falls[k] + 3).y - sample(falls[k] - 3).y) / 6;
        sheet.used = scatter.used = 0;
        float alpha = saturate((ahead + 5) * .23f) * saturate((137 - ahead) * .035f);
        if (alpha > 0) {
            float width = radius[k] * .89f;
            Column a = stream(k, -width, alpha);
            for (int i = 1; i <= 42; i++) {
                Column b = stream(k, width * (i / 21.f - 1), alpha);
                connect(a.top, b.top, b.mid, a.mid);
                connect(a.mid, b.mid, b.lip, a.lip);
                connect(a.lip, b.lip, b.foot, a.foot);
                a = b;
            }
        }
        // A single opening casts one shaft even if several craft cross
        // it together. Keep every craft's spray and the brightest shaft.
        const Impact *source[3] = {0};
        float light[3] = {0};
        for (int j = 0; j < PILOTS; j++) {
            const Impact *h = &race.hit[k][j];
            unsigned age = race.ticks - h->tick;
            if (!h->tick || age >= FLIGHT)
                continue;
            shards(h, age, j);
            float t = age / (float)FLIGHT;
            float strength = falloff(t) * saturate(4 * t + .1f);
            int lane = h->side < -1.5f ? 0 : h->side > 1.5f ? 2 : 1;
            if (strength > light[lane]) {
                light[lane] = strength;
                source[lane] = h;
            }
        }
        for (int lane = 0; lane < 3; lane++)
            if (source[lane])
                sunbeam(source[lane], light[lane]);
        curtain = seal(&sheet);
        shafts = seal(&scatter);
        break;
    }
}
static void draw_falls(const C3D_Mtx *view) {
    if (!in_fall)
        return;
    C3D_Mtx local = *view;
    Mtx_Translate(&local, anchor.x, anchor.y, anchor.z, true);
    Mtx_RotateY(&local, gate_yaw, true);
    blend(false);
    set_material(&ice);
    draw_mesh(&local, curtain);
    set_material(NULL);
    blend(true);
    draw_mesh(&local, shafts);
}
