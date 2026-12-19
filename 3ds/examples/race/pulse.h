// SPDX-License-Identifier: GPL-3.0-only
// Keep the interactive part of the channel in a rolling grid. Velocities
// read a complete height field before any cell advances to the next tick.
#pragma once
enum { WX = 2 * ACROSS - 1, WZ = 128, NEAR_Z = 36, NEAR_N = WX * (NEAR_Z + 1) };
typedef struct {
    short h, v, foam, heat;
} Cell;
static Cell wave_grid[WZ][WX];
static _Alignas(32) Vertex patch[NEAR_N];
static _Alignas(32) u16 cells[NEAR_Z * (WX - 1) * 6];
static Mesh disturbed, undisturbed;
static float course_d;
static int last_row;
static _Alignas(32) Vertex water_base[FLOOD_STEPS][STRIPS * 2 + 1][WX];
// Interpolate the offline water frames at double density. Use the spare
// position component as a foam mask until the vertex is sent to PICA.
static void bake_wave_grid(void) {
    for (int z = 0; z <= STRIPS * 2; z++) {
        Track a = sample(z + FLOOD_IN);
        for (int x = 0; x < WX; x++) {
            float side = (x - 12) * .4935f;
            int px = q5(a.x + a.c * side), pz = q5(a.z - a.s * side);
            unsigned noise = 232 + phase(z * 29 + x * 17);
            for (int f = 0; f < FLOOD_STEPS; f++) {
                Vertex p = flood[f][z / 2][x / 2], q = flood[f][(z + 1) / 2][(x + 1) / 2];
                water_base[f][z][x] = (Vertex){px,
                                               (p.y + q.y) / 2,
                                               pz,
                                               noise,
                                               (p.r + q.r) / 2,
                                               (p.g + q.g) / 2,
                                               (p.b + q.b) / 2,
                                               p.a,
                                               (p.u + q.u) / 2,
                                               (p.v + q.v) / 2};
            }
        }
    }
}
static void load_patch(void) {
    for (int i = 0; i < NEAR_Z; i++)
        for (int j = 0; j < WX - 1; j++) {
            int t = i * WX + j;
            u16 index[] = {t, t + 1, t + WX, t + WX, t + 1, t + 1 + WX};
            memcpy(cells + (i * (WX - 1) + j) * 6, index, sizeof(index));
        }
    publish(cells, sizeof(cells));
    last_row = 0;
}
static inline int in_range(int x, int a, int b) {
    return x < a ? a : x > b ? b : x;
}
static void stir(int row, int x, int h, int light, int hue) {
    if (x <= 0 || x >= WX - 1)
        return;
    Cell *a = &wave_grid[row & (WZ - 1)][x];
    a->v = in_range(a->v + h, -2048, 2048);
    a->foam = in_range(a->foam + light, 0, 464);
    a->heat = in_range(a->heat + hue, -255, 255);
}
static void update_waves(void) {
    int d = (int)course_d;
    if (d < FLOOD_IN - 174 || d > FLOOD_OUT + 20)
        return;
    if (d < last_row || last_row == 0) {
        memset(wave_grid, 0, sizeof(wave_grid));
        last_row = d;
    }
    for (int z = last_row + 1; z <= d; z++)
        memset(wave_grid[(z + 46) & (WZ - 1)], 0, WX * sizeof(Cell));
    last_row = d;
    for (int z = d - 12; z <= d + 44; z++) {
        Cell *p = wave_grid[(z - 1) & (WZ - 1)], *a = wave_grid[z & (WZ - 1)],
             *b = wave_grid[(z + 1) & (WZ - 1)];
        for (int k = 1; k < WX - 1; k++) {
            int dx = a[k + 1].h + a[k - 1].h - 2 * a[k].h;
            int dy = b[k].h + p[k].h - 2 * a[k].h;
            int speed = (a[k].v * 235 + dx * 78 + dy * 19 - a[k].h * 5) >> 8;
            a[k].v = in_range(speed, -1300, 1300);
        }
    }
    for (int k = 0; k < PILOTS; k++) {
        const Craft *pilot = &race.craft[k];
        float at = pilot->distance - race.lap * COURSE;
        if (at <= FLOOD_IN || at >= FLOOD_OUT || at < d - 10 || at > d + 43)
            continue;
        int x = 12 + nearest(pilot->side * 2);
        int tint = k == 1 ? 210 : k == 0 ? -210 : 40;
        for (int row = (int)(at - pilot->speed * dt); row < (int)at; row++) {
            stir(row, x, -835, 22, tint / 2);
            for (int i = -1; i <= 1; i += 2) {
                stir(row, x + i, -510, 116, tint);
                stir(row, x + 2 * i, 453, 206, tint);
                stir(row, x + 3 * i, 584, 98, tint / 2);
            }
        }
    }
    for (int k = 0; k < BREAK_COUNT; k++) {
        if (!race.broken[k])
            continue;
        const struct Breach *q = &breaches[k];
        int age = (int)(race.ticks - race.broken[k]) - IMPACT_FRAME;
        if (age < 0 || age >= 8 || q->along < d - 8 || q->along > d + 43)
            continue;
        float t = age * dt;
        for (int z = -6; z <= 6; z++) {
            float strength = falloff(z / 7.f) * falloff(t * 8);
            int a = q->side == 1 ? WX - 3 : 2;
            stir(q->along + z, a, nearest(1520 * strength), nearest(274 * strength), 0);
            stir(q->along + z, a - q->side, -nearest(770 * strength), nearest(156 * strength), 0);
        }
    }
    for (int z = d - 12; z <= d + 44; z++)
        for (int x = 1; x < WX - 1; x++) {
            Cell *a = &wave_grid[z & (WZ - 1)][x];
            a->h = in_range(a->h + a->v, -3140, 3140);
            a->foam = in_range((a->foam * 239 >> 8) + (__builtin_abs(a->v) >> 5), 0, 480);
            a->heat = a->heat * 241 / 256;
        }
}
static void cast_light(int first, int n) {
    for (int k = 0; k < BREAK_COUNT; k++) {
        if (!race.broken[k])
            continue;
        const struct Breach *q = &breaches[k];
        int center = q->along - FLOOD_IN - first;
        if (center < -13 || center > n + 16)
            continue;
        int t = (int)(race.ticks - race.broken[k]) - IMPACT_FRAME;
        int shade = nearest(112 * falloff((t + 7) * .045f));
        int sun = nearest(72 + 49 * falloff((t - 5) * .058f));
        int side = q->side;
        for (int j = in_range(center - 16, 0, n); j <= n && j <= center + 14; j++) {
            int h = (n - j) >= 6 ? 256 : (n - j) * 42;
            int v = j - center;
            int shaft = (sun * h * in_range(242 - v * v, 0, 242)) >> 16;
            int shadow = (shade * h * in_range(144 - v * v, 0, 144)) >> 15;
            int offset = side * (7 + (v >> 1));
            for (int x = 0; x < WX; x++) {
                Vertex *w = patch + j * WX + x;
                int u = x - 12 - offset;
                int light = shaft * in_range(150 - u * u, 0, 150) >> 7;
                u = x - 12 - side * 8;
                int darkness = shadow * in_range(128 - u * u, 0, 128) >> 7;
                w->r = sat8(w->r + light - (darkness >> 1));
                w->g = sat8(w->g + (light * 76 >> 7) - darkness);
                w->b = sat8(w->b + (light >> 4) - darkness);
            }
        }
    }
}
// Replace only the nearest whole strips. Match the coarse mesh at the seam.
static void build_patch(void) {
    disturbed.count = 0;
    undisturbed = flood_window(176);
    if (!undisturbed.count)
        return;
    int first = in_range(((int)course_d - 12 - FLOOD_IN) / 2, 0, STRIPS) * 2;
    int n = in_range((int)course_d + 24 - FLOOD_IN - first, 0, NEAR_Z) & ~1;
    if (n > STRIPS * 2 - first)
        n = STRIPS * 2 - first;
    if (n <= 0)
        return;
    int f = (race.ticks >> 1) & (FLOOD_STEPS - 1);
    for (int j = 0; j <= n; j++) {
        int z = first + j, d = z + FLOOD_IN;
        Cell *s = wave_grid[d & (WZ - 1)], *ahead = wave_grid[(d + 1) & (WZ - 1)],
             *behind = wave_grid[(d - 1) & (WZ - 1)];
        int fade = in_range((n - j) * 43, 0, 256);
        for (int x = 0; x < WX; x++) {
            Vertex w = water_base[f][z][x];
            int dx = s[x + !!(x < WX - 1)].h - s[x - !!x].h;
            int dz = ahead[x].h - behind[x].h;
            int crest = in_range((__builtin_abs(dx) + __builtin_abs(dz) - 775) >> 3, 0, 64);
            int foaminess = (((s[x].foam * 59 + crest * 156) >> 4) * w.one * fade) >> 20;
            int intensity = (s[x].heat * 105 * fade) >> 16;
            int scatter = (s[x].h * 3 * fade) >> 16;
            w.y += (s[x].h * 49 * fade) >> 21;
            w.one = 32;
            w.a = in_range(w.a - (foaminess * 85 >> 8), 24, 162);
            w.r = sat8(w.r + foaminess + in_range(intensity, 0, 118) + (intensity * 85 >> 8) -
                       (9 * fade >> 8));
            w.g = sat8(w.g + foaminess + scatter - (__builtin_abs(intensity) * 51 >> 8) -
                       (6 * fade >> 8));
            w.b = sat8(w.b + foaminess + scatter - (intensity >> 1) - (6 * fade >> 8));
            w.u += in_range(dx, -1160, 1160) * fade >> 8;
            w.v += in_range(dz, -1650, 1650) * fade >> 8;
            patch[j * WX + x] = w;
        }
    }
    cast_light(first, n);
    unsigned size = WX * (n + 1) * sizeof(Vertex);
    publish(patch, size);
    disturbed = (Mesh){patch, cells, n * (WX - 1) * 6};
    unsigned used = n / 2 * STRIP_INDICES;
    if (used > undisturbed.count)
        fault("Flood window");
    undisturbed.indices += used;
    undisturbed.count -= used;
}
