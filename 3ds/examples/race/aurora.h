// SPDX-License-Identifier: GPL-3.0-only
// The reflected view sees the same sky as both eyes.
#pragma once
enum { SEAMS = 128 };
static _Alignas(32) Vertex night[SKY_VERTICES];
static Mesh firmament, curtains;
static float storm;
static u32 horizon_light;
BATCH(polar, 2 * SEAMS);
static float sinus[1024];
static inline float arc(unsigned k) {
    return sinus[k & 1023];
}
static void bake_sky(void) {
    for (int i = 0; i < 1024; i++)
        sinus[i] = sinf(i * (6.28318531f / 1024));
}
static void northern_lights(void) {
    storm = saturate((course_d - 1823) / 167) * saturate((2835 - course_d) / 341);
    storm = storm * storm * (3 - 2 * storm);
    firmament = SKY;
    curtains.count = 0;
    horizon_light = 0xf3dd86;
    if (storm <= 0)
        return;
    horizon_light = nearest(134 - 107 * storm) | (nearest(221 - 183 * storm) << 8) |
                    (nearest(243 - 125 * storm) << 16);
    for (int i = 0; i < SKY_VERTICES; i++) {
        Vertex v = SKY.v[i];
        float dim = storm * (v.y > 0 ? .65f : 1);
        v.r = nearest(255 - 165 * dim);
        v.g = nearest(255 - 210 * dim);
        v.b = nearest(255 - 137 * dim);
        night[i] = v;
    }
    publish(night, sizeof(night));
    firmament.v = night;
    polar.used = 0;
    int t = race.ticks;
    for (int k = 0; k < 2; k++) {
        Vertex last[2];
        for (int j = 0; j <= SEAMS; j++) {
            int a = j * (1024 / SEAMS), f = t + (k ? 470 : 0);
            float fold = arc(5 * a + f) + .58f * arc(9 * a - 2 * f + 139);
            float radius = (k ? 301 : 372) + 31 * fold;
            float x = arc(a) * radius, z = arc(a + 256) * radius;
            float floor = (k ? .02f : .112f) + (k ? .038f : .079f) * fold + .047f * arc(a * 3 - f);
            int u = 4096 * 3 * j / SEAMS + ((k ? -t * 6 : t * 8) & 4095);
            float alpha = storm * (k ? 126 : 235) * (.82f + .18f * arc(3 * a + f));
            u32 color = rgba(k ? 0xab9bff : 0xfaffff, alpha);
            Vertex bottom = {q5(x),       q5(radius * (floor - .117f)),
                             q5(z),       32,
                             color >> 24, color >> 16,
                             color >> 8,  color,
                             u,           0};
            Vertex top = bottom;
            top.y = q5(radius * (floor + (k ? .327f : .57f)));
            top.v = 4096;
            if (j) {
                Vertex *v = reserve_quad(&polar);
                v[0] = last[0];
                v[1] = bottom;
                v[2] = top;
                v[3] = last[1];
            }
            last[0] = bottom;
            last[1] = top;
        }
    }
    curtains = seal(&polar);
}
static void draw_curtain(const C3D_Mtx *sky) {
    if (!curtains.count)
        return;
    set_material(&polar_texture);
    blend(true);
    draw_mesh(sky, curtains);
    set_material(NULL);
}
