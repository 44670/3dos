// SPDX-License-Identifier: GPL-3.0-only
// Core 1 advances water that has lost contact with a crest or a hull.
#pragma once

enum { CURL = 6 };
// Per row, allow the curled front and two banks of lip spray. Each pair
// of adjacent hull slices contributes one strip of connected quads.
_Static_assert((NEAR_SURF + 1) * (CURL + 2) + PILOTS * (SHEET_COLS - 1) * (SHEET_ROWS - 1) <=
                   MAX_QUADS,
               "Spray geometry");
static void fling(Pt p, Pt step, float size, unsigned life) {
    Ballistic *b = fluid->drops + (fluid->next++ % SPARKS);
    *b = (Ballistic){p, step, size, life};
}

static Pt water_step(Track a, float across, float up, float along) {
    return (Pt){a.c * across + a.s * along, up, a.c * along - a.s * across};
}

// Each strip starts on the struck pontoon. Water at the chine sheds less
// forward momentum than the outer edge. The difference peels the strip
// over the cockpit and leaves a ragged edge trailing behind the engine.
static void thrown_sheet(const Race *r, struct Coast *out, int id) {
    const Craft *v = &r->craft[id];
    const Motion *m = &v->water;
    const unsigned t = r->ticks + 1;
    Slice *strip = fluid->sheet[id], *rim = strip + t % SHEET_ROWS;
    rim->load = 0;
    float gap_m = gap(v->distance, r->craft[0].distance);
    if (!m->hit || gap_m < -2.7f || gap_m > 83 || t - m->hit > 49)
        return;
    unsigned seed = hash_wave(t + 76421 * id);
    float push = saturate(m->load * 2.1f);
    if (push > .02f) {
        int side = m->bank_hit;
        Track a = sample(v->distance);
        float speed = v->speed * dt;
        float flow = side * (.10f + .16f * push);
        float roll = m->bank - .235f * v->steer;
        rim->load = (.47f + .53f * push) * (.85f + .15f * rand1(seed));
        for (int k = 0; k < SHEET_COLS; ++k) {
            float u = k / (float)(SHEET_COLS - 1);
            float x = clamp(m->contact_x + side * (.19f + .46f * u), -1.54f, 1.54f);
            float z = 1.43f - 2.52f * u + .51f * m->contact_z;
            float w = speed * (.94f - .35f * u);
            float jump = (.155f + .163f * push) * (1.10f - .65f * u + .34f * rand1(seed + k));
            float deflect = flow * (1.46f * u - .98f);
            Pt p = transform(a, v->side + x + z * (.12f * v->steer + m->yaw),
                             v->pose.y - a.y - .23f + x * (roll + a.slope) + z * v->pose.pitch, z);
            Pt step = water_step(a, deflect + .35f * v->velocity * dt, jump + w * v->pose.pitch, w);
            rim->edge[k] = (Parcel){p, step};
            // Droplets detach with different amounts of slip, then follow
            // world-space trajectories even if the craft turns or brakes.
            for (int n = 0; n < (id ? 1 : 3); ++n) {
                seed += 17;
                float vx = flow * (rand1(seed) * 1.86f - 1.13f);
                float vz = speed * (.15f + .76f * rand1(seed + 1));
                float vy = jump * (.55f + .96f * rand1(seed + 2)) + vz * v->pose.pitch;
                fling(p, water_step(a, vx, vy, vz), .028f + .081f * rand1(seed + 3), 18);
            }
        }
    }
    Vertex last[SHEET_COLS];
    bool connected = false;
    for (int i = 0; i < SHEET_ROWS; ++i) {
        Slice *s = strip + (t + SHEET_ROWS - i) % SHEET_ROWS;
        if (s->load == 0) {
            connected = false;
            continue;
        }
        float life = 1 - i / (float)(SHEET_ROWS - 1);
        float a = s->load * life * (2 - life);
        Vertex row[SHEET_COLS];
        for (int k = 0; k < SHEET_COLS; ++k) {
            Parcel *p = s->edge + k;
            p->v.y -= .0036f;
            p->v.x *= .969f;
            p->v.z *= .969f;
            p->p = incr(p->p, p->v, 1);
            int u = 2064 + k * (2016 / (SHEET_COLS - 1));
            int h = 248 + nearest(3790 * life);
            u32 c = rgba(k == 0 || i > 4 ? 0xdbffff
                         : k == 1        ? 0x44dcfa
                                         : 0x009abf,
                         (k == 0 || k == SHEET_COLS - 1 ? 179 : 249) * a);
            row[k] = vtx(p->p, c, u, h);
            if (connected && k) {
                Vertex *q = out->froth + out->fog++ * 4;
                q[0] = row[k - 1];
                q[1] = row[k];
                q[2] = last[k];
                q[3] = last[k - 1];
            }
        }
        memcpy(last, row, sizeof(last));
        connected = true;
    }
}
// A breaking front keeps a curved rim until the lip falls into the
// trough. Air and loose spray continue on their own trajectories.
typedef struct {
    Vertex edge[CURL];
    bool visible;
} Lip;
static void whitecap(struct Coast *out, Track a, Breaker b, int bank, unsigned t, int row,
                     float fade, Lip *last) {
    float x = -b.age * b.velocity;
    bool connect = last->visible;
    last->visible = false;
    if (x > 8.2f || x < -7.3f)
        return;
    Runup w = runup(b, x);
    float distance = saturate((row - out->first - 3) * .27f);
    float energy = fade * distance * saturate(w.depth * .87f) * saturate(8.2f - fabsf(x));
    if (energy < .025f)
        return;
    unsigned seed = hash_wave(row * 50719);
    float gust = arc(t * 21 + seed);
    float phase = arc(row * 86 + t * 23) + .4f * gust;
    float y = w.depth + x * bank * a.slope;
    float lift = energy * (.84f + .47f * phase);
    float curl = energy * (1.13f + .49f * gust);
    static const struct {
        float x, y;
        u32 c;
        int v;
    } rim[CURL] = {{1.91f, -.53f, 0x00749b, 0},    {.45f, .19f, 0x008cb5, 730},
                   {-.17f, .78f, 0x32d9ea, 1348},  {-.78f, .90f, 0x92f7ff, 1792},
                   {-1.08f, .53f, 0xebffff, 2376}, {-1.41f, -.31f, 0xceffff, 4048}};
    Vertex line[CURL];
    for (int j = 0; j < CURL; j++) {
        float xx = x + rim[j].x * curl + .27f * phase;
        float h = y + lift * rim[j].y + .22f * gust;
        Pt p = transform(a, bank * xx, h, 0);
        float alpha = energy * (j == 4 ? 214 : 143);
        line[j] = vtx(p, rgba(rim[j].c, alpha), row & 1 ? 2064 : 4080, rim[j].v);
        if (connect && j) {
            Vertex *q = out->froth + out->fog++ * 4;
            q[0] = last->edge[j - 1];
            q[1] = line[j - 1];
            q[2] = line[j];
            q[3] = last->edge[j];
        }
    }
    memcpy(last->edge, line, sizeof(line));
    last->visible = true;
    float size = energy * (1.55f + .29f * gust);
    Vertex *q = out->froth + out->fog++ * 4;
    for (int k = 0; k < 4; ++k) {
        bool end = k == 1 || k == 2;
        float side = end ? size : -size;
        float z = side * (.78f + .72f * gust);
        float across = bank * (x + side + (k < 2 ? .66f : -.79f));
        float h = y + (k < 2 ? -.68f : 1.6f * energy) + z * (.17f * gust);
        Pt p = transform(a, across, h, z);
        q[k] = vtx(p, rgba(0xc5faff, energy * 82), end ? 2032 : 16, k < 2 ? 16 : 4080);
    }
    unsigned k = seed + 337 * t;
    if (energy > .29f) {
        Pt p = transform(a, bank * (x - curl), y + .58f * lift, rand1(k) * 2 - 1);
        Pt v = water_step(a, -bank * b.velocity * (.82f + .41f * rand1(k + 1)),
                          energy * (.04f + .11f * rand1(k + 2)), .03f * gust);
        fling(p, v, .034f + .087f * rand1(k + 3), 14);
    }
}

// Fine spray leaves the moving lip with a little of its velocity. The gust
// field bends the spray as it falls, independently of the observer.
static void spindrift(const Race *r, struct Coast *out) {
    unsigned t = r->ticks + 1;
    float d = r->craft[0].distance - r->lap * COURSE;
    float ca = cosf(r->yaw), sa = sinf(r->yaw);
    unsigned stars = 0;
    for (int i = 0; i < out->length; i++) {
        int row = out->first + i;
        float range = REEF_IN + 2 * row - d;
        if (range < 3)
            continue;
        for (int j = 0; j < 2; j++) {
            Vertex v = out->near[i][j * GROUND_COLS + LIP];
            if (v.y < 66)
                continue;
            float gain = saturate((range - 4) / 10) * saturate((v.y - 66) / 98.f) *
                         saturate((48 - range) / 9);
            unsigned seed = hash_wave(row * 9734 + j * 103);
            float gust = arc(t * 14 + seed);
            Pt p = {v.x / 32.f, v.y / 32.f, v.z / 32.f};
            if (gain > 0) {
                Vertex *q = out->froth + out->fog++ * 4;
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
            p.x += a->s * gust;
            p.z += a->c * gust;
            fling(p, step, .026f + .112f * rand1(h + 299), 37);
        }
    }
    for (int id = PILOTS - 1; id >= 0; --id)
        thrown_sheet(r, out, id);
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
        float fade = saturate((depth - 3) / 4) * saturate(b->life * .20f);
        if (p.y > r->y + depth * .72f)
            continue;
        Vertex *v = out->dust + 4 * stars++;
        float w = b->w * 1.64f;
        u32 c = rgba(0xd7fcff, fade * 252);
        Pt blur = b->v;
        blur.z -= ca * r->craft[0].speed * dt;
        blur.x -= sa * r->craft[0].speed * dt;
        for (int j = 0; j < 4; j++) {
            Pt q = incr(p, blur, j < 2 ? -.30f : .30f);
            bool east = j == 1 || j == 2;
            float dx = east ? w : -w;
            q.x += ca * dx;
            q.z -= sa * dx;
            q.y += j < 2 ? w : -w;
            v[j] = vtx(q, c, east ? 4080 : 2064, j < 2 ? 4064 : 32);
        }
    }
    out->stars = stars;
}
