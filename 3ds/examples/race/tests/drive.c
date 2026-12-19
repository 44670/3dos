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
    assert(repeat == (channel < 3 && !race.lap));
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
static void finish(void) {
    reset_race();
    bake_audio();
    while (race.lap < LAPS && race.ticks < 6000) {
        step_race(pilot(0), true, false, true);
        soundtrack(false);
        assert(race.rank >= 1 && race.rank <= PILOTS);
        for (int i = 0; i < PILOTS; i++) {
            const Craft *v = &race.craft[i];
            assert(isfinite(v->pose.yaw) && fabsf(v->side) <= 4.101f);
            assert(v->speed >= 0 && v->speed < 120 && v->charge >= 0 && v->charge <= 1);
        }
    }
    assert(race.lap == LAPS && race.ticks == race.splits[LAPS - 1]);
    assert(race.splits[0] && race.splits[0] < race.splits[1] && race.splits[1] < race.splits[2]);
    assert(voices[3] == 4 && voices[4] > 0 && voices[6] == LAPS * FALL_COUNT);
    assert(voices[7] == LAPS - 1 && voices[MUSIC_VOICE]);
    step_race(0, false, true, false);
    assert(race.ticks == race.splits[LAPS - 1]);
}
int main(void) {
    controls();
    finish();
    puts("Race controls, three laps and sound cues passed");
    return 0;
}
