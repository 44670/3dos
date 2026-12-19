// SPDX-License-Identifier: GPL-3.0-only
// The skirt contracts first. The pressure pulse moves down each filament
// with a phase delay, then each tip drifts back under the bell.
#pragma once

static _Alignas(32) Vertex medusa[POSES][LANTERN_VERTICES];
static void bake_lanterns(void) {
    float pulse[POSES];
    for (int i = 0; i < POSES; i++)
        pulse[i] = sinf(i * (6.28318531f / POSES));
    for (int j = 0; j < LANTERN_VERTICES; j++) {
        Vertex a = LANTERN.v[j];
        float lag = saturate(.17f - a.y / 256.f);
        int phase = nearest(33 * lag);
        int strand = nearest((a.x + a.z) * .063f);
        for (int i = 0; i < POSES; i++) {
            float pressure = pulse[(i - phase) & 63];
            float scale = 1 - .14f * pressure;
            float wave = pulse[(i - phase + strand) & 63];
            Vertex v = a;
            v.x = nearest(a.x * scale + 59 * lag * wave);
            v.z = nearest(a.z * scale + 32 * sq(lag) * (wave + 1));
            v.y = nearest(a.y * (1 + .12f * pressure) + 8 * wave);
            v.a = sat8(a.a + nearest(31 * pressure));
            medusa[i][j] = v;
        }
    }
    publish(medusa, sizeof(medusa));
}
static void lanterns(const C3D_Mtx *view) {
    float d = gap(race.craft[0].distance, 1528);
    if (d < -140 || d > 46)
        return;
    const int place[] = {1528, 1493, 1561};
    blend(true);
    for (int i = 0; i < 3; i++) {
        float lead = place[i] - 1528 - d;
        if (lead < -12 || lead > (i ? 83 : 140))
            continue;
        Track a = sample(place[i]);
        float t = 2.25f * race.clock + i * 2;
        float size = i == 0 ? 1.38f : .75f;
        float side = (i == 0 ? 0 : i == 1 ? -10 : 11) + (i ? 1.7f : 4.9f) * sinf(t * .33f);
        C3D_Mtx p = *view;
        Mtx_Translate(&p, a.x + side * a.c, a.y + (i ? 7.4f : 13.f) + 1.4f * sinf(t),
                      a.z - side * a.s, true);
        Mtx_RotateY(&p, atan2f(a.s, a.c), true);
        Mtx_RotateZ(&p, .14f + .20f * sinf(t * .51f), true);
        Mtx_Scale(&p, size, size, size);
        unsigned f = (unsigned)(t * (POSES / 6.28318531f)) & (POSES - 1);
        draw_mesh(&p, (Mesh){medusa[f], LANTERN.indices, LANTERN.count});
    }
}
