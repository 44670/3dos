// SPDX-License-Identifier: GPL-3.0-only
// Kinematics in the local frame at each fissure.
#pragma once
BATCH(icebergs, 192);
BATCH(crystal_edges, 224);
BATCH(water_burst, 64);

static float rand1(unsigned k) {
    return (hash_wave(k * 2165237 + 923) & 65535) / 65536.f;
}
typedef struct {
    float x, y, z;
} Pt;
static Pt transform(Track a, float x, float y, float z) {
    return (Pt){a.x + a.c * x + a.s * z, a.y + y, a.z + a.c * z - a.s * x};
}
static Vertex vtx(Pt a, u32 c, int u, int v) {
    return point(q5(a.x), q5(a.y), q5(a.z), c, u, v);
}
static Pt incr(Pt a, Pt b, float scale) {
    return (Pt){a.x + b.x * scale, a.y + b.y * scale, a.z + b.z * scale};
}
static void quad(Batch *batch, Pt a, Pt b, Pt c, Pt d, u32 l, u32 h) {
    Vertex *v = reserve_quad(batch);
    v[0] = vtx(a, l, 0, 32);
    v[1] = vtx(b, l, 3600, 32);
    v[2] = vtx(c, h, 3900, 4064);
    v[3] = vtx(d, h, 100, 3794);
}
static void spear(Track a, float x, float y, float z, float height, float r, float lean, float rot,
                  unsigned seed) {
    // An irregular five-sided crystal. Rotate first around its own axis.
    float s = sinf(lean), c = cosf(lean);
    Pt tip = transform(a, x, y, z);
    Pt base[5], top[5];
    static const u32 side[] = {0x21bdeaff, 0xe4ffffff, 0x167cdbff, 0x091648ff, 0x86eeffff};
    for (int j = 0; j < 5; j++) {
        float angle = j * 1.256637f + rot;
        float h = height * (.16f + .22f * rand1(j + seed)),
              q = height * (.82f + .30f * rand1(j + 11 + seed));
        float u = r * cosf(angle), v = r * sinf(angle);
        base[j] = transform(a, x + c * u + s * h, y - s * u + c * h, z + v);
        top[j] = transform(a, x + 1.26f * c * u + s * q, y - 1.26f * s * u + c * q, z + 1.26f * v);
    }
    for (int j = 0; j < 5; j++) {
        int n = (j + 1) % 5;
        u32 ice = side[(j + seed) % 5];
        quad(&icebergs, tip, tip, base[j], base[n], 0xfeffffff, ice);
        quad(&icebergs, base[j], base[n], top[n], top[j], ice, side[(j + seed + 1) % 5]);
        quad(&crystal_edges, tip, tip, base[j], incr(base[j], (Pt){.07f, 0, .04f}, 1), 0xb3ffffdd,
             0x32fcff92);
        quad(&crystal_edges, base[j], incr(base[j], (Pt){.09f, 0, .04f}, 1),
             incr(top[j], (Pt){.15f, 0, .05f}, 1), top[j], 0x87ffffd4, 0x06caffa6);
    }
    quad(&icebergs, top[0], top[1], top[2], top[3], 0x81eeffff, 0x3686a5ff);
    quad(&icebergs, top[0], top[3], top[4], top[4], 0x81eeffff, 0x3686a5ff);
}
static void jet(Track a, float x, float y, float z, float w, float h, float tilt, float shear,
                float alpha, bool particle) {
    Pt p = transform(a, x, y, z);
    Pt left = {a.c * w, 0, -a.s * w};
    Pt up = {a.c * tilt + a.s * shear, h, a.c * shear - a.s * tilt};
    Pt peak = incr(p, up, 1);
    u32 c = rgba(particle ? 0xe2feff : 0x287abb, alpha);
    u32 d = rgba(0xf2ffff, alpha);
    Vertex *q = reserve_quad(&water_burst);
    int l = particle ? 16 : 2064, r = particle ? 2032 : 4080;
    q[0] = vtx(incr(p, left, -1), c, l, 20);
    q[1] = vtx(incr(p, left, 1), c, r, 20);
    q[2] = vtx(incr(peak, left, particle ? 1 : .52f), d, r, 4080);
    q[3] = vtx(incr(peak, left, particle ? -1 : -.52f), d, l, 4080);
}
static void shatter(const struct Breach *q, float t, int k) {

    int side = q->side;
    float reach = 6.55f + .21f * (k % 4);
    Track a = sample(q->along);
    float u = saturate((t + .18f) * 2.7f);
    float y = -t * (16.5f + 4.9f * t);
    float x = side * (reach + .7f * t + 4.10f * u * u);
    float lean = side * (-.52f - .28f * t + 1.2f * sq(u));
    float spin = k + t * .34f;
    spear(a, x, y, 0, 19, 3.4f, lean, spin, 93 + k);
    for (int j = 0; j < 7; j++) {
        int s = j + 91 * k;
        float scale = .3f + .70f * rand1(s + 79);
        float time = t + .12f - rand1(s + 84) * .33f;
        float y2 = -time * (13.7f + 4.9f * time);
        float off = rand1(s + 343) * 5.8f - .52f;
        float z = (rand1(s + 63) - .5f) * 18 + 4 * sinf((j + 1) * t);
        float tr = side * (reach + off + time * (3.8f * rand1(s + 3)) + 3.6f * sq(u));
        float ang = side * (-.45f + .61f * (rand1(s + 5) - .5f) + 1.24f * time + 1.04f * sq(u));
        spear(a, tr, y2 + 7 * rand1(s + 17), z, 12 * scale, 1.84f * scale, ang, j * 1.3f + time, s);
    }

    for (int j = 0; j < 22; j++) {
        int s = k * 101 + j;
        float off = rand1(s + 11) * 1.95f;
        float h = 9 + rand1(s) * 15 - 4.905f * sq(t + 1);
        float x0 = side * (reach - rand1(s + 8) * 9);
        float z0 = rand1(s + 73) * 10 - 2;
        Pt p = transform(a, x0, h, z0);
        Pt b = incr(p, (Pt){.2f, sinf(s + 3.12f * t), cosf(s + t * 6)}, off * 1.2f);
        Pt c = incr(p, (Pt){cosf(s + 4 * t), .54f, -.13f}, off * .54f);
        Pt d = incr(p, (Pt){-.4f, -.37f, -.49f}, off);
        if (h > 0)
            quad(&icebergs, p, b, c, d, 0x1475adff, 0xdfffffff);
    }
    if (t < 0)
        return;
    float fade = saturate(2.7f - 3.6f * t);

    // Break the foam into a moving crest and ballistic droplets.
    for (int j = 0; j < 72; j++) {
        unsigned s = k * 99 + j;
        float dx = side * (reach + t * (31 * rand1(s + 219) - 21));
        float dy = 1 + t * (30 * rand1(s + 53)) - 15 * t * t;
        float dz = (rand1(s + 81) - .5f) * (11 + t * 32);
        float size = .04f + .16f * rand1(s + 29);
        Pt p = transform(a, dx, dy, dz);
        Pt b = transform(a, dx - size, dy + .11f, dz + .28f);
        Pt c = transform(a, dx + .12f * side, dy + size * 3.6f, dz + .32f);
        quad(&crystal_edges, p, b, c, c, rgba(0xb4eeff, 202 * fade), rgba(0xccffff, 73 * fade));
    }
    for (int j = 0; j < 11; j++) {
        float kx = (j - 5) / 5.f;
        float d = side * (reach - 16.7f * t * sqrtf(1 - .94f * sq(kx)));
        float h = saturate(t * 9) * fade * (1.35f + .36f * sinf(j * 2.46f + t * 23));
        jet(a, d, .14f, kx * (4 + 11 * t), 1.6f, h * 1.33f, .82f * side, kx, h * 121, false);
        jet(a, d, .21f, kx * (4 + 11 * t), 1.68f, h * 1.47f, .18f * side, 0, h * 83, true);
    }
    for (int j = 0; j < 14; j++) {
        int s = k * 23 + j;
        float speed = 7 + 19 * rand1(s + 43);
        float vx = 22 * rand1(s + 17) - 10;
        float z = 9 * (rand1(s + 54) - .5f);
        float age = t - rand1(s + 19) * .09f;
        if (age <= 0)
            continue;
        float h = speed * age - 13 * age * age;
        if (h < .1f)
            continue;
        float w = .45f + .84f * age + .46f * rand1(s + 7);
        float z2 = age * (rand1(s + 70) - .5f) * 21;
        float tilt = side * age * vx;
        jet(a, side * (reach + rand1(s) * 2 - 1), .04f, z, w, h * 1.74f, tilt, z2, fade * 183,
            false);
        jet(a, side * reach + tilt, .45f + h * .7f, z + z2, w * 1.92f, w * 3.82f, tilt * .24f, 0,
            fade * 204, true);
    }
    for (int j = 0; j < 49; j++) {
        int s = k * 61 + j;
        float size = .18f + 1.20f * sq(rand1(s + 61));
        float dx = side * (reach + t * (31 * rand1(s + 281) - 18));
        float dy = 1 + t * (32 * rand1(s + 249)) - 9.4f * t * t;
        float dz = (rand1(s + 279) - .5f) * (10 + t * 56);
        Pt p = transform(a, dx, dy, dz);
        Pt b = incr(p, (Pt){.38f, sinf(s + 3.12f * t), cosf(s + t * 6)}, size * 1.2f);
        Pt c = incr(p, (Pt){cosf(s + 4 * t), .54f, -.13f}, size);
        Pt d = incr(p, (Pt){-.4f, -.37f, -.49f}, size);
        quad(&icebergs, p, b, c, d, 0x3d9fbaff, 0xdfffffff);
        quad(&crystal_edges, p, d, c, c, rgba(0x449aff, 80 * fade), rgba(0xf8ffff, 229 * fade));
    }
}

typedef struct {
    Mesh solid, luminous, mist;
} Crystal;
static Crystal avalanche[BREAK_COUNT][ICE_STEPS];
static _Alignas(32) Vertex debris_pool[20 * 1024 * 1024 / sizeof(Vertex)];
static unsigned allocated;
static Mesh store_batch(Batch *b) {
    unsigned n = b->used * 4;
    if (allocated + n > sizeof(debris_pool) / sizeof(Vertex))
        fault("Ice cache");
    Vertex *to = debris_pool + allocated;
    memcpy(to, b->v, n * sizeof(Vertex));
    allocated += n;
    return (Mesh){to, quads, 6 * b->used};
}
// Reuse the geometry for both eyes and the mirror. Each event has its
// own start tick, so even a stopped racer sees the fall complete.
static void bake_ice(void) {
    for (int k = 0; k < BREAK_COUNT; k++) {
        for (int i = 0; i < ICE_STEPS; i++) {
            icebergs.used = crystal_edges.used = water_burst.used = 0;
            shatter(breaches + k, (i - IMPACT_FRAME) * dt, k);
            avalanche[k][i] = (Crystal){store_batch(&icebergs), store_batch(&crystal_edges),
                                        store_batch(&water_burst)};
        }
    }
    publish(debris_pool, allocated * sizeof(Vertex));
}
static Crystal visible_ice[BREAK_COUNT];
static unsigned visible_ice_count;
static _Alignas(32) u16 unopened[VAULT_INDICES], opened[DAYLIGHT_INDICES];
static Mesh vault, skylight, beams;
BATCH(shaft, 96);
static void beam(const struct Breach *q, int frame, int seed) {
    Track a = sample(q->along);
    float t = saturate(frame * .043f);
    float d = q->along - course_d;
    float brightness = t * saturate((135 - d) * .019f) * saturate((d - 7) * .092f);
    int s = q->side;
    for (int j = 0; j < 6; j++) {
        int id = seed * 19 + j;
        float along = 8 * rand1(id + 13) - 4;
        float x = s * (2.f + 7 * rand1(id + 55));
        float w = j == 0 ? 4.7f : .18f + 1.04f * rand1(id + 17);
        float k = brightness * (j == 0 ? 38 : 13 + 26 * rand1(id + 7));
        Pt foot = transform(a, x - 3.9f * s, .09f, along - 2);
        Pt top = transform(a, x, 25, along);
        Pt step = {a.c * w, 0, -a.s * w};
        Pt peak = incr(top, step, -.72f), low = incr(foot, step, -1);
        quad(&shaft, low, foot, top, peak, 0xf9a74000, rgba(0xffd394, k * 1.56f));
        quad(&shaft, foot, incr(foot, step, 1), incr(top, step, .72f), top, 0xffb46d00,
             rgba(0xffe6be, k));
    }
}
static void fracture(void) {
    paint_walls();
    unsigned dark = 0, light = 0;
    visible_ice_count = shaft.used = 0;
    if (vista()->rift.count)
        for (int i = 0; i < BREAK_COUNT; i++) {
            const struct Breach *q = breaches + i;
            unsigned frame = race.ticks - race.broken[i];
            float lead = q->along - course_d;
            if (race.broken[i]) {
                unsigned count = DAYLIGHT_INDICES / BREAK_COUNT;
                if (lead > -30 && lead < 215) {
                    memcpy(opened + light, DAYLIGHT.indices + i * count, 2 * count);
                    light += count;
                }
                if (lead > 7 && lead < 135)
                    beam(q, frame, i);
            } else {
                unsigned count = VAULT_INDICES / BREAK_COUNT;
                if (lead > -30 && lead < 215) {
                    memcpy(unopened + dark, VAULT.indices + i * count, 2 * count);
                    dark += count;
                }
            }
            if (race.broken[i] && frame < ICE_STEPS && lead >= -14)
                visible_ice[visible_ice_count++] = avalanche[i][frame];
        }
    vault = (Mesh){VAULT.v, unopened, dark};
    skylight = (Mesh){DAYLIGHT.v, opened, light};
    if (dark)
        publish(unopened, 2 * dark);
    if (light)
        publish(opened, 2 * light);
    beams = seal(&shaft);
}
