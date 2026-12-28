// SPDX-License-Identifier: GPL-3.0-only
// USB-only timing probe. Silent PCM, no SD access and no brightness changes.
#include <3dos.h>
#include <stdio.h>

enum { FRAMES = 24, NOTES = 128, SAMPLES = 60800 };
static _Alignas(32) int16_t bank[SAMPLES];

static bool notes(bool published) {
    uint32_t start = d3_time_us();
    for (unsigned i = 0; i < NOTES; ++i) {
        unsigned voice = 8 + i % 4;
        bool ok = published ? d3_3ds_audio_play_static(voice, bank, SAMPLES, 16000, 0, 0, false)
                            : d3_audio_play(voice, bank, SAMPLES, 16000, 0, 0, false);
        if (!ok)
            return false;
    }
    uint32_t elapsed = d3_time_us() - start;
    d3_audio_stop_all();
    printf("%u silent notes, %s: %lu us\n", NOTES, published ? "static" : "ordinary", elapsed);
    return true;
}

static bool copy_frame(void) {
    const d3_color top = D3_RGB(12, 30, 48);
    const d3_color bottom = D3_RGB(20, 44, 56);
    d3_3ds_begin_frame(top, bottom);
    if (!d3_present())
        return false;
    d3_3ds_begin_frame(0, 0);
    uint32_t start = d3_time_us();
    if (!d3_3ds_copy_front_to_back())
        return false;
    uint32_t elapsed = d3_time_us() - start;
    for (unsigned screen = D3_TOP; screen <= D3_BOTTOM; ++screen) {
        d3_color *pixels = d3_framebuffer(screen);
        unsigned count = d3_screen_width(screen) * D3_HEIGHT;
        if (!pixels || !count)
            return false;
        for (unsigned i = 0; i < count; ++i)
            if (pixels[i] != (screen == D3_TOP ? top : bottom))
                return false;
    }
    printf("Copied %lu-column CPU frame in %lu us\n", d3_screen_width(D3_TOP), elapsed);
    return true;
}

static bool frames(unsigned interval, bool async, unsigned work) {
    if (!d3_3ds_set_swap_interval(interval) || !d3_present())
        return false;
    uint32_t worst = 0, missed = 0, start = d3_time_us(), last = start;
    for (unsigned i = 0; i < FRAMES; ++i) {
        (void)d3_process_events_and_scan_input();
        while (d3_time_us() - last < work) {}
        if (async) {
            while (!d3_3ds_present_due())
                if (d3_time_us() - last > 50000)
                    return false;
            if (!d3_3ds_present_async(NULL, NULL, NULL))
                return false;
            while (!d3_3ds_present_ready())
                if (d3_time_us() - last > 60000)
                    return false;
        } else if (!d3_present()) {
            return false;
        }
        uint32_t now = d3_time_us(), took = now - last;
        last = now;
        if (took > worst)
            worst = took;
        if (took < interval * 16700 - 7000 || took > interval * 16700 + 7000)
            ++missed;
    }
    printf("%u frames, interval %u, %s, work %u us: mean %lu us, max %lu us, outliers %lu\n",
           FRAMES, interval, async ? "async" : "blocking", work,
           (last - start) / FRAMES, worst, missed);
    return !missed;
}

int main(void) {
    uint32_t initial = d3_3ds_status();
    bool wide = d3_3ds_is_800_240_supported();
    if (d3_brightness() || !d3_3ds_set_cpu_mode(D3_CPU_MODE_OLD)) {
        puts("FAIL: run under USB at minimum brightness");
        return 1;
    }
    if (!copy_frame() || (wide && (!d3_3ds_set_top_mode(D3_TOP_WIDE) || !copy_frame()))) {
        puts("FAIL: CPU frame copy");
        return 1;
    }
    printf("boot flags %lx, %lu Hz, L2 %u, width %lu, brightness %lu\n",
           initial, d3_3ds_cpu_hz(), !!(d3_3ds_status() & D3_L2_ENABLED),
           d3_screen_width(D3_TOP), d3_brightness());
    bool ok = d3_3ds_clean_data_cache(bank, sizeof(bank)) && notes(false) && notes(true) &&
              frames(1, false, 0) && frames(2, false, 0) &&
              frames(2, true, 0) && frames(2, true, 24000);
    puts(ok ? "PASS: frame pacing and PCM playback" : "FAIL: frame pacing or PCM playback");
    return !ok;
}
