// SPDX-License-Identifier: GPL-3.0-only
// A long breaking wave on each side of the road. Build the unforced
// surface while the other core prepares the cavern, then add the wakes.
#pragma once
enum {
    REEF_IN = 3904,
    REEF_OUT = 4416,
    GROUND_ROWS = (REEF_OUT - REEF_IN) / 2 + 1,
    GROUND_COLS = 25,
    RANK_VERTS = GROUND_COLS * 2,
    SURF_FRAMES = 256,
    SURF_VIEW = 76,
    BANK_INDICES = 12 * (GROUND_COLS - 1)
};
typedef Vertex Crest[RANK_VERTS];
// Every vertex is initialized before submission. Skip a redundant boot clear.
static _Alignas(32) Crest swell[SURF_FRAMES][GROUND_ROWS] __attribute__((section(".noinit")));
static _Alignas(32) u16 sweep_indices[SURF_VIEW * BANK_INDICES];

// Cross section at full height. The lip projects back into the hollow
// and the backslope returns below sea level.
static const struct BreakPoint {
    float run, lift, reach;
    u32 color;
} face[GROUND_COLS] = {
    {4.9, -.04, 0, 0x0c486c2c},     {5.97, .024, 0, 0x5ed6ee49},    {6.51, .031, 0, 0x97faee2c},
    {7.23, .064, 0, 0x1a91b94f},    {8.55, .113, 0, 0x04458675},    {9.44, .177, .05, 0x002e6972},
    {10.55, .266, .05, 0x0033655d}, {11.12, .355, .11, 0x014e7754}, {11.55, .449, .17, 0x05669057},
    {11.60, .546, .26, 0x007c8a5b}, {11.33, .639, .41, 0x00869a64}, {10.80, .734, .63, 0x0aaf9865},
    {10.26, .805, .87, 0x32cfac49}, {9.91, .834, .99, 0x76f1ce27},  {9.29, .817, 1.06, 0xe5ffff11},
    {8.98, .802, 1.08, 0x99ddfb33}, {9.34, .895, 1.03, 0xd2fff522}, {10.39, .957, .92, 0x47dedd32},
    {11.64, 1.0, .77, 0x9bffed22},  {12.80, .954, .41, 0x47bcda29}, {14.55, .844, .18, 0x1698be38},
    {17.91, .655, .02, 0x136fae77}, {22.67, .448, 0, 0x0f649694},   {30.74, .151, 0, 0x0e68a587},
    {48, -.31, 0, 0x04619c73}};
static void bake_swell(uintptr_t begin_row, uintptr_t limit) {
    for (unsigned i = begin_row; i < limit; i++) {
        float d = REEF_IN + i * 2;
        Track a = sample(d);
        float fade = saturate(i * (1.f / 34)) * saturate((GROUND_ROWS - 1 - i) * (1.f / 37));
        fade = fade * fade * (3 - 2 * fade);
        for (int j = 0; j < 2; j++) {
            int side = j ? 1 : -1;
            float wall0 =
                falloff((d - (j ? 4070 : 3990)) / 78) + falloff((d - (j ? 4256 : 4183)) / 117);
            for (int f = 0; f < SURF_FRAMES; f++) {
                int k = f * 4 + side * 31 * i + (j ? 51 : 546);
                float surge = arc(k + 53) + .46f * arc(2 * k + i * 11);
                float s = arc(f * 4 - i * 9 + side * 113);
                float pulse = fade * (.14f + .56f * wall0 + .24f * (s + 1) + .061f * surge);
                float crest = 1.7f * fade + 16.85f * pulse;
                float curl = (s * .72f + 8.73f) * pulse;
                float skew = 4.9f * arc(i * 12 + side * 440) * fade + 1.3f * surge;
                for (int q = 0; q < GROUND_COLS; q++) {
                    const struct BreakPoint *b = face + q;
                    int seed = k + q * 13;
                    float noise = arc(seed * 3 + 31 * i) + .48f * arc(seed * 5 - i * 43);
                    float u = b->lift;
                    float x = b->run + b->reach * (skew - curl) + (.26f * noise + 1.7f * surge) * u;
                    float h = -1 + fade * (.92f + .26f * surge) +
                              u * (crest + fade * (q >= 14 ? .5f : .28f) * noise);
                    int gain = (int)((noise * 12 + 9 * surge) * fade);
                    u32 rgb = b->color;
                    swell[f][i][j * GROUND_COLS + q] =
                        (Vertex){q5(a.x + side * x * a.c),
                                 q5(h),
                                 q5(a.z - side * x * a.s),
                                 32,
                                 sat8((rgb >> 24) + gain),
                                 sat8(((rgb >> 16) & 255) + gain),
                                 sat8(((rgb >> 8) & 255) + gain),
                                 rgb,
                                 i * 204 - 26000 + (int)(117 * surge + 62 * noise),
                                 q * 170 + (int)(arc(f * 4 + i * 7) * 90 + 55 * noise)};
                }
            }
        }
    }
}
static void bake_breaker(bool baking) {
    for (int i = 0; i < SURF_VIEW; i++)
        for (int j = 0; j < 2; j++) {
            for (int k = 0; k < GROUND_COLS - 1; k++) {
                int a = i * RANK_VERTS + j * GROUND_COLS + k;
                u16 order[] = {a, a + 1, a + RANK_VERTS, a + RANK_VERTS, a + 1, a + 1 + RANK_VERTS};
                memcpy(sweep_indices + i * BANK_INDICES + (j * (GROUND_COLS - 1) + k) * 6, order,
                       sizeof(order));
            }
        }
    publish(sweep_indices, sizeof(sweep_indices));
    if (!baking || !d3_mp_join_excore(1))
        bake_swell(0, GROUND_ROWS);
    publish(swell, sizeof(swell));
}
enum { NEAR_SURF = 32, MIST_QUADS = 118, SPARKS = 320 };
typedef struct {
    float offset, speed;
    int light, heat;
} Pressure;
typedef struct {
    Pt p, v;
    float w;
    unsigned life;
} Ballistic;
typedef struct {
    // Q8 irradiance and suspended air, advected at different speeds.
    u8 atlas[256 * 256];
    Ballistic drops[SPARKS];
    unsigned next;
    Pressure push[GROUND_ROWS][2];
    unsigned tick;
} ShoalWater;
_Static_assert(sizeof(ShoalWater) <= D3_3DS_AXI_WRAM_SIZE, "Current storage");
static _Alignas(4096) ShoalWater reserve;
static ShoalWater *fluid;
static struct Coast {
    _Alignas(32) Crest near[NEAR_SURF + 1];
    _Alignas(32) Vertex froth[MIST_QUADS * 4], dust[SPARKS * 4];
    unsigned fog, stars, tick;
    int first, length;
} shore[2], *pending;
static bool rolling;
static Mesh breakers, distant_surf, drift, salt;

// Sample the same flow map at the current position and an offset upstream.
// Wrap at 256 texels so the wave can advance for any number of laps.
static unsigned bilerp(const u8 *field, unsigned x, unsigned y) {
    unsigned a = x & 255, b = y & 255, i = (x >> 8) & 255, j = y & 0xff00;
    unsigned i1 = (i + 1) & 255, j1 = (j + 256) & 0xff00;
    unsigned p = field[j + i], q = field[j + i1], r = field[j1 + i], s = field[j1 + i1];
    unsigned top = p * (256 - a) + q * a;
    unsigned bot = r * (256 - a) + s * a;
    return (top * (256 - b) + bot * b) >> 16;
}
static void tide_pool(void) {
    fluid = d3_3ds_map_axi_wram();
    if (!fluid)
        fluid = &reserve;
    for (int i = 0; i < 256; i++)
        for (int j = 0; j < 256; j++) {
            int bend = phase(2 * j + i) + phase(3 * i - 4 * j) / 2;
            int p =
                phase(3 * i + (bend >> 4)) + phase(4 * j - i + (bend >> 3)) + phase(7 * i + j) / 3;
            int ray = phase(p + 3 * j + 7 * i);
            unsigned fleck = sat8(72 + ray + phase(i - 3 * j) + (p >> 1));
            fluid->atlas[i * 256 + j] = fleck;
        }
    fluid->tick = 0;
}
// Fine spray leaves the moving lip with a little of its velocity. The gust
// field bends the spray as it falls, independently of the observer.
static void spindrift(const Race *r, struct Coast *out, bool reset) {
    unsigned t = r->ticks + 1;
    float d = r->craft[0].distance - r->lap * COURSE;
    float ca = cosf(r->yaw), sa = sinf(r->yaw);
    unsigned fog = 0, stars = 0;
    if (reset) {
        memset(fluid->drops, 0, sizeof(fluid->drops));
        fluid->next = 0;
    }
    for (int i = 0; i < out->length; i++) {
        int row = out->first + i;
        float range = REEF_IN + 2 * row - d;
        if (range < 3)
            continue;
        for (int j = 0; j < 2; j++) {
            Vertex v = out->near[i][j * GROUND_COLS + 15];
            if (v.y < 66)
                continue;
            float gain = saturate((range - 4) / 10) * saturate((v.y - 66) / 98.f) *
                         saturate((48 - range) / 9);
            unsigned seed = hash_wave(row * 9734 + j * 103);
            float gust = arc(t * 14 + seed);
            Pt p = {v.x / 32.f, v.y / 32.f, v.z / 32.f};
            if (gain > 0) {
                Vertex *q = out->froth + fog++ * 4;
                int side = j ? 1 : -1;
                float size = 2.51f + 1.26f * gust;
                for (int a = 0; a < 4; a++) {
                    bool b = a == 1 || a == 2;
                    float x = b ? size : -size;
                    float y = a < 2 ? size * .74f : -size * .94f;
                    x += side * y * .85f;
                    Pt z = {p.x + x * ca - sa * .74f, p.y + y, p.z - x * sa - ca * .74f};
                    q[a] = vtx(z, rgba(0xe1ffff, (145 + 48 * gust) * gain), b ? 2032 : 16,
                               a < 2 ? 4080 : 16);
                }
            }
            if (range < 15 || range > 49)
                continue;
            if (((t + seed) & 3) > 1)
                continue;
            float dir = j ? -1 : 1;
            const Track *a = &path[(REEF_IN + 2 * row) >> 2];
            unsigned h = seed + t * 28423;
            float drift = dir * (.076f + .29f * rand1(h));
            float lift = .112f * rand1(h + 6) - .093f;
            Pt step = {drift * a->c, lift, -drift * a->s};
            Ballistic *b = fluid->drops + (fluid->next++ % SPARKS);
            p.x += a->s * gust;
            p.z += a->c * gust;
            *b = (Ballistic){p, step, .026f + .112f * rand1(h + 299), 37};
        }
    }
    for (int k = 0; k < SPARKS; k++) {
        Ballistic *b = fluid->drops + k;
        if (!b->life)
            continue;
        Pt p = b->p;
        unsigned x = (int)((p.x + p.y) * 4763) + t * 357;
        unsigned z = (int)((p.z - p.y) * 4371) - t * 189;
        float wind = ((int)bilerp(fluid->atlas, x, z) - 72) * .000066f;
        b->v.x += wind;
        b->v.y -= .0036f;
        b->v.z -= wind * .84f;
        b->p = incr(p, b->v, 1);
        --b->life;
        float depth = (p.x - r->x) * sa + (p.z - r->z) * ca;
        if (depth < 3 || p.y < .34f) {
            b->life = 0;
            continue;
        }
        float fade = saturate((depth - 3) / 6) * saturate(b->life * .20f);
        if (p.y > r->y + depth * .72f)
            continue;
        Vertex *v = out->dust + 4 * stars++;
        float w = b->w * 1.67f;
        u32 c = rgba(0xe1ffff, fade * 215);
        for (int j = 0; j < 4; j++) {
            Pt q = incr(p, b->v, j < 2 ? -.57f : .57f);
            bool east = j == 1 || j == 2;
            float dx = east ? w : -w;
            q.x += ca * dx;
            q.z -= sa * dx;
            q.y += j < 2 ? w : -w;
            v[j] = vtx(q, c, east ? 4080 : 2064, j < 2 ? 4064 : 32);
        }
    }
    out->fog = fog;
    out->stars = stars;
}
static void disturb(uintptr_t arg0, uintptr_t arg1) {
    const Race *r = (const Race *)arg0;
    struct Coast *out = (struct Coast *)arg1;
    const Craft *player = r->craft;
    unsigned t = r->ticks + 1;
    int n = out->length, start = out->first;
    float d = player->distance - r->lap * COURSE;
    unsigned f = t & 255;
    bool reset = fluid->tick + 1 != t;
    if (reset)
        memset(fluid->push, 0, sizeof(fluid->push));
    fluid->tick = t;

    float pos[PILOTS];
    for (int k = 0; k < PILOTS; k++)
        pos[k] = d + gap(r->craft[k].distance, player->distance);
    for (int i = 0; i < n; i++) {
        int s = start + i;
        int along = REEF_IN + 2 * s;
        for (int j = 0; j < 2; j++) {
            int sign = j ? 1 : -1;
            float force = 0;
            int heat = 0;
            for (int k = 0; k < PILOTS; k++) {
                const Craft *v = r->craft + k;
                float lead = along - pos[k];
                if (lead > 45 || lead < -22)
                    continue;
                float off = lead - 12 - .096f * v->speed;
                float side = saturate(.52f + sign * (v->side * .104f + .19f * v->steer));
                float w = falloff(off * .042f) * (.22f + side) * saturate(v->speed / 84) *
                          (.66f + .93f * v->boost);
                force += w;
                heat += nearest((k == 1 ? 146 : k == 0 ? -111 : 42) * w);
            }

            Pressure *p = &fluid->push[s][j];
            float h = p->offset;
            float l = s ? fluid->push[s - 1][j].offset : 0;
            float u = s + 1 < GROUND_ROWS ? fluid->push[s + 1][j].offset : 0;
            p->speed = .78f * p->speed + .094f * (3.88f * clamp(force, 0, 1.73f) - h) +
                       .13f * (l + u - 2 * h);
            p->light = (p->light * 7 + nearest(134 * force)) >> 3;
            p->heat = (p->heat * 6 + heat * 2) >> 3;
        }
    }
    for (int i = 0; i <= n; i++) {
        int s = start + i;
        int along = REEF_IN + 2 * s;
        const Track *a = &path[along >> 2];
        const Vertex *in = swell[f][s];
        Vertex *dst = out->near[i];
        memcpy(dst, in, sizeof(Crest));
        float fade = saturate((n - i) * .2f) * saturate((along - REEF_IN) / 47.f) *
                     saturate((REEF_OUT - along) / 49.f);
        for (int j = 0; j < 2; j++, dst += GROUND_COLS) {
            int sign = j ? 1 : -1;
            Pressure *p = &fluid->push[s][j];
            p->offset = clamp(p->offset + p->speed, -.58f, 9);
            float energy = p->offset * fade;
            float dx = a->c * sign * energy * 32, dz = -a->s * sign * energy * 32;
            int intensity = nearest(p->light * fade * .83f), tone = nearest(p->heat * fade);
            for (int k = 1; k < 21; k++) {
                Vertex v = dst[k];
                int x = v.u * 47 + t * 242, y = v.v * 24 - t * 315;
                int diffuse = bilerp(fluid->atlas, x, y);
                int sheen = bilerp(fluid->atlas, y + x / 6, x * 2 - 192 * t);
                int intensity2 = (diffuse * sheen >> 7) - 46;
                float bend = k < 6    ? k * .092f
                             : k > 16 ? (21 - k) * .17f
                                      : .56f + face[k].lift * .29f;
                v.x += nearest(dx * bend);
                v.z += nearest(dz * bend);
                v.y += nearest(energy * bend * (face[k].lift * 18 + (diffuse - 72) * .014f));
                int foam = (intensity2 * nearest(fade * 128)) >> 8;
                int w = k < 14 ? 76 - k * 3 : 8;
                v.r = sat8(v.r + foam + ((intensity + tone) * w >> 8));
                v.g = sat8(v.g + foam + ((intensity - (tone >> 1)) * w >> 8));
                v.b = sat8(v.b + foam + ((intensity - tone) * w >> 8));
                v.u += (sheen - 66) * intensity >> 8;
                v.v += (diffuse - 58) * intensity >> 8;
                dst[k] = v;
            }
        }
    }
    spindrift(r, out, reset);
    out->tick = t;
}
// Waves react a tick after the impulse. Geometry for the current tick
// stays immutable for the reflection and both eyes while core 1 computes.
static void breakwater(void) {
    breakers.count = distant_surf.count = drift.count = salt.count = 0;
    pending = NULL;
    if (course_d < REEF_IN - 149 || course_d > REEF_OUT + 14)
        return;
    int first = in_range(((int)course_d - REEF_IN - 12) / 2, 0, GROUND_ROWS - 1);
    int end = in_range(((int)course_d + 137 - REEF_IN) / 2, 0, GROUND_ROWS - 1);
    int rows = end - first;
    struct Coast *now = shore + (race.ticks & 1);
    int n = 0;
    if (now->tick == race.ticks && now->first <= first && first - now->first <= 2) {
        first = now->first;
        rows = in_range(end - first, 0, SURF_VIEW);
        n = now->length;
        breakers = (Mesh){now->near[0], sweep_indices, n * BANK_INDICES};
        drift = (Mesh){now->froth, quads, 6 * now->fog};
        salt = (Mesh){now->dust, quads, 6 * now->stars};
    }
    if (rows > n)
        distant_surf =
            (Mesh){swell[race.ticks & 255][first + n], sweep_indices, (rows - n) * BANK_INDICES};
    if (course_d < REEF_IN - 64 || course_d >= REEF_OUT + 12)
        return;
    struct Coast *next = shore + ((race.ticks + 1) & 1);
    if (next->tick == race.ticks + 1)
        return;
    next->first = in_range(((int)course_d - REEF_IN - 12) / 2, 0, GROUND_ROWS - 1);
    next->length = in_range(GROUND_ROWS - 1 - next->first, 0, NEAR_SURF);
    pending = next;
    rolling = d3_mp_start_excore(1, disturb, (uintptr_t)&race, (uintptr_t)next);
}
static void gather_sea(void) {
    if (!pending)
        return;
    if (rolling && !d3_mp_join_excore(1)) {
        fluid->tick = 0;
        rolling = false;
    }
    if (!rolling)
        disturb((uintptr_t)&race, (uintptr_t)pending);
    publish(pending->near, (pending->length + 1) * sizeof(Crest));
    if (pending->fog)
        publish(pending->froth, pending->fog * 4 * sizeof(Vertex));
    if (pending->stars)
        publish(pending->dust, pending->stars * 4 * sizeof(Vertex));
}
