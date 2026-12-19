// SPDX-License-Identifier: GPL-3.0-only
// A rolling sheet above the road. Only the visible window is submitted.
// Each animated vertex carries its own distortion of the shared reflection.
#pragma once

enum {
    ACROSS = 13,
    STRIPS = (FLOOD_OUT - FLOOD_IN) / 2,
    FLOOD_STEPS = 64,
    STRIP_INDICES = 6 * (ACROSS - 1)
};
static _Alignas(32) Vertex flood[FLOOD_STEPS][STRIPS + 1][ACROSS];
static _Alignas(32) u16 flood_grid[STRIPS * STRIP_INDICES];

static void bake_flood(void) {
    for (int i = 0; i <= STRIPS; i++) {
        float d = FLOOD_IN + i * 2;
        Track a = sample(d);
        float line = channel(d);
        for (int j = 0; j < ACROSS; ++j) {
            if (i < STRIPS && j + 1 < ACROSS) {
                int t = i * ACROSS + j;
                u16 quad[] = {t, t + 1, t + ACROSS, t + ACROSS, t + 1, t + ACROSS + 1};
                memcpy(&flood_grid[i * STRIP_INDICES + 6 * j], quad, sizeof(quad));
            }
            float x = (j - 6) * .987f, depth = immersion(d, x);
            float shelf = falloff((x - line) * .56f);
            float sun = shaft_light(d, x);
            int px = q5(a.x + x * a.c), pz = q5(a.z - x * a.s);
            int base = q5(a.y + x * a.slope + .077f + .221f * depth);
            float edge = falloff((fabsf(x) - 6.f) * 1.18f);
            for (int f = 0; f < FLOOD_STEPS; f++) {
                int b = phase(24 * i + 7 * j + 2 * f);
                int c = phase(7 * i - 17 * j - 4 * f);
                int ripple = phase(53 * i - 43 * j + 6 * f);
                int h = (b + c + ripple / 2) >> 6;
                int glint = (b + c + ripple - 88) * 2;
                if (glint < 0)
                    glint = 0;
                int light = h * 5 + glint + 64 * sun + edge * (51 + (ripple >> 1));
                flood[f][i][j] = (Vertex){px,
                                          base + h,
                                          pz,
                                          32,
                                          sat8(4 + light + 17 * shelf),
                                          sat8(37 + light + 82 * shelf),
                                          sat8(73 + light + 77 * shelf),
                                          125 - 36 * shelf,
                                          6 * c - 4 * b,
                                          7 * b + 9 * ripple};
            }
        }
    }
    publish(flood_grid, sizeof(flood_grid));
    publish(flood, sizeof(flood));
}
static Mesh flood_window(int range) {
    float d = gap(race.craft[0].distance, FLOOD_IN);
    int first = (int)clamp((d - 12) * .5f, 0, STRIPS);
    int end = (int)clamp((d + range) * .5f, 0, STRIPS);
    int f = (race.ticks >> 1) & (FLOOD_STEPS - 1);
    return (Mesh){flood[f][0], flood_grid + first * STRIP_INDICES, (end - first) * STRIP_INDICES};
}

// Breaking crests carry wisps above the solid sheet. Keep the translucent
// pass depth-tested so a burst behind a racer cannot obscure the cockpit.
BATCH(plumes, 256);
static Mesh spray;
static void wisp(float x, float y, float z, float w, float h, float lean, u32 color) {
    float c = cosf(race.yaw), s = sinf(race.yaw);
    Vertex *q = reserve_quad(&plumes);
    for (int k = 0; k < 4; k++) {
        float offset = (k == 1 || k == 2 ? w : -w) + (k < 2 ? lean : -lean);
        q[k] = point(q5(x + offset * c), q5(k < 2 ? y + h : y - h), q5(z - offset * s), color,
                     k == 1 || k == 2 ? 2032 : 16, k < 2 ? 4080 : 16);
    }
}
static void bow_wave(int i, int side, float amount) {
    const Craft *v = &race.craft[i];
    Pose p = v->pose;
    float ux = cosf(p.yaw), uz = -sinf(p.yaw);
    float push = amount * (.9f - .22f * side * v->steer);
    int t = race.ticks + 13 * i + side * 16;
    Vertex last[3];
    for (int j = 0; j <= 6; j++) {
        float k = j / 6.f;
        float z = 1.42f - (i ? 13 : 6) * k;
        float a = (i ? .60f : .74f) + 1.75f * k;
        float x = p.x - uz * z, y = p.road + z * p.pitch + .33f, w = p.z + ux * z;
        float lift = (1 + .0048f * phase(31 * j - t * 4)) * k * (1 - .81f * k);
        float h = 4.4f * push * lift;
        float reach = side * (a + h * .93f);
        float alpha = 255 * saturate(5 * k) * (1 - sq(k)) * saturate(push * 2);
        int u = 2064 + j * 336;
        Vertex pnt[3] = {point(q5(x + reach * ux), q5(y + h * 1.6f), q5(w + reach * uz),
                               rgba(0xe7ffff, alpha), u, 4060),
                         point(q5(x + side * a * ux), q5(y + h * .08f), q5(w + side * a * uz),
                               rgba(0xceffff, alpha), u, 48),
                         point(q5(x + reach * ux), q5(y + .05f), q5(w + reach * uz),
                               rgba(0x64faff, alpha), u, 4032)};
        if (j)
            for (int layer = 0; layer < 2; layer++) {
                Vertex *q = reserve_quad(&plumes);
                q[0] = last[layer];
                q[1] = pnt[layer];
                q[2] = pnt[layer + 1];
                q[3] = last[layer + 1];
            }
        memcpy(last, pnt, sizeof(last));
    }
    // Particles rise away from the chine, lose speed and settle into mist.
    for (int k = 0; k < (i ? 5 : 10); k++) {
        float f = ((t + k * 7) & 31) / 32.f;
        float z = -.43f - f * (i ? 14 : 5.6f);
        float spread = side * (1.21f + (1.9f + .63f * push) * f + phase(k * 47) * .004f);
        float h = (i ? 2.5f : 3.92f) * push * f * (1.43f - f);
        float r = .27f + (i ? 1.89f : 1.33f) * f;
        wisp(p.x - uz * z + ux * spread, p.road + .46f + h + z * p.pitch,
             p.z + ux * z + uz * spread, r, r * .79f, side * r * .58f,
             rgba(k & 1 ? 0xe6ffff : 0x73dbff, (1 - f) * push * 205));
    }
}
static void plunge(void) {
    for (int k = 0; k < PILOTS; k++) {
        const Craft *v = &race.craft[k];
        float lead = gap(v->distance, race.craft[0].distance);
        if (lead < -1 || lead > 62)
            continue;
        Pose p = v->pose;
        float plume = falloff(p.y * .22f) * saturate(v->speed / 60);
        if (plume == 0)
            continue;
        float c = cosf(p.yaw), s = sinf(p.yaw);
        for (int side = -1; side <= 1; side += 2) {
            for (int j = 0; j < 6; j++) {
                float t = ((race.ticks + j * 3 + k) & 15) * .0625f;
                float x = side * (1.43f + 3.65f * t), z = 1.35f - 5.4f * t;
                float h = plume * (.68f + t * 3);
                wisp(p.x + c * x + s * z, p.y + 1 + 3 * h * t, p.z - s * x + c * z, .97f + h * .59f,
                     h * 1.28f, side * h * .47f, rgba(0xcfedff, 189 * plume * (1 - t)));
            }
        }
    }
}
static void update_spray(void) {
    plumes.used = 0;
    if (diving())
        plunge();
    const Craft *p = &race.craft[0];
    for (int i = PILOTS - 1; i >= 0; i--) {
        const Craft *v = &race.craft[i];
        float lead = gap(v->distance, p->distance);
        if (v->immersion <= 0 || lead < -2.7f || lead > 78)
            continue;
        float power = saturate(v->immersion * 10) * saturate(v->speed / 75);
        for (int j = -1; j <= 1; j += 2)
            bow_wave(i, j, power * (.51f + .5f * v->immersion + v->boost * .17f));
    }
    for (unsigned i = 0; i < FALL_COUNT; ++i) {
        float d = gap(falls[i], p->distance);
        if (d < -10 || d > 64)
            continue;
        Track a = sample(falls[i]);
        for (int j = 0; j < 10; j++) {
            float f = ((race.ticks + j * 17) & 63) / 64.f;
            float x = (j - 4.5f) * 1.39f + .018f * phase(77 * j + race.ticks);
            float z = 2.7f * f;
            wisp(a.x + x * a.c + z * a.s, a.y + x * a.slope + .42f + f * 1.35f,
                 a.z - x * a.s + z * a.c, 2.3f + f, 1.27f + f, f * .64f,
                 rgba(0xacefff, 122 * (1 - f)));
        }
    }
    for (unsigned i = 0; i < sizeof(vents) / sizeof(*vents); ++i) {
        float d = gap(vents[i], p->distance);
        if (d < 0 || d > 75)
            continue;
        Track a = sample(vents[i]);
        for (int j = 0; j < 9; j++) {
            float f = ((race.ticks + 37 * j) & 127) / 128.f;
            float x = (j - 4) * 2.4f + 1.75f * f;
            float z = x * (i & 1 ? -.68f : .68f);
            if (d + z < 3)
                continue;
            float h = .75f + f * 1.64f;
            wisp(a.x + x * a.c + z * a.s, a.y + h, a.z - x * a.s + z * a.c, 2.11f + f, h, f,
                 rgba(0x9cdfff, 144 * falloff(2 * f - 1) * saturate((d + z - 3) / 9)));
        }
    }
    spray = seal(&plumes);
}
