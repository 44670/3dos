// SPDX-License-Identifier: GPL-3.0-only
// Level-load work. Both eyes use the same geometry and lighting.
#pragma once

#include <zlib.h>
#include "meshes.h"

extern const u8 world_start[], world_end[], sky_start[], sky_end[];

static void publish(const void *addr, unsigned bytes) {
    if (!d3_3ds_clean_data_cache(addr, bytes))
        fault("Bad geometry address");
}
static void expand(void *dst, unsigned size, const u8 *first, const u8 *end) {
    uLongf len = size;
    if (uncompress(dst, &len, first, (uintptr_t)end - (uintptr_t)first) != Z_OK || len != size)
        fault("Asset decode failed");
}
static int nearest(float x) {
    return (int)(x + (x < 0 ? -.5f : .5f));
}
static int q5(float x) {
    return nearest(x * 32);
}
static u8 sat8(int x) {
    return x > 255 ? 255 : x < 0 ? 0 : x;
}
enum { TILES = COURSE / 16, VISIBLE_TILES = 15 };
// Split the track at 256 m boundaries so no contiguous draw crosses a
// VRAM hole. Indices are relative to the first visible tile, not the lap.
typedef struct {
    unsigned first, limit;
    Vertex *vertices;
} Region;
static const Region road_regions[] = {{0, 64, (Vertex *)0x18088000},
                                      {64, 112, (Vertex *)0x184e0000},
                                      {112, 128, (Vertex *)0x185c6000}};
static u16 *const road_indices = (u16 *)0x183f0000;
static u16 *const sea_indices = (u16 *)0x183f8000;
_Static_assert(TILE_VERTICES * sizeof(Vertex) * 64 <= 0x78000, "Road exceeds bank A");
_Static_assert(TILE_VERTICES * sizeof(Vertex) * 48 <= 0x60000, "Road overlaps scanout");
_Static_assert(TILE_VERTICES * sizeof(Vertex) * 16 <= 0x3a000, "Road exceeds bank B");
_Static_assert(TILE_INDICES * 2 * VISIBLE_TILES <= 0x8000, "Index list exceeds slot");
static Region region_at(unsigned tile) {
    return road_regions[tile < 64 ? 0 : tile < 112 ? 1 : 2];
}
static void draw_road(const C3D_Mtx *m) {
    unsigned start = race.chunk;
    for (unsigned left = VISIBLE_TILES; left;) {
        Region region = region_at(start);
        unsigned count = region.limit - start;
        if (count > left)
            count = left;
        const Vertex *first = region.vertices + (start - region.first) * TILE_VERTICES;
        draw_mesh(m, (Mesh){first, road_indices, count * TILE_INDICES});
        start = (start + count) % TILES;
        left -= count;
    }
}

// Light intensity at half-meter intervals, across the road at one-meter
// intervals. The hull and the road look up the same gate shadows.
typedef struct {
    u8 r, g, b;
} Light;
static Light lighting[COURSE * 2][13];
static Light light_at(float d, float x) {
    return lighting[nearest(d * 2) & (COURSE * 2 - 1)][nearest(clamp(x, -6, 6)) + 6];
}
static void bake_lighting(void) {
    for (int i = 0; i < COURSE * 2; i++) {
        float d = i * .5f;
        Track a = sample(d);
        float forward = .59f * a.s + .81f * a.c;
        float side = .59f * a.c - .81f * a.s;
        int sector = i / 256;
        float along = d - sector * 128;
        float warm = saturate(.43f + .56f * forward);
        for (int k = 0; k < 13; k++) {
            float x = k - 6;
            float gate = along - 56 + x * side * .37f;
            float dim = .70f * falloff(gate * .129f);
            if (sector == 0)
                dim += .62f * falloff((along - 83 + x * .57f) * .113f);
            float sky = 1 - saturate(dim);
            float rim = falloff((fabsf(x) - 5.5f) * .88f);
            float neon = falloff((gate + 2) * .13f);
            if (d >= 292 && d <= 524) {
                // Skylight slots, low side strips and reflected under-light.
                int bay = (int)(d - 292) / 8;
                float a = d - 292 - bay * 8;
                float slot = (bay % 3 == 1 || bay > 25) ? falloff((a - 3.9f) * .22f) : 0;
                float cold = saturate(.5f + x * (bay >= 15 ? .18f : -.18f));
                float bounce = .26f + fabsf(x) * .14f;
                float rib = falloff((a - 3.1f - x * .29f) * .34f);
                lighting[i][k] =
                    (Light){sat8(24 + 95 * slot + 125 * bounce * (1 - cold) + 14 * rim),
                            sat8(36 + 139 * slot + 42 * bounce + 36 * rib),
                            sat8(78 + 121 * slot + 109 * bounce * cold + 26 * rib)};
                continue;
            }
            if (d > 850 && d < 1010) {
                float g = falloff((d - 928 + x * .61f) * .05f);
                lighting[i][k] =
                    (Light){sat8(110 + g * 134), sat8(136 - g * 32), sat8(158 - g * 74)};
                continue;
            }
            lighting[i][k] = (Light){sat8(52 + sky * (63 + warm * 38)),
                                     sat8(71 + sky * (53 + warm * 12) + rim * 23 + neon * 26),
                                     sat8(97 + sky * (48 - warm * 24) + rim * 43 + neon * 58)};
        }
    }
}
static void paint(Vertex *v, Light light) {
    v->r = sat8((v->r * light.r) >> 7);
    v->g = sat8((v->g * light.g) >> 7);
    v->b = sat8((v->b * light.b) >> 7);
}
static void bake_road(void) {
    static _Alignas(32) Vertex module[TILE_VERTICES];
    for (unsigned k = 0; k < TILES; k++) {
        for (int i = 0; i < TILE_VERTICES; i++) {
            Vertex v = TILE.v[i];
            float d = 16 * k + v.z / 32.f, x = v.x / 32.f;
            Track a = sample(d);
            v.x = q5(a.x + x * a.c);
            v.y += q5(a.y + x * a.slope);
            v.z = q5(a.z - x * a.s);
            // Keep edge emitters lit under the arches.
            if (v.g < 195)
                paint(&v, light_at(d, x));
            module[i] = v;
        }
        Region region = region_at(k);
        memcpy(region.vertices + (k - region.first) * TILE_VERTICES, module, sizeof(module));
    }
    for (int k = 0; k < VISIBLE_TILES; k++)
        for (int i = 0; i < TILE_INDICES; i++)
            road_indices[k * TILE_INDICES + i] = k * TILE_VERTICES + TILE.indices[i];
    drain();
}

// World-anchored waves. The camera crosses a periodic lattice every 64 m.
// Move the origin by a whole period so that crests never stick to the screen.
enum { WAVE_FRAMES = 64, GRID = 49, CELLS = GRID - 1 };
_Alignas(32) static Vertex waves[WAVE_FRAMES][GRID * GRID];
_Static_assert(6 * CELLS * CELLS * 2 <= 0x8000, "Ocean indices overlap boot display");
static float water_offset(float x) {
    return x - 64 * nearest(x / 64);
}

static void bake_ocean(void) {
    int n = 0;
    for (int k = 0; k < CELLS; k++) {
        for (int j = 0; j < CELLS; j++) {
            int i = k * GRID + j;
            sea_indices[n++] = i;
            sea_indices[n++] = i + 1;
            sea_indices[n++] = i + GRID;
            sea_indices[n++] = i + GRID;
            sea_indices[n++] = i + 1;
            sea_indices[n++] = i + GRID + 1;
        }
    }
    // Integer harmonics close both the space and time loops.
    float phase[64];
    for (int i = 0; i < 64; i++)
        phase[i] = sinf(i * (6.28318531f / 64));
    for (int f = 0; f < WAVE_FRAMES; f++) {
        for (int j = 0; j < GRID; j++) {
            int z = (j - GRID / 2) * 4;
            for (int i = 0; i < GRID; i++) {
                int x = (i - GRID / 2) * 4;
                float a = phase[(3 * x + z + f) & 63];
                float b = phase[(2 * z - x - 2 * f) & 63];
                float c = phase[(5 * x + 7 * z + 3 * f) & 63];
                float h = .11f * a + .078f * b + .049f * c;
                float light = saturate(.40f + 1.9f * h + .128f * c);
                float sun = falloff(6 * (light - 1));
                Vertex v = {x * 32,
                            q5(h),
                            z * 32,
                            32,
                            5 + light * 14 + sun * 115,
                            68 + light * 93 + sun * 76,
                            96 + light * 92 + sun * 60,
                            42 + light * 57,
                            nearest(520 * c + 420 * b),
                            nearest(1240 * b + 800 * a)};
                waves[f][j * GRID + i] = v;
            }
        }
    }
    publish(waves, sizeof(waves));
    drain();
}

_Alignas(32) static Vertex hull_vertices[HERO_VERTICES];
static Mesh hull_mesh(void) {
    return (Mesh){hull_vertices, HERO.indices, HERO.count};
}
static void light_hull(void) {
    const Craft *player = &race.craft[0];
    const int longitude = q5(player->distance), lateral = q5(player->side);
    unsigned ice_light = 0;
    for (int k = 0; k < FALL_COUNT; k++) {
        float distance = gap(falls[k], player->distance);
        if (distance < -7 || distance > 16)
            continue;
        for (int j = 0; j < PILOTS; j++) {
            const Impact *h = &race.hit[k][j];
            if (h->tick)
                ice_light += nearest(95 * falloff((race.ticks - h->tick) / 28.f) *
                                     falloff((player->side - h->side) / 6));
        }
    }
    for (int i = 0; i < HERO_VERTICES; i++) {
        Vertex v = HERO.v[i];
        if (v.g < 220 || v.r > 80) {
            Light l = lighting[((longitude + v.z + 8) >> 4) & (COURSE * 2 - 1)]
                              [((lateral + v.x + 16) >> 5) + 6];
            l.g = sat8(l.g + ice_light);
            l.b = sat8(l.b + ice_light);
            paint(&v, l);
        }
        hull_vertices[i] = v;
    }
    publish(hull_vertices, sizeof(hull_vertices));
}
static void bake_level(void) {
    // The temporary sky fits in the animation storage before wave generation.
    _Static_assert(sizeof(waves) >= 1024 * 512 * 2, "Sky scratch");
    expand(waves, 1024 * 512 * 2, sky_start, sky_end);
    memcpy((void *)orbit.address, waves, 1024 * 512 * 2);
    drain();
    expand(data, sizeof(data), world_start, world_end);
    publish(data, sizeof(data));
    bake_lighting();
    bake_road();
    bake_ocean();
}
