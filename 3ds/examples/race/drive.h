// SPDX-License-Identifier: GPL-3.0-only
// One fixed simulation tick feeds the two eyes, the mirror and the audio mix.
#pragma once
#include <math.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    float x, y, z, s, c, slope;
} Track;
#include "path.h"

enum { SECTORS = COURSE / 128, TILES = COURSE / 16 };
enum { PILOTS = 5, LAPS = 3, LIGHT_TICKS = 60, GRID_TICKS = 3 * LIGHT_TICKS };
static const float dt = .016720f;
static const float grid_line = 8.f;
typedef struct {
    float x, y, z, yaw, pitch, bank, road;
} Pose;
typedef struct {
    float bank, spin, heave, rise, yaw, load, spray;
    float contact_x, contact_z;
    unsigned hit;
    int bank_hit;
} Motion;
typedef struct {
    float distance, speed, side, velocity, steer, boost, charge, bump, immersion;
    Pose pose;
    Motion water;
} Craft;
typedef struct {
    unsigned tick;
    float side, speed;
} Impact;
typedef struct {
    Craft craft[PILOTS];
    Impact hit[FALL_COUNT][PILOTS];
    unsigned broken[BREAK_COUNT];
    Impact scrape;
    float scrape_at;
    float x, y, z, yaw, dy, clock, roll;
    int zone, chunk, rank, countdown, lap;
    unsigned ticks, splits[LAPS];
    bool drafting, paused;
} Race;
static Race race;

static float clamp(float v, float l, float h) {
    return v < l ? l : v > h ? h : v;
}
static float mixf(float a, float b, float t) {
    return a + (b - a) * t;
}
static float saturate(float x) {
    return clamp(x, 0, 1);
}
static float sq(float x) {
    return x * x;
}
static float falloff(float x) {
    return sq(saturate(1 - x * x));
}
static float gap(float d, float center) {
    float x = d - center;
    return x - COURSE * floorf((x + COURSE * .5f) / COURSE);
}

static unsigned wrap_index(int value, int count) {
    int slot = value % count;
    return slot < 0 ? slot + count : slot;
}
static float lap_distance(void) {
    return race.craft[0].distance - race.lap * COURSE;
}
static bool diving(void) {
    float d = lap_distance();
    return d > DIVE_IN - 74 && d < DIVE_OUT + 74;
}
static bool submerged(void) {
    return diving() && race.y < 0;
}
// The pale sandbar connects the submerged boost pads. Follow its crest
// for less drag or spend a boost to skim across the deeper outside line.
static float channel(float d) {
    float pad = (d - 23) / 128;
    int i = (int)pad;
    float t = pad - i;
    return mixf(pad_lane[i % SECTORS], pad_lane[(i + 1) % SECTORS], sq(t) * (3 - 2 * t));
}
static float immersion(float d, float x) {
    d -= COURSE * floorf(d / COURSE);
    if (d <= FLOOD_IN || d >= FLOOD_OUT)
        return 0;
    float ramp = saturate((d - FLOOD_IN) / 17) * saturate((FLOOD_OUT - d) / 30);
    return ramp * (1 - .83f * falloff((x - channel(d)) / 3.15f));
}
static Track sample(float d) {
    int i = (int)floorf(d / STEP);
    float t = d / STEP - i;
    unsigned index = wrap_index(i, COURSE / STEP);
    const Track *a = &path[index], *b = &path[(index + 1) % (COURSE / STEP)];
    return (Track){mixf(a->x, b->x, t), mixf(a->y, b->y, t), mixf(a->z, b->z, t),
                   mixf(a->s, b->s, t), mixf(a->c, b->c, t), mixf(a->slope, b->slope, t)};
}
#include "surge.h"

static Pose boat(float d, float x, float turn, float bob) {
    Track a = sample(d), b = sample(d - 3), c = sample(d + 3);
    float surface = a.y + x * a.slope;
    return (Pose){a.x + a.c * x,   surface + .83f + .050f * sinf(bob),
                  a.z - a.s * x,   atan2f(a.s, a.c) + .12f * turn,
                  (c.y - b.y) / 6, a.slope,
                  surface};
}
static void camera_at(void) {
    for (int i = 0; i < PILOTS; i++) {
        Craft *v = &race.craft[i];
        v->pose = boat(v->distance, v->side, v->steer, 5 * race.clock + i * 2.1f);
        v->pose.bank += v->water.bank;
        v->pose.y += v->water.heave;
        v->pose.yaw += v->water.yaw;
        v->immersion = immersion(v->distance, v->side);
        v->pose.y += v->immersion * (.14f + .046f * sinf(18 * race.clock + i));
    }
    const Craft *v = &race.craft[0];
    float d = v->distance;
    Pose p = v->pose;
    Track a = sample(d), b = sample(d + 13);
    float aim = atan2f(b.x - a.x, b.z - a.z);
    float cam = aim - .015f + .066f * v->steer;
    float back = 8.31f + v->boost * .55f;
    race.x = p.x - back * sinf(cam) - v->steer * .42f;
    race.z = p.z - back * cosf(cam);
    race.y = p.road + 3.86f - 7.4f * p.pitch;
    race.yaw = cam;
    race.dy = .2125f - 1.54f * p.pitch;
    race.roll = .056f * v->steer - .21f * p.bank + .031f * sq(v->bump) * sinf(91 * race.clock);
    race.zone = wrap_index((int)floorf((d - 32) / 128), SECTORS);
    race.chunk = wrap_index((int)floorf((d - 12) / 16), TILES);
}
static void reset_race(void) {
    race = (Race){.countdown = GRID_TICKS, .rank = PILOTS};
    for (int i = 0; i < PILOTS; i++) {
        race.craft[i] = (Craft){.distance = grid_line + 7.5f * i,
                                .side = i == 0  ? 0
                                        : i & 1 ? -2.55f
                                                : 2.55f,
                                .charge = .28f};
    }
    camera_at();
}

// The first 3 s are the starting sequence. Each red lens lights for one
// additional second. Green coincides with the first live simulation tick.
static int lamps(void) {
    if (race.countdown > 0)
        return 1 + (GRID_TICKS - race.countdown) / LIGHT_TICKS;
    return race.ticks < 45 ? 4 : 0;
}
static float steering_axis(int16_t raw) {
    float f = raw / 32768.f;
    float x = saturate((fabsf(f) - .10f) / .84f);
    return copysignf(x * (.56f + .44f * x), f);
}
static float pilot(int i) {
    const Craft *v = &race.craft[i];
    // Start setting up for a pad ahead of the bend. Each racer favors a
    // different line and gives space to traffic on the approach.
    int next = (int)(v->distance + 97) / 128;
    float pad = pad_lane[next % SECTORS];
    float own = (i & 1 ? -2.64f : 2.64f) + .62f * sinf(.78f * race.clock + i);
    float pull = falloff((v->distance - next * 128 - 24) / 77);
    float target = mixf(own, pad, (i == 0 ? 1.f : .98f - .075f * i) * pull);
    if (v->immersion > 0)
        target = mixf(target, channel(v->distance + 14), 1 - i * .17f);
    for (int j = 0; j < PILOTS; j++) {
        if (j == i)
            continue;
        const Craft *other = &race.craft[j];
        float lead = gap(other->distance, v->distance);
        if (lead > 0 && lead < 9 && fabsf(other->side - target) < 2.85f)
            target = other->side > 0 ? -2.5f : 2.5f;
    }
    return clamp((target - v->side) * .40f - .050f * v->velocity, -1, 1);
}
static void fly(int i, float input, bool accel, bool brake, bool fire) {
    Craft *v = &race.craft[i];
    v->steer += dt * 11 * (input - v->steer);
    if (input == 0 && fabsf(v->steer) < 1e-6f)
        v->steer = 0;
    Track here = sample(v->distance), ahead = sample(v->distance + 10);
    // Signed curvature times speed squared gives the outside acceleration.
    float bend = (ahead.s * here.c - ahead.c * here.s) * .10f;
    float outward = clamp(bend * sq(v->speed), -89, 89);
    wave_force(v, race.ticks);
    v->velocity += dt * ((v->steer * 15.f - v->velocity) * 8 - .34f * outward -
                         7.5f * v->side * (1 - fabsf(v->steer)));
    v->side += v->velocity * dt;
    v->boost = saturate(v->boost - .98f * dt);
    v->bump = saturate(v->bump - 3.7f * dt);
    if (fabsf(v->side) > 4.10f) {
        v->side = clamp(v->side, -4.1f, 4.1f);
        if (v->bump < .05f) {
            if (!i) {
                race.scrape = (Impact){race.ticks, v->side, v->speed};
                race.scrape_at = v->distance;
            }
            v->speed *= .82f;
            v->bump = 1;
            v->boost = 0;
        }
        v->velocity = -copysignf(4.4f, v->side);
    }
    // The two quicker opponents use the same charge and cooldown as the
    // player. Save their next burst when they have a clear lead.
    float lead = v->distance - race.craft[0].distance;
    if (i == 1 || i == 2)
        fire = lead < 9;
    if (fire && v->charge >= .5f && v->boost < .1f && !brake) {
        v->charge -= .5f;
        v->boost = 1;
    }
    float target = brake ? 18 : (accel ? 83 : 70);
    if (i > 0) {
        target = 81.5f - i * 1.50f + 4.2f * sinf(race.clock * .68f + i * 1.7f) -
                 clamp((lead - 8) * (lead < 0 ? .30f : .21f), i <= 2 ? -17 : -8, 18);
    }
    if (!brake)
        target += 30 * v->boost - 10 * v->immersion * saturate(1 - 3 * v->boost);
    v->speed += clamp((target - v->speed) * 3, -80, 55 + 44 * v->boost) * dt;
    float old = v->distance;
    v->distance += v->speed * dt;
    for (int k = 0; k < FALL_COUNT; k++) {
        float delta = gap(v->distance + 2, falls[k]);
        if (delta >= 0 && delta < v->distance - old)
            race.hit[k][i] = (Impact){race.ticks, v->side, v->speed};
    }
    int sec = (int)v->distance / 128;
    if (old < sec * 128 + 23 && v->distance >= sec * 128 + 23 &&
        fabsf(pad_lane[sec % SECTORS] - v->side) < 1.88f) {
        v->boost = 1;
        v->charge = saturate(v->charge + .23f);
    }
}
static void traffic(void) {
    race.drafting = false;
    race.rank = 1;
    Craft *player = &race.craft[0];
    for (int i = 1; i < PILOTS; i++) {
        const Craft *v = &race.craft[i];
        if (v->distance > player->distance)
            race.rank++;
        float d = gap(v->distance, player->distance);
        if (d > 3.8f && d < 19 && fabsf(player->side - v->side) < 1.6f)
            race.drafting = true;
    }
    if (race.drafting)
        player->charge = saturate(player->charge + dt * .32f);
    // Resolve contact in track coordinates, including traffic across the lap seam.
    for (int i = 0; i < PILOTS; i++)
        for (int j = i + 1; j < PILOTS; j++) {
            Craft *a = &race.craft[i], *b = &race.craft[j];
            float dz = gap(b->distance, a->distance), dx = b->side - a->side;
            if (fabsf(dz) >= 3.8f || fabsf(dx) >= 3.1f)
                continue;
            if (fabsf(dx) > .8f && fabsf(dx) > fabsf(dz) - .30f) {
                float shift = copysignf(.5f * (3.1f - fabsf(dx)), dx);
                a->side = clamp(a->side - shift, -4.1f, 4.1f);
                b->side = clamp(b->side + shift, -4.1f, 4.1f);
                a->velocity -= shift * 4;
                b->velocity += shift * 4;
            } else {
                Craft *leader = dz > 0 ? b : a, *chaser = dz > 0 ? a : b;
                if (chaser->speed > leader->speed) {
                    float impulse = .65f * (chaser->speed - leader->speed);
                    chaser->speed -= impulse;
                    leader->speed += impulse;
                    if (impulse > 4)
                        chaser->bump = .72f;
                }
            }
        }
}
// Each roof panel releases once. Start the fall about a second before
// impact, closer to the cockpit at low speed. The event clock pauses with play.
enum { IMPACT_FRAME = 65, ICE_STEPS = 118 };
static void break_roof(void) {
    const Craft *player = &race.craft[0];
    float d = player->distance - race.lap * COURSE;
    if (d < FLOOD_IN - 160 || d >= FLOOD_OUT)
        return;
    float lead = clamp(player->speed * 1.41f, 29, 146);
    for (int k = 0; k < BREAK_COUNT; k++) {
        float ahead = breaches[k].along - d;
        if (!race.broken[k] && breaches[k].lap == race.lap + 1 && ahead > 0 && ahead <= lead)
            race.broken[k] = race.ticks;
    }
}
static void step_race(float input, bool accel, bool brake, bool fire) {
    if (race.paused || race.lap == LAPS)
        return;
    race.clock += dt;
    if (race.countdown > 0) {
        --race.countdown;
    } else {
        race.ticks++;
        fly(0, input, accel, brake, fire);
        for (int i = 1; i < PILOTS; i++)
            fly(i, pilot(i), true, false, false);
        traffic();
        break_roof();
        if (race.craft[0].distance >= grid_line + COURSE * (race.lap + 1)) {
            race.splits[race.lap++] = race.ticks;
        }
    }
    camera_at();
}
