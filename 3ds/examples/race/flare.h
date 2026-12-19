// SPDX-License-Identifier: GPL-3.0-only
// Keep positions and texture coordinates resident. Only the RGBA word changes.
#pragma once
#include <stddef.h>
#define WALL_BASE 0x18500000u
_Static_assert(WALL_BASE + RIFT_VERTICES * sizeof(Vertex) <= WATER_SKY,
               "Wall overlaps dive texture");
enum { FLASH_KEYS = 60 };
static struct {
    unsigned first, last;
    int frame;
} zone_light[BREAK_COUNT];
static u16 target[RIFT_VERTICES];
static u32 flash[FLASH_KEYS][RIFT_VERTICES];

static void bake_glow(void) {
    static int owner[RIFT_VERTICES];
    Track tracks[BREAK_COUNT];
    for (int i = 0; i < BREAK_COUNT; i++)
        tracks[i] = sample(breaches[i].along);
    for (int j = 0; j < RIFT_VERTICES; j++) {
        Vertex v = RIFT.v[j];
        float best = 38 * 38;
        owner[j] = -1;
        for (int i = 0; i < BREAK_COUNT; i++) {
            Track a = tracks[i];
            float dx = v.x / 32.f - a.x, dz = v.z / 32.f - a.z;
            float r = dx * dx + dz * dz;
            if (r < best) {
                best = r;
                owner[j] = i;
            }
        }
    }
    unsigned slot = 0;
    for (int k = 0; k < BREAK_COUNT; k++) {
        zone_light[k].first = slot;
        zone_light[k].frame = -1;
        Track a = tracks[k];
        for (int j = 0; j < RIFT_VERTICES; j++)
            if (owner[j] == k) {
                target[slot] = j;
                Vertex v = RIFT.v[j];
                float x = v.x / 32.f - a.x, y = v.y / 32.f - a.y, z = v.z / 32.f - a.z;
                float dx = (x * a.c - z * a.s) * breaches[k].side;
                float dz = x * a.s + z * a.c;
                float shade = saturate((v.r * 2.f + v.g + v.b) / 410.f);
                float r = sqrtf(sq(dx - 6.f) + sq(dz) + sq(y - .20f));
                float ground = falloff(r / 36.f);
                float shaft = falloff((dx - 5) / 20) * falloff((dz + 4.f) / 28.f);
                float sun = shaft * (.5f + .50f * shade) * (.32f + .68f * saturate(y / 16));
                float scatter = falloff((r - 10) / 30.f) * (.47f + .53f * shade);
                for (int f = 0; f < FLASH_KEYS; f++) {
                    float t = f * 2 - IMPACT_FRAME;
                    float ring = falloff((r - t * 1.26f) / 10.f);
                    float sweep = falloff((t + 65 - y * .4f) / 14);
                    int gold = nearest(178 * sun * saturate(f / 19.f));
                    int cold = nearest(216 * scatter * (ring + .87f * sweep));
                    int shadow = nearest(77 * ground * falloff((t + 8) * .056f));
                    u8 red = sat8(v.r + gold + cold / 3 - shadow / 2);
                    u8 green = sat8(v.g + gold * 11 / 21 + cold - shadow);
                    u8 blue = sat8(v.b + gold / 8 + cold * 4 / 3 - shadow);
                    flash[f][slot] = (u32)red | (u32)green << 8 | (u32)blue << 16 | 0xff000000;
                }
                slot++;
            }
        zone_light[k].last = slot;
    }
    memcpy((void *)WALL_BASE, RIFT.v, RIFT_VERTICES * sizeof(Vertex));
    drain();
}
// The preceding frame is idle. Stream one aligned store per affected
// vertex and drain the write buffer before either view can sample the wall.
static void paint_walls(void) {
    if (!vista()->rift.count)
        return;
    for (int k = 0; k < BREAK_COUNT; k++) {
        unsigned tick = race.broken[k];
        int f = tick ? in_range((race.ticks - tick) >> 1, 0, FLASH_KEYS - 1) : -1;
        if (f == zone_light[k].frame)
            continue;
        zone_light[k].frame = f;
        for (unsigned i = zone_light[k].first; i < zone_light[k].last; i++) {
            int j = target[i];
            const void *p = f < 0 ? (const void *)&RIFT.v[j].r : (const void *)&flash[f][i];
            __builtin_memcpy(
                (void *)(uintptr_t)(WALL_BASE + sizeof(Vertex) * j + offsetof(Vertex, r)), p, 4);
        }
    }
    drain();
}
