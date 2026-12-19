// SPDX-License-Identifier: GPL-3.0-only
// Ribbon wakes follow the actual flight path, including banking and contact.
#pragma once
#include "batch.h"

enum { TRAIL = 8 };
typedef struct {
    float x, y, z, ground, ux, uz;
} Nozzle;
static Nozzle history[PILOTS][2][TRAIL];
static unsigned remembered, oldest;
static Mesh wakes;
BATCH(wake_mesh, 320);

static void record_wakes(void) {
    if (race.ticks == remembered)
        return;
    if (race.ticks != remembered + 1)
        oldest = race.ticks;
    remembered = race.ticks;
    for (int i = 0; i < PILOTS; i++) {
        const Craft *c = &race.craft[i];
        Pose p = c->pose;
        float ux = cosf(p.yaw), uz = -sinf(p.yaw);
        for (int j = 0; j < 2; j++) {
            float dx = (j ? 1 : -1) * (i ? 1.1f : 1.37f), dz = i ? -1.54f : -2.26f;
            float y = p.y + dx * (p.bank - .235f * c->steer) + dz * p.pitch;
            history[i][j][race.ticks % TRAIL] = (Nozzle){p.x + ux * dx - uz * dz,
                                                         y,
                                                         p.z + uz * dx + ux * dz,
                                                         p.road + dx * p.bank + dz * p.pitch + .19f,
                                                         ux,
                                                         uz};
        }
    }
}
static void filament(Nozzle a, Nozzle b, float width, bool surface, u32 c, u32 d) {
    Vertex *q = reserve_quad(&wake_mesh);
    int h = q5(surface ? a.ground : a.y), k = q5(surface ? b.ground : b.y);
    q[0] = point(q5(a.x - a.ux * width), h, q5(a.z - a.uz * width), c, 0, 0);
    q[1] = point(q5(a.x + a.ux * width), h, q5(a.z + a.uz * width), c, 0, 0);
    q[2] = point(q5(b.x + b.ux * width), k, q5(b.z + b.uz * width), d, 0, 0);
    q[3] = point(q5(b.x - b.ux * width), k, q5(b.z - b.uz * width), d, 0, 0);
}
static void update_trails(void) {
    static const u32 glow[] = {0x25dfff, 0xff722a, 0xb15aff, 0x22ffc1, 0xff2954};
    record_wakes();
    wake_mesh.used = 0;
    const Craft *player = &race.craft[0];
    for (int i = 0; i < PILOTS; i++) {
        const Craft *v = &race.craft[i];
        float lead = gap(v->distance, player->distance);
        if (lead < -2.7f || lead > 85 || v->speed < 7)
            continue;
        float power = saturate(v->speed / 72.f) * (.66f + .34f * v->boost);
        for (int j = 0; j < 2; j++) {
            Nozzle a = history[i][j][race.ticks % TRAIL];
            for (unsigned k = 1; k < TRAIL && k <= race.ticks - oldest; k++) {
                Nozzle b = history[i][j][(race.ticks - k) % TRAIL];
                float head = sq(1 - (k - 1) / 7.f) * power, tail = sq(1 - k / 7.f) * power;
                filament(a, b, .18f, false, rgba(glow[i], head * 139), rgba(glow[i], tail * 139));
                filament(a, b, .048f, false, rgba(0xdeffff, head * 204), rgba(glow[i], tail * 192));
                if (i)
                    filament(a, b, .24f, true, rgba(glow[i], head * 80), rgba(glow[i], tail * 80));
                a = b;
                if (!i && k >= 3)
                    break;
            }
        }
    }
    wakes = seal(&wake_mesh);
}
