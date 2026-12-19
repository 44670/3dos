// SPDX-License-Identifier: GPL-3.0-only
// Tidelock's score and sound effects share a small bank of generated PCM.
#pragma once
#include <math.h>
#include <stdint.h>

enum Sound {
    IDLE,
    TURBINE,
    WIND,
    LAMP,
    BURST,
    SCRAPE,
    SPRAY,
    BELL,
    KICK,
    CLAP,
    HAT,
    BASS,
    GLASS,
    KEYS,
    SURF,
    CRACK,
    CRASH,
    BREACH,
    SONG,
    BUBBLE,
    SLAM,
    SOUNDS
};
enum { HZ = 16384, MUSIC_VOICE = 8, SURF_VOICE = 20, SIXTEENTH = 6 };
static const unsigned length[SOUNDS] = {HZ, HZ,     HZ,     HZ / 4, HZ / 2, HZ / 4, HZ / 2,
                                        HZ, HZ / 4, HZ / 4, HZ / 8, HZ / 4, HZ,     HZ / 2,
                                        HZ, HZ,     HZ,     HZ,     HZ,     HZ,     HZ};
_Alignas(32) static int16_t pcm[SOUNDS][HZ];
static float oscillator[1024];
static bool sound_ready, music = true;

static float wave(float cycles) {
    return oscillator[(int)(cycles * 1024) & 1023];
}
static float noise(void) {
    static uint32_t rng = 7691;
    rng = rng * 1664525u + 1013904223u;
    return (int16_t)(rng >> 16) / 32768.f;
}
static int16_t sample16(float x) {
    return (int16_t)clamp(x * 17920, -32767, 32767);
}
static void bake_audio(void) {
    sound_ready = (d3_3ds_status() & D3_READY_AUDIO) != 0;
    if (!sound_ready)
        return;
    for (int i = 0; i < 1024; i++)
        oscillator[i] = sinf(i * (6.28318531f / 1024));
    float low = 0, slow = 0, prev = 0;
    for (int i = 0; i < HZ; i++) {
        float t = i / (float)HZ, n = noise();
        low += .19f * (n - low);
        slow += .045f * (low - slow);
        float high = n - prev;
        prev = n;
        // Integer cycles make a seamless motor loop. The filtered wind
        // channel rises between the jets as the speed increases.
        pcm[IDLE][i] =
            sample16(.44f * wave(71 * t + .09f * wave(6 * t)) + .24f * wave(143 * t) + low * .29f);
        pcm[TURBINE][i] =
            sample16(.23f * wave(155 * t + .19f * wave(9 * t)) + .16f * wave(237 * t) +
                     .08f * wave(468 * t + .21f * wave(3 * t)) + .69f * slow);
        pcm[WIND][i] = sample16((1.4f * low + 1.43f * slow) * (.81f + .19f * wave(5 * t)));
        pcm[SURF][i] = sample16((1.8f * slow + .76f * low + .21f * high) *
                                (.88f + .14f * wave(7 * t) + .17f * wave(3 * t + low)));
        float decay = sq(1 - t);
        float fade = saturate(t * 310) * decay;
        // A short hull resonance under the impact, then water running aft.
        float thud = wave(52 * t + 1.52f * t / (.012f + t)) * falloff(5.8f * t);
        float wash = .32f + .73f * falloff(4 * (t - .21f));
        pcm[SLAM][i] = sample16(
            fade * (.76f * thud + 2.1f * slow + 1.65f * low + wash * (.38f * high + .46f * n)));
        pcm[BELL][i] =
            sample16(fade * (wave(768 * t) * .58f + wave(1152 * t) * .27f + wave(1923 * t) * .16f));
        pcm[GLASS][i] = sample16(
            saturate(t * 9) * decay *
            (wave(256 * t) * .47f + wave(258 * t) * .4f + wave(513 * t + .09f * wave(t)) * .12f));
        // A short tensile snap, then scattered high shards over a falling rumble.
        float snap =
            falloff(t * 11) + .69f * falloff((t - .105f) * 24) + .54f * falloff((t - .158f) * 32);
        float chime = wave(1273 * t + .026f * low) + .44f * wave(1840 * t) + .31f * wave(2424 * t);
        pcm[CRACK][i] =
            sample16(fade * (snap * (.53f * high + .34f * chime) + .22f * chime + 1.8f * slow));
        float body =
            wave(45 * t + 2.2f * (1 - 1 / (1 + 54 * t))) + .49f * wave(96 * t + .25f * slow);
        pcm[CRASH][i] =
            sample16(fade * (.51f * body + 2.02f * slow + .79f * low + (.32f - .2f * t) * high));
        // The low glissando is played again across the other speaker.
        float phrase = 231 * t + 39 * t * t - 14 * wave(.77f * t) + .14f * wave(6 * t);
        float envelope = saturate(t * 5) * saturate((1 - t) * 2);
        pcm[SONG][i] = sample16(envelope * (.55f * wave(phrase) + .18f * wave(2 * phrase) +
                                            .077f * wave(3 * phrase + .29f)));
        pcm[BREACH][i] = sample16(fade * (1.9f * slow + 1.37f * low + .34f * high +
                                          .47f * wave(48 * t + 1.9f * wave(.47f * t))));
        float gurgle = 0;
        for (int k = 0; k < 8; k++) {
            float u = t - k * .108f;
            if (u >= 0 && u < .122f)
                gurgle += saturate(230 * u) * sq(1 - 8 * u) *
                          wave((417 + 137 * (k % 5)) * u + 580 * u * u);
        }
        pcm[BUBBLE][i] = sample16(.73f * gurgle + .64f * slow * fade);
        if (i < HZ / 2) {
            float edge = saturate(t * 54) * sq(1 - 2 * t);
            pcm[BURST][i] =
                sample16(edge * (.45f * wave(114 * t + 428 * t * t) + 1.6f * low + .21f * n));
            pcm[SPRAY][i] = sample16(edge * (1.85f * slow + .36f * high + .87f * low));
            pcm[KEYS][i] = sample16(edge * (.74f * wave(512 * t + .14f * edge * wave(1024 * t)) +
                                            .27f * wave(515 * t)));
        }
        if (i < HZ / 4) {
            float sharp = sq(1 - 4 * t);
            pcm[LAMP][i] = sample16(saturate(t * 200) * sharp *
                                    (.72f * wave(640 * t) + .18f * wave(1280 * t)));
            pcm[SCRAPE][i] =
                sample16(sharp * (.9f * n + .45f * wave(108 * t + .24f * low) + .76f * slow));
            pcm[KICK][i] = sample16(
                sharp * (1.13f * wave(53 * t + 1.9f * (1 - 1 / (1 + 97 * t))) + .11f * n * sharp));
            float snap = 1 + falloff((t - .017f) * 111) + falloff((t - .033f) * 107);
            pcm[CLAP][i] = sample16(sharp * (.58f * (n - low) * snap + .31f * wave(196 * t)));
            pcm[BASS][i] = sample16(saturate(t * 230) * sharp *
                                    (.79f * wave(64 * t + .11f * sharp * wave(64 * t)) +
                                     .29f * wave(128 * t) + .18f * wave(192 * t)));
        }
        if (i < HZ / 8)
            pcm[HAT][i] = sample16(.47f * high * sq(1 - 8 * t) * sq(1 - 8 * t));
    }
}
static void play(int channel, enum Sound clip, unsigned rate, int volume, int pan) {
    int l = volume * (256 - pan) >> 8, r = volume * (256 + pan) >> 8;
    (void)d3_audio_play(channel, pcm[clip], length[clip], rate, l, r, clip <= WIND || clip == SURF);
}
// A 16th lasts six display ticks. CSND transposes each voice in hardware.
static unsigned pitch(int key) {
    static const unsigned rates[] = {16744, 17740, 18795, 19912, 21096, 22351,
                                     23680, 25088, 26580, 28160, 29835, 31609};
    // The score spans two octaves below middle C through F above the octave.
    unsigned n = (unsigned)(key + 24);
    return (rates[n % 12] << (n / 12)) >> 2;
}
static void score(unsigned beat) {
    static const int8_t harmony[][4] = {{0, 3, 7, 10},  {-4, 3, 7, 12}, {3, -2, 7, 10},
                                        {-2, 0, 5, 10}, {5, 0, 3, 8},   {-4, 0, 7, 12},
                                        {0, 3, 7, 10},  {-5, 2, 5, 10}};
    static const uint8_t arpeggio[] = {1, 2, 3, 2, 1, 3, 2, 3};
    unsigned bar = (beat >> 4) & 31, step = beat & 15;
    const int8_t *notes = harmony[bar & 7];
    if (submerged()) {
        if (!(step & 3))
            play(12 + (step >> 2), GLASS, pitch(notes[step >> 2] - 12), 49, step & 4 ? -83 : 83);
        if (step == 0 || step == 10)
            play(11, BASS, pitch(notes[0] - 5), 60, 0);
        return;
    }
    bool breakbeat = bar >= 20 && bar < 24;
    if (!step) {
        for (int i = 1; i < 4; i++)
            play(11 + i, GLASS, pitch(notes[i] - 12), 37, (i - 2) * 91);
    }
    if (!breakbeat && !(step & 3))
        play(8, KICK, HZ, 114, 0);
    if (!breakbeat && (step & 7) == 4)
        play(9, CLAP, HZ, 59, 0);
    if ((step & 3) == 2 || (bar >= 4 && (step == 7 || step == 15)))
        play(10, HAT, HZ, step & 1 ? 18 : 40, step & 4 ? -68 : 68);
    if (!breakbeat && ((0x4d4d >> step) & 1))
        play(11, BASS, pitch(notes[0] + (step == 11 ? 12 : 0)), 94, 0);
    if (bar >= 2 && !(step & 1)) {
        int key = notes[arpeggio[(step / 2 + bar / 2) & 7]];
        if ((bar & 8) && step >= 8)
            key -= 12;
        play(15 + ((step >> 1) & 3), KEYS, pitch(key), step % 4 ? 30 : 39, step & 4 ? -89 : 89);
    }
    if ((bar & 3) == 3 && step == 14)
        play(19, BELL, pitch(notes[1] - 5), 33, 43);
}
static void soundtrack(bool hold) {
    static bool active;
    static float boost, bump;
    if (!sound_ready)
        return;
    if (hold || race.paused || race.lap == LAPS) {
        if (active) {
            d3_audio_stop_all();
            if (race.lap == LAPS)
                for (int i = 0; i < 3; i++)
                    play(i, BELL, pitch(i == 0 ? -12 : i == 1 ? -5 : 4), 79, (i - 1) * 67);
            active = false;
        }
        return;
    }
    if (!active || race.countdown == GRID_TICKS - 1) {
        d3_audio_stop_all();
        for (int i = IDLE; i <= WIND; i++)
            play(i, i, HZ, 0, 0);
        play(SURF_VOICE, SURF, HZ, 0, 0);
        active = true;
        boost = bump = 0;
    }
    const Craft *p = &race.craft[0];
    float speed = saturate(p->speed / 99);
    int wind = 8 + speed * speed * 42 + 42 * p->boost;
    float depth = diving() ? saturate(-race.y * .07f) : 0;
    wind *= 1 - .94f * depth;
    int turn = wind * p->steer * .33f;
    int idle = 59 - 42 * speed;
    int drive = (18 + speed * 46) * (1 - .58f * depth);
    d3_audio_volume(IDLE, idle, idle);
    d3_audio_volume(TURBINE, drive, drive);
    d3_audio_volume(WIND, wind + turn, wind - turn);
    int water = (32 + 98 * p->immersion) * saturate(p->immersion * 8) * speed;
    if (diving())
        water = (int)(29 * speed * depth + 85 * falloff(p->pose.y / 7));
    float along = lap_distance();
    int pan = water * p->steer * .48f;
    if (along > REEF_IN && along < REEF_OUT) {
        int bank;
        Breaker b = nearest_front(along, race.ticks, &bank);
        float wall = saturate((along - REEF_IN) / 83) * saturate((REEF_OUT - along) / 92);
        float swell = falloff((b.age + 11) / 51);
        // Leave headroom for the transient when both water voices peak.
        float hit = p->water.hit ? falloff((race.ticks - p->water.hit) / 18.f) : 0;
        water = (int)(wall * (32 + 59 * swell + 14 * p->boost) * (1 - .68f * hit));
        pan = (int)(water * bank * swell * clamp(-b.age * .038f, -.47f, .60f));
        for (int i = 0; i < PILOTS; ++i) {
            const Craft *v = race.craft + i;
            if (!race.ticks || v->water.hit != race.ticks)
                continue;
            float range = gap(v->distance, p->distance);
            if (!i)
                play(29, SLAM, HZ, 77 + 22 * speed, v->water.bank_hit * 72);
            else if (fabsf(range) < 42)
                play(30 + (i & 1), SLAM, HZ + i * 912, 38 * falloff(range / 42),
                     (v->side - p->side) * 14);
        }
    }
    d3_audio_volume(SURF_VOICE, water - pan, water + pan);
    if (race.countdown % LIGHT_TICKS == LIGHT_TICKS - 1)
        play(3, LAMP, HZ, 147, 0);
    if (race.countdown)
        return;
    if (!race.ticks)
        play(3, BELL, HZ * 3 / 2, 134, 0);
    if (p->boost > boost + .03f)
        play(4, BURST, HZ, 102, 0);
    if (p->bump > bump)
        play(5, SCRAPE, HZ, 116, (int)(p->side * 24));
    for (int i = 0; i < FALL_COUNT; i++)
        if (race.ticks && race.hit[i][0].tick == race.ticks)
            play(6, SPRAY, HZ, 128, 0);
    for (int k = 0; k < BREAK_COUNT; k++) {
        if (!race.broken[k])
            continue;
        unsigned age = race.ticks - race.broken[k];
        int side = breaches[k].side;
        if (age == 0)
            play(21 + (side > 0), CRACK, HZ - 640 + (k % 4) * 460, 77, side * 87);
        if (age == IMPACT_FRAME) {
            float offset = side * 5.6f - p->side;
            int gain = 132 - (int)(fabsf(offset) * 3);
            int pan = (int)clamp(offset * 16, -117, 117);
            play(23 + (k & 1), CRASH, HZ - 900 + (k % 3) * 460, gain, pan);
        }
    }
    float d = lap_distance(), before = d - p->speed * dt;
    if ((before < DIVE_IN && d >= DIVE_IN) || (before < DIVE_OUT && d >= DIVE_OUT))
        play(25, BREACH, d < 3300 ? HZ : HZ + 3400, 146, 0);
    if (before < 3080 && d >= 3080)
        play(26, SONG, HZ * 3 / 5, 91, -58);
    if (before < 3226 && d >= 3226)
        play(27, SONG, HZ / 2, 78, 75);
    if (submerged() && !(race.ticks % 48))
        play(28, BUBBLE, HZ + (race.ticks % 5) * 1724, 32, race.ticks & 64 ? 97 : -97);
    if (music && d > 2070 && d < 2550 && !(race.ticks % 24))
        play(29 + (race.ticks / 24) % 3, GLASS, pitch(7 + (race.ticks % 7)), 53,
             race.ticks & 32 ? 106 : -106);
    if (race.lap && race.ticks == race.splits[race.lap - 1])
        play(7, BELL, HZ, 119, 0);
    boost = p->boost;
    bump = p->bump;
    if (music && race.ticks % SIXTEENTH == 0)
        score(race.ticks / SIXTEENTH);
}
