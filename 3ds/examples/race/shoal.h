// SPDX-License-Identifier: GPL-3.0-only
// Two schools swimming in opposite phases. The ribbons follow the actual
// flight paths, including the upward kick as a craft passes underneath.
#pragma once
enum { FRY = 768, SEA_GATE = 2000, VIEW_FRY = 168 };
static Track current[FRY + 1];
typedef struct {
    float dx, dy, span;
    unsigned phase;
    float slip, vx;
    Pt history[8];
} Fry;
typedef struct {
    Fry fish[FRY];
    _Alignas(32) Vertex wings[VIEW_FRY * 4], ribbons[VIEW_FRY * 8], auras[VIEW_FRY * 4];
    unsigned n, tick;
} School;
static _Alignas(32) School tide;
static Mesh wings, ribbons, auras;
static bool swimming, working;
static void bake_tide(void) {
    for (int i = 0; i <= FRY; i++)
        current[i] = sample(SEA_GATE + i);
    for (int i = 0; i < FRY; i++) {
        Fry *f = &tide.fish[i];
        f->dx = (rand1(i + 71) - .5f) * 8.5f;
        f->dy = (rand1(i + 53) - .5f) * 5.4f;
        f->span = .40f + .90f * sq(rand1(i + 527));
        f->phase = hash_wave(i * 423u);
    }
}
static inline Vertex fly_vertex(Pt a, u32 c) {
    return (Vertex){q5(a.x), q5(a.y), q5(a.z), 32, c >> 24, c >> 16, c >> 8, c, 0, 0};
}
// The worker has no SDK services, GPU access or heap. The race state stays
// read-only until the mirror list consumes the result on core 0.
static void swim(uintptr_t arg0, uintptr_t arg1) {
    const Race *r = (const Race *)arg0;
    School *out = (School *)arg1;
    const Craft *p = r->craft;
    float d = p->distance - r->lap * COURSE;
    unsigned t = r->ticks;
    bool reset = out->tick + 1 != t;
    unsigned n = 0;
    float craft[PILOTS];
    for (int j = 0; j < PILOTS; ++j)
        craft[j] = d + gap(r->craft[j].distance, p->distance);
    int shift = (t * 19u >> 5) % FRY;
    float sub = (t * 19u & 31) / 32.f;
    int start = (int)d - SEA_GATE + 1;
    if (start < 0)
        start = 0;
    int end = (int)d - SEA_GATE + VIEW_FRY;
    if (end > FRY)
        end = FRY;
    for (int i = start; i < end; i++) {
        int k = i - shift;
        if (k < 0)
            k += FRY;
        Fry *f = out->fish + k;
        int side = (k & 1) ? 1 : -1;
        float along = SEA_GATE + i + sub, lead = along - d;
        const Track *a = current + i, *b = a + 1;
        float age = i + sub;
        float launch = saturate((age - 46) * .0091f);
        launch = launch * launch * (3 - 2 * launch);
        float lift = saturate((age - 511) * .0078f);
        unsigned spin = 4 * i - ((19 * t) >> 4) + r->lap * 161 + 192;
        unsigned flutter = f->phase + t * 17;
        float radius = 13.5f + 4.5f * arc(i * 3 + ((19 * t) >> 5)) + 3.8f * lift;
        float x =
            side * mixf(33, radius * arc(spin + 256), launch) + f->dx + 1.42f * arc(flutter / 4);
        float h = 11 + 8 * side * arc(spin) + f->dy + .65f * arc(f->phase + t * 6);
        float y = mixf(-1, a->y + h, launch) + lift * lift * 57;
        float evade = 0;
        if (lead < 76) {
            for (int j = 0; j < PILOTS; j++) {
                const Craft *v = r->craft + j;
                float z = along - craft[j];
                if (z > 39 || z < -14)
                    continue;
                float q = x - v->side;
                float power = falloff((z - 9) / 30) * falloff(q / 13.f);
                evade += clamp(q, -1, 1) * power * (10 + 5 * v->boost);
            }
        }
        if (reset || lead > VIEW_FRY - 3) {
            f->slip = f->vx = 0;
        }
        f->vx = .81f * f->vx + .052f * (clamp(evade, -15, 15) - f->slip);
        f->slip += f->vx;
        y += fabsf(f->slip) * .61f;
        x += f->slip;
        Pt head = {mixf(a->x, b->x, sub) + x * a->c, y, mixf(a->z, b->z, sub) - x * a->s};
        f->history[t & 7] = head;
        if (reset || lead > VIEW_FRY - 3)
            for (unsigned j = 0; j < 8; j++)
                f->history[j] = head;
        float glow = saturate((VIEW_FRY - 9 - lead) / 40) * saturate((lead - 1) * .18f) *
                     saturate(launch * 8) * saturate((690 - age) / 86);
        if (glow < .02f)
            continue;
        unsigned index = n++;
        u32 tone = side < 0 ? 0x20ffd7 : 0xff547e;
        if (f->phase & 32)
            tone = side < 0 ? 0x70fbff : 0xffbc41;
        float size = f->span;
        float flap = arc(flutter), bank = .42f * arc(spin) + .25f * arc(flutter / 2) + .40f * f->vx;
        Pt axis = {a->c * size, bank * size, -a->s * size};
        Pt nose = {head.x + size * a->s * .72f, head.y - .12f * size, head.z + size * a->c * .72f};
        Pt stern = {head.x - size * a->s * .43f, head.y + size * .09f, head.z - size * a->c * .43f};
        Pt fin = {head.x - size * a->s * .27f, head.y + size * (.13f + flap * .65f),
                  head.z - size * a->c * .27f};
        Vertex *v = out->wings + index * 4;
        u32 tip = rgba(tone, glow * 252);
        v[0] = fly_vertex(nose, rgba(0xffffff, 255 * glow));
        v[1] = fly_vertex(incr(fin, axis, 1), tip);
        v[2] = fly_vertex(stern, rgba(0xfffdf1, 244 * glow));
        v[3] = fly_vertex(incr(fin, axis, -1), tip);
        v = out->ribbons + index * 8;
        u32 c0 = rgba(tone, glow * 179), c1 = rgba(tone, glow * 81), c2 = tone << 8;
        Pt mid = f->history[(t - 3) & 7], tail = f->history[(t - 7) & 7];
        Pt thick = {.23f * axis.x, .13f * size, .23f * axis.z};
        v[0] = fly_vertex(incr(head, thick, 1), c0);
        v[1] = fly_vertex(incr(head, thick, -1), c0);
        v[2] = v[5] = fly_vertex(incr(mid, thick, -.71f), c1);
        v[3] = v[4] = fly_vertex(incr(mid, thick, .71f), c1);
        v[6] = fly_vertex(incr(tail, thick, -.22f), c2);
        v[7] = fly_vertex(incr(tail, thick, .22f), c2);
        v = out->auras + 4 * index;
        float rad = size * 2.85f;
        u32 halo = rgba(tone, (155 + 42 * flap) * glow);
        for (int j = 0; j < 4; ++j) {
            float sx = j == 0 || j == 3 ? -rad : rad;
            Pt q = {head.x + a->c * sx, head.y + (j < 2 ? rad : -rad) * .64f, head.z - a->s * sx};
            v[j] = vtx(q, halo, sx < 0 ? 2064 : 4080, j < 2 ? 4064 : 32);
        }
    }
    out->n = n;
    out->tick = t;
}
static void launch_school(void) {
    swimming = course_d > SEA_GATE - 119 && course_d < SEA_GATE + 690;
    working = swimming && tide.tick != race.ticks &&
              d3_mp_start_excore(1, swim, (uintptr_t)&race, (uintptr_t)&tide);
}
static void gather_school(void) {
    if (!swimming)
        return;
    if (working) {
        if (!d3_mp_join_excore(1))
            tide.tick = 0;
    }
    if (tide.tick != race.ticks)
        swim((uintptr_t)&race, (uintptr_t)&tide);
    unsigned n = tide.n;
    if (n) {
        publish(tide.wings, n * 4 * sizeof(Vertex));
        publish(tide.auras, n * 4 * sizeof(Vertex));
        publish(tide.ribbons, n * 8 * sizeof(Vertex));
    }
    wings = (Mesh){tide.wings, quads, 6 * n};
    ribbons = (Mesh){tide.ribbons, quads, 12 * n};
    auras = (Mesh){tide.auras, quads, 6 * n};
}
static void draw_school(const C3D_Mtx *view) {
    if (!swimming || !tide.n)
        return;
    set_material(NULL);
    blend(false);
    draw_mesh(view, wings);
    blend(true);
    draw_mesh(view, ribbons);
    set_material(&radiance);
    draw_mesh(view, auras);
    set_material(NULL);
}
