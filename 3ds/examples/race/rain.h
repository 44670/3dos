// SPDX-License-Identifier: GPL-3.0-only
// A thin layer of water on the chase camera. Both eyes see the same lenses,
// but each lens bends the rays from the current eye's own color buffer.
#pragma once

#define LENS_TEXTURE 0x18280000u
enum { BEADS = 22, FACETS = 12, LENS_VERTS = 1 + 2 * FACETS, LENS_INDICES = 9 * FACETS };
typedef struct {
    float x, y, vx, vy, r, life;
} Bead;
static Bead drops[BEADS];
static unsigned next_drop, drop_tick;
static _Alignas(32) Vertex lenses[BEADS][LENS_VERTS];
static _Alignas(32) u16 facets[BEADS][LENS_INDICES];
static float rim_x[FACETS], rim_y[FACETS];
static Mesh refraction, glimmer;
BATCH(highlights, BEADS * 6);

static void bake_lenses(void) {
    for (int j = 0; j < FACETS; j++) {
        float t = j * (6.28318531f / FACETS);
        rim_x[j] = cosf(t);
        rim_y[j] = sinf(t);
        for (int i = 0; i < BEADS; i++) {
            int a = i * LENS_VERTS, b = a + 1 + j, c = a + 1 + (j + 1) % FACETS;
            u16 fan[] = {a, b, c, b, b + FACETS, c, c, b + FACETS, c + FACETS};
            memcpy(&facets[i][9 * j], fan, sizeof(fan));
        }
    }
    publish(facets, sizeof(facets));
}

static void spatter(unsigned n, unsigned seed, bool spray) {
    for (unsigned i = 0; i < n; ++i) {
        unsigned a = hash_wave(seed * 101 + i), b = hash_wave(a + 1);
        float x = 13 + (a & 255) * 1.46f, y = 12 + ((a >> 8) & 255) * .85f;
        // Keep the apex visible. A bow wave hits the edges of the housing.
        if (spray || (y > 62 && y < 148 && fabsf(x - 200) < 75))
            x = x < 200 ? x * .55f : 400 - (400 - x) * .55f;
        float t = (b & 255) / 255.f;
        float r = (spray ? 1.5f : 2.f) + (spray ? 6 : 9) * sq(t);
        drops[next_drop] = (Bead){x,
                                  y,
                                  (x - 200) * .006f,
                                  ((int)(b >> 24) - 140) * .012f,
                                  r,
                                  35 + (float)((b >> 8) & 63)};
        next_drop = (next_drop + 1) % BEADS;
    }
}
static void move_drops(void) {
    const Craft *p = &race.craft[0];
    if (race.ticks == drop_tick)
        return;
    if (race.ticks != drop_tick + 1 || !race.ticks) {
        memset(drops, 0, sizeof(drops));
        next_drop = 0;
        if (p->immersion > 0)
            spatter(16, 645, true);
    }
    drop_tick = race.ticks;
    for (int i = 0; i < FALL_COUNT; i++) {
        unsigned hit = race.hit[i][0].tick;
        if (hit && race.ticks - hit == 5)
            spatter(20, hit, false);
    }
    if (diving() && fabsf(p->pose.y) < .9f && !(race.ticks & 3))
        spatter(6, race.ticks, false);
    if (p->immersion > 0 && race.ticks % 4 == 0)
        spatter(1 + (p->immersion > .58f || race.drafting), race.ticks, true);
    // Impact spray takes several ticks to reach the chase lens. The first
    // drops arrive on the windward edge, followed by finer streaks.
    unsigned age = race.ticks - p->water.hit;
    if (p->water.hit && age >= 5 && age <= 14 && p->water.spray > .2f) {
        int bank = p->water.bank_hit;
        for (int i = 0; i < (age < 10 ? 2 : 1); ++i) {
            unsigned r = hash_wave(race.ticks * 769 + i);
            float x = 200 + bank * (166 - .39f * (r & 255));
            float y = 57 + .68f * ((r >> 8) & 255);
            float vx = -bank * (1.4f + .012f * ((r >> 16) & 255));
            float size = 1.7f + 7 * sq((r >> 24) / 255.f);
            drops[next_drop] = (Bead){x, y, vx, -.016f * (220 - y), size, 32 + size};
            next_drop = (next_drop + 1) % BEADS;
        }
    }
    float speed = p->speed * (1.f / 90);
    for (int i = 0; i < BEADS; i++) {
        Bead *d = &drops[i];
        if (d->life <= 0)
            continue;
        float air = (.0005f + d->r * .000083f) * sq(speed);
        d->vx += air * (d->x - 200) - .076f * p->steer - .105f * d->vx;
        d->vy += air * (d->y - 120) + .012f * d->r - .10f * d->vy;
        d->x += d->vx;
        d->y += d->vy;
        d->life -= 1 + p->boost + (submerged() ? 4 : 0);
        if (d->x < -10 || d->x > 410 || d->y < -10 || d->y > 250)
            d->life = 0;
    }
}
static Vertex refract(float x, float y, float u, float v, u32 c) {
    // The LCD axes are rotated. Wide mode doubles the texture height and
    // the horizontal sample count, leaving normalized coordinates unchanged.
    return point(q5(x), q5(y), 0, c, nearest(16 * (240 - clamp(v, .5f, 239.5f))),
                 4096 - nearest(8 * clamp(u, .5f, 399.5f)));
}
static void bead(Vertex *ring, const Bead *d) {
    float fade = saturate(d->life / 18);
    float r = d->r * (.58f + .42f * fade);
    float sx = d->vx * .25f, sy = d->vy * .29f;
    float u = d->x + sx * r, v = d->y + (.6f + sy) * r;
    *ring = refract(d->x, d->y, u, v, rgba(0xe1faff, 246 * fade));
    for (int j = 0; j < FACETS; j++) {
        float a = rim_x[j], b = rim_y[j], stretch = sx * a + sy * b;
        float x = r * (a * (.93f + .14f * b) + stretch * sx);
        float y = r * (b + stretch * sy + .09f * a * b);
        ring[j + 1] = refract(d->x + .72f * x, d->y + .72f * y, u - .7f * x, v - .7f * y,
                              rgba(0xb4edef, 220 * fade));
        ring[j + 1 + FACETS] =
            refract(d->x + x, d->y + y, u - 2.55f * x, v - 2.55f * y, rgba(0x5c8294, 176 * fade));
    }
    // Two crescent highlights, one sharp and one softer on the lower rim.
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 3; ++j) {
            int k = (i ? 1 : 7) + j;
            Vertex *q = reserve_quad(&highlights);
            for (int n = 0; n < 4; n++) {
                int t = (n == 1 || n == 2);
                float w = j + t == 0 || j + t == 3 ? .04f : j + t == 1 ? 1 : .76f;
                float s = n < 2 ? .92f : .92f - w * (i ? .22f : .42f);
                Vertex e = ring[k + t + 1 + FACETS];
                q[n] = point(nearest(mixf(ring->x, e.x, s)), nearest(mixf(ring->y, e.y, s)), 0,
                             rgba(i ? 0x81faff : 0xffffff, (i ? 195 : 255) * fade * w), 0, 0);
            }
        }
}
// Use a strip of the scene copy as the moving waterline. Each eye already
// owns its own copy. The transparent rows meet the undistorted image.
BATCH(meniscus, 24 * 5);
static Mesh wash;
static void crossing_lens(void) {
    wash.count = 0;
    if (!diving() || fabsf(race.y) > 4.8f)
        return;
    float light = falloff(race.y / 4.8f);
    float at = 120 + race.y * 43;
    static const float v[] = {-58, -28, -7, 0, 16, 74};
    static const int bend[] = {0, 5, 17, -13, 9, 0};
    static const int opacity[] = {0, 122, 227, 238, 148, 0};
    meniscus.used = 0;
    Vertex last[6];
    for (int x = 0; x <= 24; x++) {
        float u = x * (400.f / 24);
        int t = x * 9 + race.ticks * 4;
        float dx = phase(t + 7) * .116f;
        float y = at + phase(t) * .105f + phase(t * 2 + 25) * .042f + race.roll * (u - 200);
        Vertex col[6];
        for (int j = 0; j < 6; j++) {
            float offset = phase(t + j * 17) * .077f;
            float a = light * opacity[j];
            float h = y + v[j];
            col[j] = refract(u, h, u + dx + offset, h + bend[j] + offset,
                             rgba(j == 3 ? 0xb5fcff : 0x83dfff, a));
            if (x && j) {
                Vertex *q = reserve_quad(&meniscus);
                q[0] = last[j - 1];
                q[1] = col[j - 1];
                q[2] = col[j];
                q[3] = last[j];
            }
        }
        memcpy(last, col, sizeof(last));
    }
    wash = seal(&meniscus);
}
static bool wet_lens(void) {
    return refraction.count || wash.count;
}
static void update_lenses(void) {
    crossing_lens();
    move_drops();
    unsigned n = 0;
    highlights.used = 0;
    for (int i = 0; i < BEADS; i++)
        if (drops[i].life > 0)
            bead(lenses[n++], &drops[i]);
    if (n)
        publish(lenses, sizeof(lenses[0]) * n);
    refraction = (Mesh){lenses[0], facets[0], n * LENS_INDICES};
    glimmer = seal(&highlights);
}
static void draw_lenses(int eye, unsigned height) {
    Texture scene = {LENS_TEXTURE, 256, height == 800 ? 1024 : 512, 6, GPU_RGB565};
    C3D_Mtx m;
    Mtx_OrthoTilt(&m, 0, 400, 240, 0, -1, 1, true);
    depth(false, false);
    eye_depth(0);
    flat_uv();
    set_material(&scene);
    draw_mesh(&m, wash);
    draw_mesh(&m, refraction);
    set_material(NULL);
    draw_mesh(&m, glimmer);
    draw_hud(eye);
}
