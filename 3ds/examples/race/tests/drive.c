// SPDX-License-Identifier: GPL-3.0-only
// Native checks use the same track samples, input curve, simulation and score.
#include <assert.h>
#include <stdio.h>
#include "drive.h"

enum { D3_READY_AUDIO = 2 };
static unsigned voices[32];
static unsigned d3_3ds_status(void) {
    return D3_READY_AUDIO;
}
static void d3_audio_stop_all(void) {
}
static void d3_audio_volume(unsigned channel, int left, int right) {
    assert(channel < 32 && left >= 0 && left <= 255 && right >= 0 && right <= 255);
}
static bool d3_audio_play(unsigned channel, const int16_t *samples, unsigned count, unsigned rate,
                          int left, int right, bool repeat) {
    d3_audio_volume(channel, left, right);
    assert(count && !(count & 1) && ((uintptr_t)samples & 3) == 0);
    assert(rate >= 1024 && rate <= 48000);
    assert(repeat == ((channel < 3 && !race.lap) || channel == 20));
    voices[channel]++;
    return true;
}
#include "sound.h"

static void controls(void) {
    reset_race();
    assert(steering_axis(INT16_MIN) == -1 && steering_axis(INT16_MAX) == 1 &&
           steering_axis(0) == 0);
    for (int i = 0; i < GRID_TICKS; i++) {
        assert(lamps() == i / LIGHT_TICKS + 1);
        step_race(1, true, false, true);
        assert(race.craft[0].distance == grid_line && race.ticks == 0);
    }
    assert(lamps() == 4);
    race.paused = true;
    step_race(1, true, false, true);
    assert(race.ticks == 0 && race.craft[0].speed == 0);
    race.paused = false;
    for (int i = 0; i < 100; i++)
        step_race(1, true, false, false);
    assert(race.scrape.tick && race.craft[0].steer > .99f);
    for (int i = 0; i < 720; i++)
        step_race(0, true, false, false);
    assert(race.craft[0].steer == 0);
    assert(gap(1, COURSE - 1) == 2 && gap(COURSE - 1, 1) == -2);
    for (int i = 0; i < STEP; i++) {
        Track p = sample(i - 1), q = sample(COURSE + i - 1);
        assert(p.x == q.x && p.y == q.y && p.z == q.z);
    }
}
static float cross_water(float d, float lane, float boost) {
    reset_race();
    Craft *player = &race.craft[0];
    player->distance = d;
    player->speed = 83;
    player->side = lane;
    player->boost = boost;
    camera_at();
    fly(0, 0, true, false, false);
    return player->speed;
}
static void water(void) {
    assert(immersion(FLOOD_IN, 4) == 0 && immersion(FLOOD_OUT, 4) == 0);
    int middle = (FLOOD_IN + FLOOD_OUT) / 2;
    float lane = channel(middle);
    float outside = lane < 0 ? 4 : -4;
    assert(immersion(middle, outside) == 1);
    assert(immersion(middle, lane) < .2f);
    assert(immersion(middle, lane) == immersion(middle + COURSE, lane));
    assert(cross_water(middle, outside, 0) < cross_water(middle, lane, 0));
    assert(cross_water(middle, outside, 1) == cross_water(middle, lane, 1));
}
static void breakers(void) {
    // A motionless craft is struck even with no throttle. Half a cycle
    // later the same wave reaches the opposite pontoon from the other bank.
    unsigned sides = 0;
    for (unsigned t = 1; t <= SURF_FRAMES; t++) {
        Craft a = {.distance = 4120}, b = {.distance = COURSE + 4120};
        wave_force(&a, t);
        wave_force(&b, t + SURF_FRAMES / 2);
        assert(fabsf(a.water.load - b.water.load) < .001f);
        assert(fabsf(a.velocity + b.velocity) < .001f);
        assert(fabsf(a.water.spin + b.water.spin) < .001f);
        if (!a.water.hit)
            continue;
        assert(a.speed == 0 && a.velocity * a.water.bank_hit < 0);
        assert(a.water.spray > 0 && a.water.bank_hit == -b.water.bank_hit);
        sides |= a.water.bank_hit > 0 ? 2 : 1;
        Craft moving = {.distance = a.distance, .speed = 90};
        wave_force(&moving, t);
        assert(moving.speed < 90 && moving.water.spray > a.water.spray);
    }
    assert(sides == 3);
}
static void finish(void) {
    reset_race();
    bake_audio();
    int dives = 0, surfaces = 0;
    unsigned impacts[PILOTS] = {0};
    float lowest = 0;
    while (race.lap < LAPS && race.ticks < COURSE * LAPS) {
        bool underwater = submerged();
        step_race(pilot(0), true, false, true);
        if (underwater != submerged()) {
            assert(diving());
            if (underwater)
                surfaces++;
            else
                dives++;
        }
        if (race.y < lowest)
            lowest = race.y;
        soundtrack(false);
        assert(race.rank >= 1 && race.rank <= PILOTS);
        for (int i = 0; i < PILOTS; i++) {
            const Craft *v = &race.craft[i];
            assert(isfinite(v->pose.yaw) && fabsf(v->side) <= 4.101f);
            assert(v->speed >= 0 && v->speed < 120 && v->charge >= 0 && v->charge <= 1);
            if (v->water.hit && v->water.hit == race.ticks)
                impacts[i] |= 1u << (int)(v->distance / COURSE);
        }
    }
    assert(race.lap == LAPS && race.ticks == race.splits[LAPS - 1]);
    assert(dives == LAPS && surfaces == LAPS && lowest < -35);
    assert(race.splits[0] && race.splits[0] < race.splits[1] && race.splits[1] < race.splits[2]);
    assert(voices[3] == 4 && voices[4] > 0 && voices[6] == LAPS * FALL_COUNT);
    assert(voices[21] + voices[22] == BREAK_COUNT);
    assert(voices[23] + voices[24] == BREAK_COUNT);
    for (int i = 0; i < BREAK_COUNT; ++i) {
        int lap = breaches[i].lap - 1;
        assert(race.broken[i] > (lap ? race.splits[lap - 1] : 0));
        assert(race.broken[i] + IMPACT_FRAME < race.splits[lap]);
    }
    assert(voices[25] == LAPS * 2 && voices[26] == LAPS && voices[27] == LAPS && voices[28]);
    assert(voices[7] == LAPS - 1 && voices[MUSIC_VOICE]);
    for (int i = 0; i < PILOTS; i++)
        assert(impacts[i] == (1u << LAPS) - 1);
    step_race(0, false, true, false);
    assert(race.ticks == race.splits[LAPS - 1]);
    reset_race();
    for (int i = 0; i < BREAK_COUNT; ++i)
        assert(!race.broken[i]);
    for (int i = 0; i < PILOTS; i++)
        assert(!race.craft[i].water.hit && !race.craft[i].water.load);
}
int main(void) {
    controls();
    water();
    breakers();
    finish();
    puts("Race controls, cross-seas, water drag, three laps and sound cues passed");
    return 0;
}
