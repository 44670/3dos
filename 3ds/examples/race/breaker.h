// SPDX-License-Identifier: GPL-3.0-only
// Core 1 builds the traveling swell at load time, then prepares the
// overturning lip, foam and spray one simulation tick ahead.
#pragma once
enum {
    GROUND_ROWS = (REEF_OUT - REEF_IN) / 2 + 1,
    GROUND_COLS = 25,
    RANK_VERTS = GROUND_COLS * 2,
    SURF_VIEW = 76,
    BANK_INDICES = 12 * (GROUND_COLS - 1)
};
typedef Vertex Crest[RANK_VERTS];
// Every vertex is initialized before submission. Skip a redundant boot clear.
static _Alignas(32) Crest swell[SURF_FRAMES][GROUND_ROWS] __attribute__((section(".noinit")));
static _Alignas(32) u16 sweep_indices[SURF_VIEW * BANK_INDICES];

// Cross section from the toe to the crown and the far side of the swell.
// The leading lip outruns the foot as the wave shoals, curls and falls.
enum { LIP = 15 };
static const struct BreakPoint {
    float run, lift, reach;
    u32 color;
} face[GROUND_COLS] = {{5.95f, -.011f, 0, 0x08335239},      {6.46f, .012f, 0, 0x12466752},
                       {7.35f, .027f, 0, 0x1e859466},       {8.4f, .051f, 0, 0x00648944},
                       {9.86f, .093f, 0, 0x00355c62},       {11.12f, .158f, 0, 0x00204953},
                       {12.28f, .243f, 0, 0x0018424d},      {13.43f, .365f, .016f, 0x00275343},
                       {14.55f, .492f, .062f, 0x0040673b},  {15.56f, .632f, .136f, 0x006b7931},
                       {16.28f, .744f, .254f, 0x00878626},  {16.82f, .845f, .417f, 0x00a99021},
                       {17.43f, .891f, .63f, 0x00a9b42f},   {17.88f, .89f, .811f, 0x00c1c31d},
                       {18.16f, .841f, .946f, 0x24d2d918},  {18.41f, .765f, 1.014f, 0x8efaf214},
                       {18.86f, .743f, 1.026f, 0x51e4eb13}, {19.49f, .852f, .973f, 0x20c4cc17},
                       {20.22f, .942f, .845f, 0x07acbf1f},  {21.17f, 1, .73f, 0x0093ae3b},
                       {22.33f, .928f, .494f, 0x05798f4c},  {24.27f, .72f, .29f, 0x05597f56},
                       {27.71f, .417f, .127f, 0x0b548661},  {34.66f, .139f, 0, 0x14447776},
                       {51, -.17f, 0, 0x0b30636b}};
static float smooth(float x) {
    x = saturate(x);
    return x * x * (3 - 2 * x);
}
// Fill odd ticks in physical order. ARM11 averages two signed positions
// or four unsigned color channels per instruction, including the loop seam.
#ifdef __ARM_FEATURE_SIMD32
#include <arm_acle.h>
static inline Vertex between(Vertex a, Vertex b) {
    typedef union {
        Vertex v;
        struct {
            int16x2_t xy, zw;
            uint8x4_t rgba;
            int16x2_t uv;
        };
    } Packed;
    Packed l = {.v = a}, r = {.v = b}, m;
    m.xy = __shadd16(l.xy, r.xy);
    m.zw = __shadd16(l.zw, r.zw);
    m.rgba = __uhadd8(l.rgba, r.rgba);
    m.uv = __shadd16(l.uv, r.uv);
    return m.v;
}
#else
static inline Vertex between(Vertex a, Vertex b) {
    return (Vertex){(a.x + b.x) >> 1, (a.y + b.y) >> 1, (a.z + b.z) >> 1, 32,
                    (a.r + b.r) >> 1, (a.g + b.g) >> 1, (a.b + b.b) >> 1, (a.a + b.a) >> 1,
                    (a.u + b.u) >> 1, (a.v + b.v) >> 1};
}
#endif
static void bake_swell(uintptr_t begin_row, uintptr_t limit) {
    // The falling face spans several meters between consecutive
    // vertices. Repeat the foam across it to keep the filaments narrow.
    static const int texel[GROUND_COLS] = {-416, -343, -262, -204, -161, -128, -105, -96, -87,
                                           -77,  -65,  -54,  -29,  12,   52,   75,   94,  136,
                                           181,  215,  243,  271,  287,  325,  365};
    float plunge[GROUND_COLS], cap[GROUND_COLS], height[GROUND_COLS];
    for (int q = 0; q < GROUND_COLS; q++) {
        plunge[q] = sq(saturate((face[q].reach - .22f) * 1.28f));
        cap[q] = sq(saturate((face[q].reach - .58f) * 2.38f));
        height[q] = saturate(face[q].lift * 3.8f);
    }
    for (unsigned i = begin_row; i < limit; i++) {
        float d = REEF_IN + i * 2;
        Track a = sample(d);
        float fade = smooth(i / 27.f) * smooth((GROUND_ROWS - 1 - i) / 34.f);
        for (int j = 0; j < 2; j++) {
            int bank = j ? 1 : -1;
            int id = 9 * i + bank * 264;
            float reef =
                fade * (12.76f + 3.45f * arc(id) + 2.16f * arc(3 * id) + .98f * arc(id * 7));
            Breaker base = swell_at(d, 0, bank);
            for (int f = 0; f < SURF_FRAMES; f += 2) {
                float age = base.age + f;
                if (age >= 96)
                    age -= SURF_FRAMES;
                int k = f * 4 + bank * 17 * i + (j ? 51 : 546);
                float ripple = arc(k) + .44f * arc(k * 2 + 14 * i);
                float build = smooth((age + 135) / 76);
                float drain = smooth((age + 19) / 58);
                float body = build * (1 - drain);
                float fold = smooth((age + 83) / 49);
                float drop = smooth((age + 39 + 1.94f * ripple) / 21);
                float roll = fold * (1 - drain);
                float curl = roll * (12.46f + 1.90f * drop + .92f * ripple);
                float wall = reef * body + fade * (1.42f + .82f * ripple);
                float lift = fade * body * a.y;
                float runout = 11 * (1 - roll) + 1.28f * arc(2 * k + i);
                float spill = drop * (1 - smooth((age - 10) / 38));
                float sink = smooth((age + 20) / 29);
                float contact = 5.97f - 1.64f * smooth((age + 28) / 31);
                float toe = fade * a.y * (1 - sink) + 1.38f - 1.92f * sink;
                for (int q = 0; q < GROUND_COLS; q++) {
                    const struct BreakPoint *p = face + q;
                    float u = p->lift;
                    int seed = k + q * 11;
                    float noise = arc(seed * 3 + 31 * i) + .48f * arc(seed * 5 - 43 * i);
                    float edge = p->reach;
                    float weight = spill * plunge[q];
                    float x =
                        p->run + runout * u - curl * edge + (.22f * noise + .79f * ripple) * u;
                    float y = -.19f + u * (wall + fade * (q >= 13 ? .66f : .27f) * noise) +
                              lift * height[q];
                    // The falling sheet hits the rail and feeds the smaller
                    // traveling roller. Keep its crest out over the verge.
                    x = mixf(x, contact + .62f * noise + .58f * ripple + .59f * (q - LIP),
                             cap[q] * spill);
                    y = mixf(y, toe + .60f * noise + .31f * ripple, weight);
                    float gain = fade * (noise * 9 + 8 * ripple);
                    int sun = (int)(body * (4 + 12 * arc(seed + 26 * i)) * u);
                    int white = (int)(gain - (16 + 43 * sink) * weight);
                    u32 rgb = p->color;
                    swell[f][i][j * GROUND_COLS + q] = (Vertex){
                        q5(a.x + bank * x * a.c),
                        q5(y),
                        q5(a.z - bank * x * a.s),
                        32,
                        sat8((int)(rgb >> 24) + white + sun),
                        sat8((int)((rgb >> 16) & 255) + white + sun),
                        sat8((int)((rgb >> 8) & 255) + white),
                        rgb,
                        (int)i * 212 - 26500 +
                            (int)(134 * ripple + 83 * noise + 170 * arc(105 * q + k + 21 * i)),
                        texel[q] * 32 + (int)(arc(f * 4 + i * 7) * 260 + 66 * noise)};
                }
            }
        }
    }
    for (int f = 1; f < SURF_FRAMES; f += 2) {
        int next = (f + 1) % SURF_FRAMES;
        for (unsigned i = begin_row; i < limit; i++)
            for (int k = 0; k < RANK_VERTS; k++)
                swell[f][i][k] = between(swell[f - 1][i][k], swell[next][i][k]);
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
enum { NEAR_SURF = 32, SPARKS = MAX_QUADS, SHEET_ROWS = 12, SHEET_COLS = 4 };
typedef struct {
    Pt p, v;
    float w;
    unsigned life;
} Ballistic;
typedef struct {
    short height, speed;
    u8 wet, cap;
} Eddy;
typedef struct {
    Pt p, v;
} Parcel;
typedef struct {
    Parcel edge[SHEET_COLS];
    float load;
} Slice;
typedef struct {
    Eddy roller[2][GROUND_ROWS][WX];
    unsigned stamp[2][GROUND_ROWS];
    // Q8 irradiance and suspended air, advected at different speeds.
    u8 atlas[256 * 256];
    u8 film[2][128][128];
    Ballistic drops[SPARKS];
    Slice sheet[PILOTS][SHEET_ROWS];
    unsigned next;
    unsigned tick;
} ShoalWater;
_Static_assert(sizeof(ShoalWater) <= D3_3DS_AXI_WRAM_SIZE, "Current storage");
static _Alignas(4096) ShoalWater reserve;
static ShoalWater *fluid;
static struct Coast {
    _Alignas(32) Crest near[NEAR_SURF + 1];
    _Alignas(32) Vertex froth[MAX_QUADS * 4], dust[SPARKS * 4];
    unsigned fog, stars, tick;
    _Alignas(32) Vertex foam[NEAR_SURF + 1][WX];
    _Alignas(128) u8 bubbles[128 * 128];
    int bank[NEAR_SURF + 1];
    int lo, hi;
    int first, length;
} shore[2], *pending;
static bool rolling;
_Static_assert((int)NEAR_SURF <= NEAR_Z, "The two water grids share indices");
_Static_assert(4 * NEAR_SURF <= 128 && 4 * (WX - 1) <= 128, "Foam tile bounds");
static Mesh breakers, distant_surf, drift, salt, whitewater;
static const u8 *aeration;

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
    memset(fluid->stamp, 0, sizeof(fluid->stamp));
    memset(fluid->roller, 0, sizeof(fluid->roller));
    fluid->tick = 0;
}
#include "spindrift.h"
// Each water quad covers a 4 x 4 block of the LA4 texture. Trace foam
// upstream through the previous sheet in track space, independent of the
// camera. The low nibble is coverage, the high nibble is scattered light.
static void aerate(struct Coast *out, unsigned t, int i, bool reset) {
    enum { WIDTH = 4 * (WX - 1) };
    int row = out->first + i;
    bool valid = !reset && fluid->stamp[(t - 1) & 1][row] + 1 == t;
    const Eddy *a = fluid->roller[t & 1][row];
    const Eddy *b = fluid->roller[t & 1][row + 1];
    int direction = out->bank[i];
    for (int x = 0; x < WIDTH; x += 4) {
        int j = x >> 2;
        if (!(a[j].wet | a[j + 1].wet | b[j].wet | b[j + 1].wet))
            continue;
        u8 *block = out->bubbles + tile_offset(x, i * 4, 128);
        for (int k = 0; k < 4; k++) {
            int y = 4 * row + k;
            u8 *dst = fluid->film[t & 1][y & 127];
            const u8 *src = fluid->film[(t - 1) & 1][y & 127];
            int v = k * 2 + 1;
            int wet = a[j].wet * (8 - v) + b[j].wet * v;
            int slope = a[j + 1].wet * (8 - v) + b[j + 1].wet * v - wet;
            int peak = a[j].cap * (8 - v) + b[j].cap * v;
            int grad = a[j + 1].cap * (8 - v) + b[j + 1].cap * v - peak;
            const u8 *eddy = fluid->atlas + (((y * 27 + t / 4) & 255) * 256);
            u8 *px = block + ((k & 1) * 2 + (k >> 1) * 8);
            for (int l = 0; l < 4; l++) {
                int u = 2 * l + 1;
                int water = (wet * 8 + u * slope) >> 6;
                int crest = (peak * 8 + u * grad) >> 6;
                int drift = x + l;
                int turbulence = eddy[(drift * 7 + direction * t * 11) & 255];
                int upstream = drift + direction * (1 + ((crest + turbulence) >> 8));
                int advected = 0;
                if (valid && (unsigned)upstream < WIDTH)
                    advected = (src[upstream] * 218) >> 8;
                int bleach = crest * in_range(turbulence - 35, 0, 204) >> 8;
                int froth = bleach > advected ? bleach : advected;
                int light = froth + ((turbulence * water) >> 10);
                dst[drift] = sat8(froth);
                int coverage = in_range(water, 0, 118) + ((light * 123) >> 8);
                px[(l & 1) + (l >> 1) * 4] = (sat8(light) & 240) | (sat8(coverage) >> 4);
            }
        }
    }
}

// The foamy roller after the lip hits the deck. A cross-current transports
// entrained air while a damped height field carries the shorter waves.
// The solver works in track coordinates and never opens a hole around a car.
static void overtopping(const Race *r, struct Coast *out, unsigned t, bool reset) {
    int first = NEAR_SURF + 1, last = 0;
    Lip lip = {0};
    for (int i = 0; i <= out->length; i++) {
        int row = i + out->first;
        int d = REEF_IN + 2 * row;
        Track a = sample(d);
        int bank;
        Breaker b = nearest_front(d, t, &bank);
        Vertex *strip = out->foam[i];
        out->bank[i] = bank;
        Eddy *src = fluid->roller[(t - 1) & 1][row];
        Eddy *dst = fluid->roller[t & 1][row];
        const unsigned *previous_row = fluid->stamp[(t - 1) & 1];
        bool valid = !reset && previous_row[row] + 1 == t;
        bool forward = i && previous_row[row - 1] + 1 == t;
        bool back = i < out->length && previous_row[row + 1] + 1 == t;
        fluid->stamp[t & 1][row] = t;
        float fade = saturate((out->length - i) * .20f);
        whitecap(out, a, b, bank, t, row, fade, &lip);
        bool touched = false;
        for (int j = 0; j < WX; j++) {
            float x = (j - 12) * .528f;
            Runup w = runup(b, bank * x);
            int white = nearest(240 * w.foam * b.amplitude);
            int u = (j + 12) * 733 + t * bank * 418, v = row * 1559 + t * 174;
            int froth = bilerp(fluid->atlas, u + phase(v >> 7) * 65, v);
            int noise = froth - 78;
            int kick = (noise * white) >> 7;
            int height = 0, speed = 0;
            if (valid) {
                int h = src[j].height;
                int left = src[j ? j - 1 : j].height;
                int right = src[j + 1 < WX ? j + 1 : j].height;
                int front = forward ? fluid->roller[(t - 1) & 1][row - 1][j].height : h;
                int rear = back ? fluid->roller[(t - 1) & 1][row + 1][j].height : h;
                speed = (204 * src[j].speed + 61 * (left + right - 2 * h) +
                         5 * (front + rear - 2 * h) - 21 * h) >>
                        8;
                height = h;
            }
            speed = in_range(speed + kick, -180, 180);
            height = in_range(height + speed, -320, 320);
            float depth = w.depth * fade;
            float h = depth + fade * height * .00078f - .09f;
            dst[j] = (Eddy){height, speed, sat8(nearest(h * 197)), sat8(white)};
            touched |= h > 0;
            int foam = nearest(saturate(depth * 3) * (white * .12f + noise * .36f));
            int sun = foam + in_range(speed - 72, 0, 90);
            strip[j] = (Vertex){q5(a.x + x * a.c),
                                q5(a.y + x * a.slope + h),
                                q5(a.z - x * a.s),
                                32,
                                sat8(sun - 30),
                                sat8(52 + foam),
                                sat8(104 + foam),
                                sat8(93 - foam / 2),
                                in_range(j * 128, 16, 3056),
                                4096 - i * 128};
        }
        if (touched) {
            if (i < first)
                first = i;
            last = i;
        }
    }
    // A submerged foil launches a short compression wave. Leave the
    // incoming bulk flow intact so the next hull still meets the breaker.
    for (int id = 0; id < PILOTS; id++) {
        const Craft *v = r->craft + id;
        const Motion *m = &v->water;
        if (m->load <= 0)
            continue;
        float z = gap(v->distance, REEF_IN) - v->speed * dt + m->contact_z;
        int row = nearest(z * .5f);
        if (row < out->first || row >= out->first + out->length)
            continue;
        int col = in_range(12 + nearest((v->side + m->contact_x) / .528f), 0, WX - 1);
        Eddy *q = fluid->roller[t & 1][row] + col;
        q->speed = in_range(q->speed + nearest(184 * m->load), -180, 180);
        q->cap = sat8(q->cap + nearest(128 * m->load));
    }
    out->lo = first > 0 ? first - 1 : 0;
    out->hi = last < out->length ? last + 1 : last;
    memset(fluid->film[t & 1], 0, sizeof(fluid->film[0]));
    memset(out->bubbles, 0, sizeof(out->bubbles));
    for (int i = out->lo; i < out->hi; i++)
        aerate(out, t, i, reset);
}

// Advect highlights over the face. The undisturbed far seam is identical
// to the last near row, even when the camera moves two rows in one tick.
static void disturb(uintptr_t arg0, uintptr_t arg1) {
    const Race *r = (const Race *)arg0;
    struct Coast *out = (struct Coast *)arg1;
    unsigned t = r->ticks + 1;
    int n = out->length, start = out->first;
    bool reset = !fluid->tick || fluid->tick + 1 != t;
    fluid->tick = t;
    out->fog = 0;
    if (reset) {
        memset(fluid->drops, 0, sizeof(fluid->drops));
        memset(fluid->sheet, 0, sizeof(fluid->sheet));
        fluid->next = 0;
    }
    for (int i = 0; i <= n; i++) {
        int s = start + i;
        const Vertex *in = swell[t % SURF_FRAMES][s];
        Vertex *dst = out->near[i];
        memcpy(dst, in, sizeof(Crest));
        int strength = nearest(128 * saturate((n - i) * .20f));
        for (int j = 0; j < 2; j++, dst += GROUND_COLS) {
            for (int k = 1; k < 21; k++) {
                Vertex *v = dst + k;
                int x = v->u * 47 + t * 242, y = v->v * 24 - t * 315;
                int diffuse = bilerp(fluid->atlas, x, y);
                int sheen = bilerp(fluid->atlas, y + x / 6, x * 2 - 192 * t);
                int value = (diffuse * sheen >> 7) - 46;
                int foam = value * strength >> 9;
                v->r = sat8(v->r + foam);
                v->g = sat8(v->g + foam);
                v->b = sat8(v->b + foam);
                v->u += (sheen - 66) * strength >> 8;
                v->v += (diffuse - 58) * strength >> 8;
            }
        }
    }
    overtopping(r, out, t, reset);
    spindrift(r, out);
    out->tick = t;
}
static void breakwater(void) {
    breakers.count = distant_surf.count = drift.count = salt.count = whitewater.count = 0;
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
        aeration = now->bubbles;
        if (now->hi > now->lo)
            whitewater = (Mesh){now->foam[now->lo], cells, (now->hi - now->lo) * 6 * (WX - 1)};
    }
    if (rows > n)
        distant_surf = (Mesh){swell[race.ticks % SURF_FRAMES][first + n], sweep_indices,
                              (rows - n) * BANK_INDICES};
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
    if (pending->hi > pending->lo) {
        publish(pending->foam[pending->lo],
                (pending->hi - pending->lo + 1) * sizeof(pending->foam[0]));
        publish(pending->bubbles, sizeof(pending->bubbles));
    }
    if (pending->fog)
        publish(pending->froth, pending->fog * 4 * sizeof(Vertex));
    if (pending->stars)
        publish(pending->dust, pending->stars * 4 * sizeof(Vertex));
}
