// SPDX-License-Identifier: GPL-3.0-only
// Broad lights and thin streaks, assembled once in world space for both eyes.
#pragma once

BATCH(bloom, 128);
BATCH(sparks, 96);
static Mesh halos, streaks;
static void flare(float x, float y, float z, float w, float h, u32 color) {
    Vertex *v = reserve_quad(&bloom);
    float dx = w * cosf(race.yaw), dz = -w * sinf(race.yaw);
    v[0] = point(q5(x - dx), q5(y + h), q5(z - dz), color, 2064, 4064);
    v[1] = point(q5(x + dx), q5(y + h), q5(z + dz), color, 4080, 4064);
    v[2] = point(q5(x + dx), q5(y - h), q5(z + dz), color, 4080, 32);
    v[3] = point(q5(x - dx), q5(y - h), q5(z - dz), color, 2064, 32);
}
static void lamps_along_road(float d) {
    int first = (int)(d - 3) / 16;
    for (int k = first; k < first + 6; k++) {
        Track a = sample(k * 16);
        for (int side = -1; side <= 1; side += 2) {
            float u = side * 6.1f;
            float x = a.x + u * a.c - .18f * a.s, z = a.z - u * a.s - .18f * a.c;
            float y = a.y + u * a.slope + 1.29f;
            flare(x, y, z, 2.9f, 1.67f, 0xff4c22b1);
            flare(x, y, z, 2.41f, .17f, 0xffd17aea);
        }
    }
    // A reflection on the wet approach to each boost strip.
    int pad = ((int)d + 110) / 128;
    float t = 128 * pad + 23;
    if (t - d > 94 || t - d < -3)
        return;
    Track a = sample(t);
    float x = pad_lane[pad % SECTORS];
    flare(a.x + a.c * x, a.y + a.slope * x + .22f, a.z - a.s * x, 5.3f, 1.63f, 0x0df4ffbd);
}
static void engines(void) {
    static const u32 tint[] = {0x00caff, 0xff750a, 0xc177ff, 0x13ffc2, 0xff2858};
    for (int i = 0; i < PILOTS; i++) {
        const Craft *v = &race.craft[i];
        float d = gap(v->distance, race.craft[0].distance);
        if (d < -2.7f || d > 95)
            continue;
        Pose p = v->pose;
        float c = cosf(p.yaw), s = sinf(p.yaw);
        float back = i ? 1.75f : 2.49f;
        float thrust = v->boost;
        for (int side = -1; side <= 1; side += 2) {
            float u = side * (i ? 1.1f : 1.37f);
            float x = p.x + u * c - back * s;
            float y = p.y + u * (p.bank - .235f * v->steer - .025f) - back * p.pitch + .02f;
            float z = p.z - u * s - back * c;
            flare(x, y, z, 1.54f, 1.23f, rgba(tint[i], 80 + 59 * thrust));
            flare(x, y, z, 1.75f + thrust, .125f, rgba(0xe1ffff, 104 + 85 * thrust));
        }
    }
}
static void rail_sparks(void) {
    const Impact *hit = &race.scrape;
    unsigned age = race.ticks - hit->tick;
    if (!hit->tick || age >= 18)
        return;
    Track a = sample(race.scrape_at);
    float side = copysignf(1, hit->side);
    float height = a.y + a.slope * side * 5.8f + .55f;
    float fade = 1 - age / 18.f;
    flare(a.x + a.c * side * 5.8f, height, a.z - a.s * side * 5.8f, 3, 3,
          rgba(0xff4e07, 255 * fade));
    for (int i = 0; i < 42; i++) {
        u32 s = hash_wave(i + 3419);
        float t = age * dt + (s & 255) * .00015f;
        float u = side * (5.84f - t * (1 + ((s >> 8) & 255) * .033f));
        float dz = t * hit->speed * (.45f + ((s >> 16) & 255) * .0016f);
        float x = a.x + u * a.c + dz * a.s, z = a.z - u * a.s + dz * a.c;
        float dy = 1 + (s >> 24) * .048f;
        float y = height + t * (dy - 18 * t);
        float l = .007f * hit->speed;
        Vertex *p = reserve_quad(&sparks);
        p[0] = point(q5(x), q5(y), q5(z), rgba(0xfffbcd, fade * 255), 0, 0);
        p[1] = point(q5(x), q5(y + .077f), q5(z), rgba(0xffdd52, fade * 252), 0, 0);
        p[2] = point(q5(x - l * a.s), q5(y - dy * .012f), q5(z - l * a.c), 0xff590000, 0, 0);
        p[3] = p[2];
    }
}
static void speed_lines(const Craft *v) {
    float power = saturate((v->boost - .26f) * 1.5f) * saturate((v->speed - 70) / 30);
    if (power <= 0)
        return;
    float c = cosf(race.yaw), s = sinf(race.yaw);
    for (int i = 0; i < 30; i++) {
        u32 seed = hash_wave(i * 47 + 800);
        float x = (i & 1 ? 1 : -1) * (6.7f + .014f * (seed & 255));
        float h = ((seed >> 8) & 255) * .053f - 6.6f;
        float k = (v->distance + (seed >> 16) * .00035f) / 19;
        float z = 24 - (k - floorf(k)) * 19;
        float shine = power * falloff((z - 11) / 8);
        if (shine <= 0)
            continue;
        float y = race.y + h;
        float dx = race.x + x * c + z * s, dz = race.z - x * s + z * c;
        float l = 1.6f + power * 2.93f;
        Vertex *p = reserve_quad(&sparks);
        p[0] = point(q5(dx), q5(y), q5(dz), 0x55dfff00, 0, 0);
        p[1] = point(q5(dx), q5(y + .08f), q5(dz), 0xffffff00, 0, 0);
        p[2] =
            point(q5(dx + s * l), q5(y + .043f), q5(dz + c * l), rgba(0xe8fffd, shine * 157), 0, 0);
        p[3] = point(q5(dx + s * l), q5(y), q5(dz + c * l), rgba(0x89dffc, shine * 157), 0, 0);
    }
}
// Each opening has a slanted curtain of light, a pool of scattered spray
// and narrow, brighter shafts that separate as they cross the racing line.
static void skylights(float distance) {
    for (unsigned i = 0; i < sizeof(vents) / sizeof(*vents); i++) {
        float d = gap(vents[i], distance);
        if (d < 2 || d > 128)
            continue;
        Track a = sample(vents[i]);
        float sign = i & 1 ? 1 : -1;
        float strength = saturate((d - 2) / 15) * saturate((128 - d) / 57);
        float r = .68f * sign;
        for (int j = 0; j < 5; j++) {
            Vertex *q = reserve_quad(&bloom);
            float x = j ? (j - 2.5f) * 3.1f : 0;
            float w = j ? 1.27f + .29f * j : 10;
            for (int k = 0; k < 4; k++) {
                bool right = k == 1 || k == 2;
                float u = x + (right ? w : -w);
                float side = k < 2 ? .72f * u - 8 * sign : u + 2.3f * sign;
                float along = k < 2 ? -r * u : -r * side;
                float h = k < 2 ? 22 : -1.2f;
                float brightness = j ? (k < 2 ? 100 : 0) : (k < 2 ? 182 : 3);
                q[k] = point(q5(a.x + a.c * side + a.s * along), q5(a.y + h),
                             q5(a.z + a.c * along - a.s * side),
                             rgba(j ? 0xd2faff : 0x60dfff, brightness * strength),
                             right ? 4080 : 2064, 2048);
            }
        }
        if (d < 9)
            continue;
        flare(a.x - sign * 7 * a.c, a.y + 17, a.z + sign * 7 * a.s, 15, 12,
              rgba(0x8effff, 186 * strength));
        flare(a.x, a.y + .54f, a.z, 8, 3.4f, rgba(0x7befff, 129 * strength));
    }
}
static void update_effects(void) {
    bloom.used = sparks.used = 0;
    lamps_along_road(race.craft[0].distance);
    engines();
    skylights(race.craft[0].distance);
    rail_sparks();
    speed_lines(&race.craft[0]);
    halos = seal(&bloom);
    streaks = seal(&sparks);
}
