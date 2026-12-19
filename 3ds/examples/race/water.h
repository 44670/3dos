// SPDX-License-Identifier: GPL-3.0-only
// Bake a loop of refracted sunlight into the last MiB of VRAM bank A.
#pragma once
#include "batch.h"

enum { CAUSTICS = 32, TEXELS = 128 * 128 };
#define REPEAT_XY (6u | GPU_TEXTURE_WRAP_S(GPU_REPEAT) | GPU_TEXTURE_WRAP_T(GPU_REPEAT))
static Texture sunlight = {0x18200000, 128, 128, REPEAT_XY, GPU_RGBA4};
static const Texture ice = {0x18080000, 128, 128, REPEAT_XY, GPU_RGBA4};
static _Alignas(32) u16 wave_tex[TEXELS];
static int field[128];
static int phase(int i) {
    return field[i & 127];
}
static u32 hash_wave(u32 seed) {
    seed ^= seed >> 16;
    seed *= 0x7feb352du;
    seed ^= seed >> 15;
    return seed;
}

static void bake_mist(void) {
    for (int y = 0; y < 128; y++)
        for (int x = 0; x < 128; x++) {
            int u = x + ((phase(y + 2 * x) + phase(2 * y + 3 * x)) >> 5);
            int band = hash_wave(u & 127) & 15;
            int gleam = phase(7 * u + 2 * y) + phase(13 * u - y) + phase(y * 4 - u);
            int a = clamp(2 + (band >> 1) + (gleam >> 5), 0, 15);
            wave_tex[tile_offset(x, y, 128)] = ((6 + (band >> 1)) << 12) | 0x0ef0 | a;
        }
    memcpy((void *)ice.address, wave_tex, sizeof(wave_tex));
}
static void bake_caustics(void) {
    static _Alignas(32) u16 focus[TEXELS];
    for (int i = 0; i < 128; i++)
        field[i] = nearest(63 * sinf(i * (6.28318531f / 128)));
    bake_mist();
    for (int f = 0; f < CAUSTICS; f++) {
        // Refract a regular lattice of rays with three crossing wave trains.
        // Deposit each ray bilinearly in a periodic 128 x 128 intensity map.
        int t = f * 4;
        memset(focus, 0, sizeof(focus));
        for (int y = 0; y < 128; y++)
            for (int x = 0; x < 128; x++) {
                int a = phase(4 * x + y + t);
                int b = phase(3 * y - x - 2 * t);
                int c = phase(5 * x - 6 * y + t);
                unsigned u = (x * 16 + a - b / 3 + c / 3 + phase(2 * x + 3 * y - t) / 2) & 2047;
                unsigned v = (y * 16 + b + a / 4 - c / 3 + phase(3 * x + 2 * y + t) / 2) & 2047;
                unsigned l = u >> 4, r = (l + 1) & 127;
                unsigned top = (v >> 4) * 128, bottom = (top + 128) & (TEXELS - 1);
                u &= 15;
                v &= 15;
                focus[top + l] += (16 - u) * (16 - v);
                focus[top + r] += u * (16 - v);
                focus[bottom + l] += (16 - u) * v;
                focus[bottom + r] += u * v;
            }
        for (unsigned y = 0; y < 128; y++)
            for (unsigned x = 0; x < 128; x++) {
                int n = focus[y * 128 + x];
                int a = n < 344 ? 0 : (n > 1304 ? 15 : (n - 344) / 64);
                wave_tex[tile_offset(x, y, 128)] = 0xaff0 | a;
            }
        memcpy((void *)(sunlight.address + f * sizeof(wave_tex)), wave_tex, sizeof(wave_tex));
    }
    drain();
}

// Lock the light pattern to world space. A low-opacity second sheet adds
// high-frequency detail without reading back the water render target.
static _Alignas(32) Vertex glints[4];
static Mesh glitter;
BATCH(sunpath, 64);

static void water_glow(float x, float z, float ux, float uz, float w, float h, u32 color) {
    Vertex *v = reserve_quad(&sunpath);
    for (int i = 0; i < 4; i++) {
        float a = i == 0 || i == 3 ? -w : w, b = i < 2 ? h : -h;
        v[i] = point(q5(x + ux * a - uz * b), 10, q5(z + uz * a + ux * b), color,
                     a < 0 ? 2064 : 4080, b > 0 ? 4064 : 32);
    }
}
// Project a virtual light below the water onto the surface. Stretch the
// footprint with the grazing angle and break it up into short glints.
static void reflected_light(void) {
    glitter.count = 0;
    float distance = gap(race.craft[0].distance, PORT_CENTER);
    if (distance < -310 || distance > 18)
        return;
    Track a = sample(PORT_CENTER);
    float dx = a.x + PORT_SIDE * a.c - race.x, dz = a.z - PORT_SIDE * a.s - race.z;
    float r = sqrtf(dx * dx + dz * dz);
    float ux = dz / r, uz = -dx / r;
    float t = race.y / (race.y + PORT_HEIGHT);
    float x = race.x + dx * t, z = race.z + dz * t;
    float size = .72f + t * r;
    sunpath.used = 0;
    water_glow(x, z, ux, uz, 7.1f, size * .94f, 0xff4004be);
    for (int i = 0; i < 51; i++) {
        u32 seed = hash_wave(730 + i);
        float off = (i - 25) * size * .025f;
        float swing = ((int)(seed & 255) - 128) * .012f;
        float shine =
            falloff(off / (size * .68f)) * (.68f + .0045f * phase((race.ticks >> 1) + i * 5));
        water_glow(x + ux * swing - uz * off, z + uz * swing + ux * off, ux, uz,
                   1 + ((seed >> 8) & 255) * .012f, size * .027f, 0xff971300 | sat8(shine * 229));
    }
    glitter = seal(&sunpath);
}
static void water_detail(void) {
    reflected_light();
    float wx = water_offset(race.x), wz = water_offset(race.z);
    for (unsigned i = 0; i < 4; i++) {
        int x = (i == 0 || i == 3) ? -45 : 45, z = i < 2 ? -45 : 45;
        glints[i] = point(q5(x + wx), 9, q5(z + wz), 0xb7fcff77, nearest((x + wx) * 128),
                          nearest((z + wz) * 128));
    }
    publish(glints, sizeof(glints));
    sunlight.address = 0x18200000 + ((race.ticks >> 1) & (CAUSTICS - 1)) * sizeof(wave_tex);
}
