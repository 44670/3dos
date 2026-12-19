// SPDX-License-Identifier: GPL-3.0-only
#pragma once
static _Alignas(32) Vertex cetacean[POSES][GLASSBACK_VERTICES];

static _Alignas(32) Vertex diodes[PHOTOPHORES_VERTICES];

static void bake_glassback(void) {
    for (int i = 0; i < GLASSBACK_VERTICES; i++) {
        Vertex q = GLASSBACK.v[i];
        float x = q.x / 32.f, y = q.y / 32.f, z = q.z / 32.f;
        float tail = saturate((9 - x) / 64);
        float flipper = saturate((fabsf(z) - 9) / 16) * saturate((x + 35) / 11);
        int lag = nearest(tail * 317);
        for (int j = 0; j < POSES; j++) {
            int t = 16 * j - lag;
            float kick = arc(t) * sq(tail);
            Vertex v = q;
            v.y = q5(y + 11 * kick + 2.8f * flipper * arc(t - 124));
            v.x = q5(x + 1.22f * sq(kick));
            v.z = q5(z + 2 * sq(tail) * arc(t + 256));
            if (q.g > 170 && q.r < 128) {
                float sparkle = arc(16 * j + 6 * q.x);
                v.r = sat8(q.r + nearest(112 * sq(sparkle)));
                v.g = sat8(q.g + nearest(69 * sq(sparkle)));
            }
            cetacean[j][i] = v;
        }
    }
    publish(cetacean, sizeof(cetacean));
}
// Fade in the light ahead of the silhouette. A traveling pulse moves
// down the flank, delayed by the same amount as the tail stroke.
static void starlight(void) {
    if (course_d < 3020 || course_d > 3448)
        return;
    for (int i = 0; i < PHOTOPHORES_VERTICES; i += 4) {
        const Vertex *q = PHOTOPHORES.v + i;
        int x = (q[0].x + q[1].x) / 2;
        float tail = saturate((9 - x / 32.f) / 64);
        int lag = nearest(tail * 317);
        int t = 16 * (race.ticks / 3) - lag;
        int wave = nearest(32 * 11 * arc(t) * sq(tail));
        float pulse = arc(race.ticks * 12 + x / 2);
        float light = saturate((course_d - 3070) * .0105f);
        u8 value = sat8(nearest(light * (126 + 164 * sq(.5f + .5f * pulse))));
        for (int j = 0; j < 4; j++) {
            Vertex v = q[j];
            v.y += wave;
            v.a = value;
            diodes[i + j] = v;
        }
    }
    publish(diodes, sizeof(diodes));
}
static void cross_reef(const C3D_Mtx *view, bool light) {
    float d = course_d - 3250;
    if (d < -230 || d > 198)
        return;
    Track a = sample(3310 + .53f * d);
    float side = .34f * d;
    float y = a.y + 19 + 1.26f * arc(race.ticks * 5);
    C3D_Mtx p = *view;
    Mtx_Translate(&p, a.x + a.c * side, y, a.z - a.s * side, true);
    Mtx_RotateY(&p, atan2f(a.s, a.c) - .28f, true);
    Mtx_RotateZ(&p, .075f * arc(race.ticks * 5 - 250), true);
    Mtx_RotateX(&p, .18f * arc(race.ticks * 3), true);
    if (light) {
        draw_mesh(&p, (Mesh){diodes, PHOTOPHORES.indices, PHOTOPHORES.count});
        return;
    }
    unsigned phase = (race.ticks / 3) & 63;
    draw_mesh(&p, (Mesh){cetacean[phase], GLASSBACK.indices, GLASSBACK.count});
}

// A Fresnel rim and two highlights keep a bubble readable at a few pixels.
static const Texture bubble_map = {0x180f8000, 64, 64, 6, GPU_RGBA4};
static void bake_bubbles(void) {
    static _Alignas(32) u16 b[64 * 64];
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            float u = (x - 31.5f) / 30, v = (y - 31.5f) / 30, r = u * u + v * v;
            float reflection = falloff((r - .84f) * 4) * (.6f + .31f * v);
            float spot = falloff((sq(u + .42f) + sq(v + .5f)) * 9);
            float edge = saturate((1 - r) * 9) * (reflection + .14f + 1.4f * spot);
            int a = nearest(15 * saturate(edge));
            b[tile_offset(x, y, 64)] = (spot > .35f ? 0xfff0 : r > .59f ? 0x9ff0 : 0x1970) | a;
        }
    memcpy((void *)bubble_map.address, b, sizeof(b));
    drain();
}
BATCH(air, 224);
BATCH(rays, 64);
static Mesh bubbles, columns;
static void bubble(Pt p, Pt right, float r, int alpha) {
    Vertex *v = reserve_quad(&air);
    for (int i = 0; i < 4; i++) {
        bool east = i == 1 || i == 2;
        Pt q = incr(p, right, east ? r : -r);
        q.y += i < 2 ? r : -r;
        v[i] = vtx(q, 0xc6ffff00 | sat8(alpha), east ? 4096 : 0, i < 2 ? 4096 : 0);
    }
}

static void shaft_edge(Pt a, Pt b, Pt right, float w, u32 color) {
    Pt peak = incr(b, (Pt){b.x - a.x, b.y - a.y, b.z - a.z}, .59f);
    Vertex *v = reserve_quad(&rays);
    v[0] = fly_vertex(incr(a, right, 1.73f * w), color & ~255u);
    v[1] = fly_vertex(a, color & ~255u);
    v[2] = fly_vertex(b, color);
    v[3] = fly_vertex(incr(b, right, w), color & ~255u);
    Vertex *q = reserve_quad(&rays);
    q[0] = v[3];
    q[1] = v[2];
    q[2] = fly_vertex(peak, color & ~255u);
    q[3] = fly_vertex(incr(peak, right, .51f * w), color & ~255u);
}
static void update_depths(void) {
    bubbles.count = columns.count = 0;
    if (!diving())
        return;
    air.used = rays.used = 0;
    Pt right = {cosf(race.yaw), 0, -sinf(race.yaw)};
    float rush = falloff(race.y / 7);
    if (submerged()) {
        // Spawn in track space so suspended bubbles have real parallax.
        int first = (int)course_d / 4;
        for (int i = first; i < first + 18; i++) {
            Track a = path[i];
            for (int j = 0; j < 5; j++) {
                unsigned k = (i * 31 + j) * 993;
                float phase = arc(k + race.ticks * 3);
                float x = rand1(k) * 32 - 16 + .6f * phase;
                float h = ((hash_wave(k) + (race.ticks << 1)) & 1023) / 49.f - 5;
                Pt p = transform(a, x, h, 3 * rand1(k + 7));
                float size = .053f + .138f * sq(rand1(k + 2));
                if (x > -5 && x < 5)
                    size *= .5f;
                if (p.y < 0)
                    bubble(p, right, size, 183 + 65 * phase);
            }
        }
        // A soft column of light crosses the track at the gaps in the reef.
        for (int i = (int)course_d / 42 + 1; i <= (int)course_d / 42 + 3; i++) {
            int d = i * 42;
            float power = falloff((d - course_d - 61) / 53) * saturate(-race.y / 20);
            if (!power)
                continue;
            Track a = sample(d);
            int side = i & 1 ? 1 : -1;
            float x = side * (11 + 5 * arc(i * 193 + race.ticks));
            for (int j = 0; j < 4; j++) {
                float w = j ? 1 + rand1(i + j) * 2 : 13;
                float u = x + (j ? rand1(i + j * 112) * 19 - 9 : 0);
                Pt foot = transform(a, u, -13, 0);
                Pt peak = transform(a, u - 12 * side, 30, 6);
                u32 c = rgba(0x73f7ff, power * (j ? 52 : 82));
                shaft_edge(foot, peak, right, -w, c);
                shaft_edge(foot, peak, right, w, c);
            }
        }
    }
    // Turbulence follows the nozzles, including the craft's roll and bank.
    if (submerged() || rush > 0)
        for (int i = 0; i < PILOTS; i++) {
            const Craft *v = race.craft + i;
            float lead = gap(v->distance, race.craft[0].distance);
            if (lead < -2 || lead > 60 || v->speed < 9)
                continue;
            for (int j = 0; j < 2; j++) {
                unsigned count = i ? 4 : 13;
                for (unsigned k = 0; k < count; k++) {
                    unsigned seed = i * 521 + j * 107 + k * 17;
                    unsigned age = (race.ticks + hash_wave(seed)) & 15;
                    unsigned lag = age * (i ? 7 : 3) / 15;
                    if (lag > race.ticks - oldest)
                        continue;
                    Nozzle a = history[i][j][(race.ticks - lag) % TRAIL];
                    float s = (age + 1) / 16.f;
                    float dx = (j ? 1 : -1) * s * (.31f + 1.34f * rand1(seed));
                    Pt p = {a.x + a.ux * dx, a.y + .26f + s * s * (.18f + 1.6f * rand1(seed + 8)),
                            a.z + a.uz * dx};
                    bubble(p, right, (.05f + .12f * rand1(seed + 24)) * (.48f + 1.28f * s),
                           215 * (1 - s * s));
                }
            }
        }
    if (rush > 0) {
        for (unsigned j = 0; j < 68; j++) {
            float t = ((j * 73 + race.ticks * 11) & 255) / 256.f;
            float z = 2 + 7 * t;
            float l = (rand1(j + 18) - .5f) * z * 2.4f;
            float h = (rand1(j + 27) - .5f) * z * 1.65f + 1.43f - 1.68f * t;
            Pt p = {race.x + right.x * l - right.z * z, race.y + h,
                    race.z + right.z * l + right.x * z};
            bubble(p, right, (.041f + .23f * sq(rand1(j + 49))) * (.5f + t), nearest(255 * rush));
        }
    }
    columns = seal(&rays);
    bubbles = seal(&air);
}
