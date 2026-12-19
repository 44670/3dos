// SPDX-License-Identifier: GPL-3.0-only
#include "raster.h"
#include "drive.h"
#include "bake.h"
static unsigned pdc;
static bool stereo;
static float depth_level;
#include "hud.h"
#include "falls.h"
#include "trail.h"
#include "pass.h"
static unsigned frames;
static u32 previous;
// Only a transition of the physical switch changes the LCD timings.
// If the driver falls back to mono, leave it there until the next transition.
static void read_slider(void) {
    static int last = -1;
    int value = d3_3ds_get_3d_slider();
    if (value < 0)
        return;
    bool enabled = value > 0;
    if (last < 0 || enabled != (last > 0)) {
        (void)d3_3ds_set_top_mode(enabled ? D3_TOP_3D : D3_TOP_WIDE);
        uint32_t mode = d3_3ds_top_mode();
        stereo = mode == D3_TOP_3D;
        eye_target[0].height = mode == D3_TOP_WIDE ? 800 : 400;
        printf("Depth %d%% | %lu x 240 %s\n", value, d3_screen_width(D3_TOP),
               stereo ? "stereo" : "2D");
        fflush(stdout);
    }
    last = value;
    depth_level = value * .01f;
}
static void show(void) {
    const d3_color *left = (const d3_color *)(SCAN(pdc));
    const d3_color *right = stereo ? left + PAGE_BYTES / 2 : NULL;
    if (!d3_3ds_gpu_present(left, right, (d3_color *)BLACK))
        d3_debug_log("LCD sync timeout\n");
    stereo = d3_3ds_top_mode() == D3_TOP_3D;
    pdc ^= 1;
}
typedef struct {
    u32 cpu, mirror, eye[2], transfer, frame, interval;
} Times;
static Times total;
static unsigned count, peak, missed;
static void frame(void) {
    u32 before = d3_time_us();
    Times elapsed = {0};
    calls = triangles = 0;
    unsigned bytes[3] = {0};
    bool first = !frames;
    // Mirror geometry is immutable. Start it first and let P3D work while
    // core 0 prepares particles, the HUD and the two eye streams.
    clear_surface(reflection_target);
    begin(0, reflection_target, first);
    mirror();
    bytes[0] = finish();
    wait(DONE_FILLS);
    submit(0, bytes[0]);
    clear_surface(eye_target[0]);
    update_falls();
    water_detail();
    update_trails();
    light_hull();
    update_hud();
    for (unsigned i = 0; i <= stereo; i++) {
        begin(i + 1, eye_target[i], false);
        render(i);
        bytes[i + 1] = finish();
    }
    u32 now = d3_time_us();
    elapsed.cpu = now - before;
    wait(DONE_LIST);
    wait(DONE_FILLS);
    elapsed.mirror = d3_time_us() - now;
    for (unsigned i = 0; i <= stereo; i++) {
        now = d3_time_us();
        if (i) {
            clear_surface(eye_target[i]);
            wait(DONE_FILLS);
        }
        submit(i + 1, bytes[i + 1]);
        wait(DONE_LIST);
        elapsed.eye[i] = d3_time_us() - now;
        if (i)
            wait(DONE_COPY);
        transfer(eye_target[i], SCAN(pdc) + PAGE_BYTES * i);
    }
    now = d3_time_us();
    wait(DONE_COPY);
    elapsed.transfer = d3_time_us() - now;
    elapsed.frame = d3_time_us() - before;
    show();
    now = d3_time_us();
    elapsed.interval = now - previous;
    previous = now;
    if (first) {
        printf("render passes=%u %u draws %u triangles | %u %u %u bytes\n", stereo + 2, calls,
               triangles, bytes[0], bytes[1], stereo ? bytes[2] : 0);
        printf("frame us %lu = prep %lu wait %lu eyes %lu + %lu tail %lu\n", elapsed.frame,
               elapsed.cpu, elapsed.mirror, elapsed.eye[0], elapsed.eye[1], elapsed.transfer);
        fflush(stdout);
    }
    if (frames > 2) {
        count++;
        total.cpu += elapsed.cpu;
        total.mirror += elapsed.mirror;
        total.eye[0] += elapsed.eye[0];
        total.eye[1] += elapsed.eye[1];
        total.transfer += elapsed.transfer;
        total.frame += elapsed.frame;
        total.interval += elapsed.interval;
        if (peak < elapsed.frame)
            peak = elapsed.frame;
        missed += elapsed.interval > 22000;
        if (count == 120) {
            printf("n=%u t=%d prep=%lu wait=%lu eyes=%lu+%lu ppf=%lu render=%lu peak=%u dt=%lu "
                   "misses=%u\n",
                   frames, (int)race.craft[0].distance, total.cpu / count, total.mirror / count,
                   total.eye[0] / count, total.eye[1] / count, total.transfer / count,
                   total.frame / count, peak, total.interval / count, missed);
            fflush(stdout);
            total = (Times){0};
            count = peak = missed = 0;
        }
    }
    ++frames;
}
int main(void) {
    if (!d3_3ds_set_cpu_mode(D3_CPU_MODE_OLD))
        fault("Cannot set CPU mode");
    printf("EXOZONE RACING / TIDELOCK | CPU 268 MHz L2 off, status=%lx\n", d3_3ds_status());
    fflush(stdout);
    configure();
    if (!d3_3ds_gpu_fill(0, (void *)BLACK, 320 * 240 * 2, 0))
        fault("Lower LCD");
    u32 load = d3_time_us();
    bake_level();
    prepare_indices();
    bake_atlas();
    bake_caustics();
    bake_burst();
    printf("Prebaked in %lu us\n", d3_time_us() - load);
    wait(D3_GPU_FILL0);
    reset_race();
    bool has_slider = d3_3ds_is_800_240_supported();
    if (has_slider)
        read_slider();
    printf("3D=%d, scene loaded\n", stereo);
    fflush(stdout);
    u32 buttons = 0;
    bool freeze = false, auto_drive = false;
    for (;;) {
        d3_input in = d3_process_events_and_scan_input();
        const d3_gamepad *pad = &in.pad[0];
        u32 keys = pad->buttons, down = keys & ~buttons;
        buttons = keys;
        char command[D3_DEBUG_LINE_SIZE];
        if (d3_debug_active() && d3_debug_readline(command, sizeof(command)) > 0) {
            if (!strcmp(command, "run"))
                freeze = false;
            else if (!strcmp(command, "hold"))
                freeze = true;
            else if (!strcmp(command, "exit"))
                break;
            else if (!strcmp(command, "race") || !strcmp(command, "auto")) {
                auto_drive = command[0] == 'a';
                down |= D3_BUTTON_X;
            } else if (command[0] >= '0' && command[0] <= '9') {
                reset_race();
                float d = atoi(command) & (COURSE - 1);
                for (int i = 0; i < PILOTS; i++) {
                    race.craft[i].distance += d - grid_line;
                    race.craft[i].speed = 83;
                }
                race.countdown = 0;
                race.ticks = 120;
                for (int k = 0; k < FALL_COUNT; k++)
                    for (int j = 0; j < PILOTS; j++) {
                        const Craft *v = &race.craft[j];
                        float t = gap(v->distance + 2, falls[k]) / v->speed;
                        if (t >= 0 && t < .65f)
                            race.hit[k][j] =
                                (Impact){race.ticks - (unsigned)(t / dt), v->side, v->speed};
                    }
                camera_at();
                freeze = true;
            } else if (!strcmp(command, "pause"))
                down |= D3_BUTTON_START;
        }
        if (down & D3_BUTTON_BACK)
            break;
        if (has_slider && !(frames & 3))
            read_slider();
        if (down & D3_BUTTON_START)
            race.paused = !race.paused;
        if (down & D3_BUTTON_X) {
            reset_race();
            freeze = false;
        }
        float x = steering_axis(pad->lx);
        if (keys & D3_BUTTON_DPAD_LEFT)
            x = -1;
        if (keys & D3_BUTTON_DPAD_RIGHT)
            x = 1;
        if (!freeze) {
            int lap = race.lap;
            step_race(auto_drive ? pilot(0) : x, auto_drive || (keys & D3_BUTTON_A),
                      keys & D3_BUTTON_B, auto_drive || (keys & D3_BUTTON_RB));
            if (race.lap != lap)
                printf("LAP %u ticks=%u rank=%u\n", race.lap, race.ticks, race.rank);
        }
        frame();
    }
    (void)d3_3ds_set_top_mode(D3_TOP_2D);
    return 0;
}
