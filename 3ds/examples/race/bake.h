// SPDX-License-Identifier: GPL-3.0-only
// Level-load work. Both eyes use the same geometry and lighting.
#pragma once

#include <zlib.h>
#include "meshes.h"

extern const u8 world_start[], world_end[], sky_start[], sky_end[];

extern const u8 emission_start[], emission_end[];
extern const u8 glass_start[], glass_end[];
extern const u8 crystal_start[], crystal_end[];
extern const u8 spray_start[], spray_end[];
extern const u8 aurora_start[], aurora_end[];
extern const u8 trench_start[], trench_end[];
extern const u8 breaker_start[], breaker_end[];
#define BREAK_TEXTURE 0x185c8000u
#define WATER_SKY 0x18530000u
static const Texture depths = {WATER_SKY, 256, 128, 6u | GPU_TEXTURE_WRAP_S(GPU_REPEAT),
                               GPU_RGB565};
static const Texture polar_texture = {0x180d8000, 512, 128, 6u | GPU_TEXTURE_WRAP_S(GPU_REPEAT),
                                      GPU_RGB565};
#define REPEAT_XY (6u | GPU_TEXTURE_WRAP_S(GPU_REPEAT) | GPU_TEXTURE_WRAP_T(GPU_REPEAT))
static const Texture crystal = {0x184e0000, 256, 256, REPEAT_XY, GPU_RGB565};
static const Texture foam = {0x180c8000, 256, 128, 6, GPU_RGBA4};
#define RADIANCE 0x185e4000u
static const Texture radiance = {RADIANCE, 256, 128, 6, GPU_RGBA4};
static const Texture facade = {RADIANCE + 256 * 128 * 2, 128, 128, 6, GPU_RGB565};
#define DECK (RADIANCE + (256 + 128) * 128 * 2)
_Static_assert(DECK + 128 * 128 == 0x18600000, "Luma sheet must end at the VRAM boundary");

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
static unsigned tile_offset(unsigned x, unsigned y, unsigned width) {
    static const unsigned a[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return (y & ~7u) * width + (x & ~7u) * 8 + a[x & 7] + 2 * a[y & 7];
}
// The full lap lives in FCRAM. Advance a 32-tile VRAM ring as the camera
// moves, usually one 7 KiB upload every 9 to 12 frames. Both eyes reuse it.
enum { VISIBLE_TILES = 15, ROAD_SLOTS = 32 };
static _Alignas(32) Vertex course[TILES][TILE_VERTICES];
static Vertex *const road = (Vertex *)0x18088000;
static u16 *const road_indices = (u16 *)0x183f0000;
_Static_assert(sizeof(course[0]) * ROAD_SLOTS <= 0x40000, "Road exceeds ring");
_Static_assert(TILES % ROAD_SLOTS == 0, "Road ring must wrap at the finish");
_Static_assert(TILE_INDICES * 2 * VISIBLE_TILES <= 0x8000, "Index list exceeds slot");

static void stage_road(void) {
    static unsigned tags[ROAD_SLOTS];
    static int last = -1;
    if (last == race.chunk)
        return;
    last = race.chunk;
    for (int i = 0; i < VISIBLE_TILES; ++i) {
        unsigned tile = (race.chunk + i) % TILES, slot = tile % ROAD_SLOTS;
        if (tags[slot] != tile + 1) {
            memcpy(road + slot * TILE_VERTICES, course[tile], sizeof(course[0]));
            tags[slot] = tile + 1;
        }
    }
    drain();
}
static void draw_road(const C3D_Mtx *m) {
    // The flooded channel has its own guard rails and covers the deck.
    unsigned tile = race.chunk, count = VISIBLE_TILES;
    if (tile >= FLOOD_IN / 16 && tile < FLOOD_OUT / 16) {
        unsigned covered = FLOOD_OUT / 16 - tile;
        if (covered >= count)
            return;
        tile += covered;
        count -= covered;
    }
    unsigned start = tile % ROAD_SLOTS;
    unsigned n = start + count > ROAD_SLOTS ? ROAD_SLOTS - start : count;
    draw_mesh(m, (Mesh){road + start * TILE_VERTICES, road_indices, n * TILE_INDICES});
    if (n < count)
        draw_mesh(m, (Mesh){road, road_indices, (count - n) * TILE_INDICES});
}

// The route limits the camera to a short arc for each 16 m tile. Keep
// only triangles that can reach either eye at any point on that arc.
typedef struct {
    Mesh coast[3], rift, gallery, harbor;
} Vista;
static Vista scenery[TILES];
static Mesh sectors[SEA_HEADINGS][4];
static _Alignas(32) u16 visible_indices[VISTA_INDICES];
static unsigned used_indices;
static const u16 *spans = VISTA_SPANS;
static Mesh visible(Mesh mesh) {
    u16 *out = visible_indices + used_indices;
    unsigned count = 0;
    for (int i = *spans++; i > 0; i--) {
        unsigned first = *spans++, length = *spans++;
        if (first + length > mesh.count || used_indices + count + length > VISTA_INDICES)
            fault("Bad scene range");
        memcpy(out + count, mesh.indices + first, length * sizeof(u16));
        count += length;
    }
    used_indices += (count + 15) & ~15u;
    return (Mesh){mesh.v, out, count};
}
static const Vista *vista(void) {
    return &scenery[((unsigned)race.craft[0].distance / 16) % TILES];
}
static void bake_scenery(const u16 *water) {
    used_indices = 0;
    spans = VISTA_SPANS;
    for (int i = 0; i < TILES; i++) {
        int zone = (i + TILES - 2) / 8;
        Vista *v = scenery + i;
        for (int j = 0; j < 3; j++)
            v->coast[j] = visible(coast[(zone + j) % SECTORS]);
        v->rift = visible(RIFT);
        v->gallery = visible(GALLERY);
        v->harbor = visible(HARBOR);
    }
    for (int i = 0; i < SEA_HEADINGS; i++)
        for (int j = 0; j < 4; j++)
            sectors[i][j] = visible((Mesh){NULL, water, 6 * SEA_CELLS * SEA_CELLS});
    if (used_indices != VISTA_INDICES)
        fault("Incomplete scene list");
    publish(visible_indices, sizeof(visible_indices));
}

// Light intensity at half-meter intervals, across the road at one-meter
// intervals. The hull and the road look up the same gate shadows.
typedef struct {
    u8 r, g, b;
} Light;
static Light lighting[COURSE * 2][13];
static Light light_at(float d, float x) {
    return lighting[wrap_index(nearest(d * 2), COURSE * 2)][nearest(clamp(x, -6, 6)) + 6];
}
static float shaft_light(float d, float x) {
    float sun = 0;
    for (unsigned i = 0; i < sizeof(vents) / sizeof(*vents); i++) {
        float width = d - vents[i] + x * (i & 1 ? .78f : -.78f);
        sun += .7f * falloff(width / 10) + .30f * falloff(width / 24);
    }
    return sun;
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
            if (d > 1170 && d < 1820) {
                float beam = shaft_light(d, x);
                float shade = saturate((d - 1170) / 79) * saturate((1820 - d) / 47);
                float violet = falloff((d - 1520) / 122);
                float edge = fabsf(x) * .16f;
                lighting[i][k] =
                    (Light){sat8(132 - shade * (103 - 59 * violet) + 210 * beam),
                            sat8(143 - shade * (77 + 18 * violet) + 169 * beam + 32 * edge),
                            sat8(154 - shade * 25 + 116 * beam + 42 * edge)};
                continue;
            }
            if (d > 2910 && d < 3770) {
                float depth = saturate(-a.y / 23.f);
                float caustic =
                    falloff((sinf(d * .09f + x * .055f) + .22f * sinf(d * .78f)) * .92f);
                lighting[i][k] = (Light){sat8(86 - 47 * depth + 14 * caustic),
                                         sat8(137 - 66 * depth + 84 * caustic + 45 * rim),
                                         sat8(165 + 69 * caustic + 36 * rim)};
                continue;
            }
            if (d >= PORT_CENTER - 200 && d < PORT_CENTER + 250) {
                // The reactor is to starboard. Place the rail shadows at
                // the actual transit crossings, angled across the pavement.
                float shade = 0;
                for (unsigned r = 0; r < sizeof(rails) / sizeof(*rails); r++)
                    shade += falloff((d - rails[r].d + rails[r].dx * x / 132) / 6);
                float power = falloff((d - PORT_CENTER) / 123) * (.74f + .043f * x);
                float lamps = falloff((d - (PORT_CENTER + 158)) / 84) * (.65f + .055f * x);
                lighting[i][k] = (Light){sat8(107 + 173 * power - 55 * shade),
                                         sat8(113 + 24 * power + 47 * lamps - 48 * shade),
                                         sat8(159 - 92 * power + 96 * lamps - 32 * shade)};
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
// The second sampler adds a signed, neutral-gray detail map to the mirror.
// One half-road mirrored across the center line occupies the final 16 KiB.
static void bake_deck(void) {
    static _Alignas(32) u8 sheet[128 * 128];
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 128; x++) {
            int v = 128;
            int b = (y + 3) & 31;
            int edge = x < 53 ? (x - 12) : (91 - x);
            if (x >= 8 && x < 94) {
                v += (x * 61 + y * 29 + x * y * 7) % 5 - 2;
                v += (x < 30 || x > 76) ? 4 : -3;
                if (x == 30 || x == 76)
                    v -= 17;
                if (x == 29 || x == 75)
                    v += 13;
                if (edge >= 0 && edge <= 9) {
                    if (b == 4 || b == 26 || edge == 0 || edge == 9)
                        v -= 15;
                    if ((edge == 1 || edge == 8) && b >= 4 && b <= 26)
                        v += 19;
                    if (b >= 8 && b < 23 && edge > 1 && edge < 8)
                        v -= (b & 2) ? 25 : 7;
                }
                if (edge >= 12 && edge < 18 && ((x + y) & 7) < 4 && b < 19 && b > 10)
                    v += 44;
                if ((b < 2 || b == 31) && edge > 23 && edge < 28)
                    v += 31;
            }
            sheet[tile_offset(x, y, 128)] = v;
        }
    memcpy((void *)DECK, sheet, sizeof(sheet));
    drain();
}
static void bake_road(void) {
    bake_deck();
    for (unsigned k = 0; k < TILES; k++) {
        for (int i = 0; i < TILE_VERTICES; i++) {
            Vertex v = TILE.v[i];
            float d = 16 * k + v.z / 32.f, x = v.x / 32.f;
            v.u = nearest(fabsf(x) * (4096.f / 6.25f));
            v.v = 4096 - v.z * 8;
            Track a = sample(d);
            v.x = q5(a.x + x * a.c);
            v.y += q5(a.y + x * a.slope);
            v.z = q5(a.z - x * a.s);
            // Keep edge emitters lit under the arches.
            if (v.g < 195)
                paint(&v, light_at(d, x));
            course[k][i] = v;
        }
    }
    for (int k = 0; k < VISIBLE_TILES; k++)
        for (int i = 0; i < TILE_INDICES; i++)
            road_indices[k * TILE_INDICES + i] = k * TILE_VERTICES + TILE.indices[i];
    drain();
}

// World-anchored waves. The camera crosses a periodic lattice every 64 m.
// Move the origin by a whole period so that crests never stick to the screen.
enum { WAVE_FRAMES = 64, CELLS = SEA_CELLS, GRID = CELLS + 1 };
_Alignas(32) static Vertex waves[WAVE_FRAMES][GRID * GRID];

static float water_offset(float x) {
    return x - 64 * nearest(x / 64);
}

static void bake_ocean(void) {
    static u16 sea_indices[CELLS * CELLS * 6];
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
    bake_scenery(sea_indices);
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
                            3 + light * 11 + sun * 115,
                            33 + light * 64 + sun * 101,
                            73 + light * 64 + sun * 91,
                            74 + light * 69,
                            nearest(820 * c + 1230 * b),
                            nearest(2380 * b + 1450 * a)};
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
    float fire = falloff(gap(player->distance, PORT_CENTER) / 116.f);
    unsigned ice_light = 0;
    int amber = 0;
    const Motion *water = &player->water;
    int splash = nearest(water->spray * 85);
    int crest = 49 - 7 * (int)(splash ? race.ticks - water->hit : 0);
    if (player->immersion > 0)
        for (int k = 0; k < BREAK_COUNT; k++) {
            if (!race.broken[k])
                continue;
            float along = gap(player->distance, breaches[k].along);
            int age = (int)(race.ticks - race.broken[k]) - IMPACT_FRAME;
            amber += nearest(106 * falloff(along / 17) *
                             falloff((player->side - 2 * breaches[k].side) / 11));
            ice_light += nearest(56 * falloff(age / 23.f) * falloff(along / 58));
        }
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
            int lane = ((lateral + v.x + 16) >> 5) + 6;
            Light l =
                lighting[wrap_index((longitude + v.z + 8) >> 4, COURSE * 2)][lane < 0    ? 0
                                                                             : lane > 12 ? 12
                                                                                         : lane];
            l.g = sat8(l.g + ice_light);
            l.b = sat8(l.b + ice_light);
            paint(&v, l);
            if (splash) {
                int x = water->bank_hit * v.x - crest;
                int shine = splash - (x < 0 ? -x : x);
                if (shine > 0) {
                    v.g = sat8(v.g + shine);
                    v.b = sat8(v.b + 2 * shine);
                    v.a = sat8(v.a + (shine >> 1));
                }
            }
            if (amber) {
                v.r = sat8(v.r + amber);
                v.g = sat8(v.g + (amber >> 1));
            }
            if (fire > 0 && v.x > -8) {
                float glint = fire * (8 + v.x);
                v.r = sat8(v.r + nearest(glint * 1.41f));
                v.g = sat8(v.g + nearest(glint * .34f));
            }
        }
        hull_vertices[i] = v;
    }
    publish(hull_vertices, sizeof(hull_vertices));
}
// One 64-pose loop in FCRAM. The two eyes and the smaller animals reuse it.
enum { POSES = 64 };
_Alignas(32) static Vertex glider[POSES][SKY_RAY_VERTICES];
static void bake_glider(void) {
    float sine[POSES];
    for (int i = 0; i < POSES; i++)
        sine[i] = sinf(i * (6.28318531f / POSES));
    for (int j = 0; j < SKY_RAY_VERTICES; j++) {
        Vertex p = SKY_RAY.v[j];
        float span = fabsf(p.x) / (32 * 29.f);
        float tail = saturate(-p.z / (32 * 32.f) - .26f);
        int phase = nearest(span * 19 + tail * 45 - p.z * (.23f / 32));
        float lift = 32 * (10.8f * sq(span) + 3.f * tail);
        for (int i = 0; i < POSES; i++) {
            Vertex v = p;
            float wing = sine[(i - phase) & 63];
            v.y += nearest(lift * wing);
            v.x += nearest(90 * tail * sine[(i - phase + 16) & 63] - .074f * sq(wing) * span * p.x);
            glider[i][j] = v;
        }
    }
    publish(glider, sizeof(glider));
}
static void bake_level(void) {
    // The temporary sky fits in the animation storage before wave generation.
    _Static_assert(sizeof(waves) >= 1024 * 512 * 2, "Sky scratch");
    expand(waves, 1024 * 512 * 2, sky_start, sky_end);
    memcpy((void *)orbit.address, waves, 1024 * 512 * 2);
    drain();
    expand(waves, 256 * 128 * 2, emission_start, emission_end);
    memcpy((void *)radiance.address, waves, 256 * 128 * 2);
    drain();
    expand(waves, 128 * 128 * 2, glass_start, glass_end);
    memcpy((void *)facade.address, waves, 128 * 128 * 2);
    drain();
    expand(waves, 256 * 128 * 2, spray_start, spray_end);
    memcpy((void *)foam.address, waves, 256 * 128 * 2);
    drain();
    expand(waves, 256 * 256 * 2, crystal_start, crystal_end);
    memcpy((void *)crystal.address, waves, 256 * 256 * 2);
    drain();
    expand(waves, 512 * 128 * 2, aurora_start, aurora_end);
    memcpy((void *)polar_texture.address, waves, 512 * 128 * 2);
    drain();
    expand(waves, 256 * 128 * 2, trench_start, trench_end);
    memcpy((void *)depths.address, waves, 256 * 128 * 2);
    drain();
    expand(waves, 512 * 128, breaker_start, breaker_end);
    memcpy((void *)BREAK_TEXTURE, waves, 512 * 128);
    drain();
    expand(data, sizeof(data), world_start, world_end);
    u16 *words = (u16 *)data;
    for (unsigned i = 8; i < sizeof(data) / sizeof(u16); i++)
        words[i] += words[i - 8];
    publish(data, sizeof(data));
    bake_lighting();
    bake_road();
    bake_glider();
    bake_ocean();
}
