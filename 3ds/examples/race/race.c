// SPDX-License-Identifier: GPL-3.0-only
#include "raster.h"
#include "drive.h"
#include "sound.h"
#include "bake.h"
static unsigned pdc;
static bool stereo;
static float depth_level;
#include "hud.h"
#include "falls.h"
#include "trail.h"
static void queue_first(void);
#include "pass.h"
static unsigned frames;
static u32 previous;
// Only a transition of the physical switch changes the LCD timings.
// If the driver falls back to mono, leave it there until the next transition.
static bool read_slider(void) {
    static int last = -1;
    int value = d3_3ds_get_3d_slider();
    if (value < 0 || value == last)
        return false;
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
    return true;
}
static void show(unsigned page) {
    const d3_color *left = (const d3_color *)(SCAN(page));
    const d3_color *right = stereo ? left + PAGE_BYTES / 2 : NULL;
    if (!d3_3ds_gpu_present(left, right, (d3_color *)BLACK))
        d3_debug_log("LCD sync timeout\n");
    stereo = d3_3ds_top_mode() == D3_TOP_3D;
}
typedef struct {
    u32 cpu, mirror, eye[2], transfer, frame, interval;
} Times;
typedef struct {
    Times total;
    unsigned count, peak, peak_at, missed, max_bytes;
} Timing;
static Timing race_time;
static void tally(Times elapsed, unsigned bytes) {
    Timing *t = &race_time;
    ++t->count;
    t->total.cpu += elapsed.cpu;
    t->total.mirror += elapsed.mirror;
    t->total.eye[0] += elapsed.eye[0];
    t->total.eye[1] += elapsed.eye[1];
    t->total.transfer += elapsed.transfer;
    t->total.frame += elapsed.frame;
    t->total.interval += elapsed.interval;
    if (elapsed.frame > t->peak) {
        t->peak = elapsed.frame;
        t->peak_at = (unsigned)race.craft[0].distance % COURSE;
    }
    if (bytes > t->max_bytes)
        t->max_bytes = bytes;
    t->missed += elapsed.interval > 22000;
    if (t->count % 240 == 0 || race.lap == LAPS) {
        printf("n=%u t=%u prep=%lu wait=%lu eyes=%lu+%lu ppf=%lu render=%lu peak=%u at=%u dt=%lu "
               "misses=%u list=%u\n",
               t->count, (unsigned)race.craft[0].distance, t->total.cpu / t->count,
               t->total.mirror / t->count, t->total.eye[0] / t->count, t->total.eye[1] / t->count,
               t->total.transfer / t->count, t->total.frame / t->count, t->peak, t->peak_at,
               t->total.interval / t->count, t->missed, t->max_bytes);
        fflush(stdout);
    }
}
static void build_effects(void) {
    starlight();
    build_patch();
    update_falls();
    update_spray();
    water_detail();
    update_trails();
    update_depths();
    update_effects();
    light_hull();
    update_hud();
    update_lenses();
}
// Start the opaque world while the CPU builds the dynamic water and HUD.
// The second list continues the first one's PICA state and render target.
static void queue_first(void) {
    unsigned bytes = finish();
    wait(DONE_LIST | DONE_FILLS);
    submit(3, bytes);
    GPUCMD_SetBuffer(words[1], sizeof(words[1]) / 4, 0);
    build_effects();
}
static void frame(u32 before, bool advanced) {
    Times elapsed = {0};
    calls = triangles = 0;
    unsigned bytes[3] = {0};
    bool first = !frames;
    // Overlap each list with the work needed for the next pass.
    course_d = lap_distance();
    launch_school();
    breakwater();
    fracture();
    northern_lights();
    bool split = course_d >= FLOOD_IN - 110 && course_d < FLOOD_OUT + 20;
    if (swimming)
        build_effects();
    clear_surface(reflection_target);
    begin(0, reflection_target, first);
    mirror();
    bytes[0] = finish();
    wait(DONE_FILLS);
    submit(0, bytes[0]);
    clear_surface(eye_target[0]);
    if (advanced || !last_row)
        update_waves();
    if (!split && !swimming)
        build_effects();
    begin(split ? 3 : 1, eye_target[0], false);
    render(0, split);
    bytes[1] = finish();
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
        if (!i && stereo) {
            begin(2, eye_target[1], false);
            render(1, false);
            bytes[2] = finish();
        }
        wait(DONE_LIST);
        if (i)
            wait(DONE_COPY);
        Surface s = eye_target[i];
        if (wet_lens()) {
            // Pad each strip of eight tiled rows to 256 pixels for sampling.
            // The mirror list is idle and can hold this short second pass.
            if (!d3_3ds_gpu_texture_copy((void *)s.color, (void *)LENS_TEXTURE,
                                         s.width * s.height * 2, 0, (16u << 16) | 240))
                fault("Lens copy failed");
            begin(0, s, false);
            draw_lenses(i, s.height);
            unsigned size = finish();
            wait(DONE_COPY);
            submit(0, size);
            wait(DONE_LIST);
        }
        elapsed.eye[i] = d3_time_us() - now;
        transfer(s, SCAN(pdc) + PAGE_BYTES * i);
    }
    now = d3_time_us();
    wait(DONE_COPY);
    gather_sea();
    elapsed.transfer = d3_time_us() - now;
    elapsed.frame = d3_time_us() - before;
    show(pdc);
    pdc ^= 1;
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
    if (race.ticks == race_time.count + 1)
        tally(elapsed, bytes[1] > bytes[2] ? bytes[1] : bytes[2]);
    ++frames;
}
static void restart(void) {
    reset_race();
    race_time = (Timing){0};
    remembered = oldest = drop_tick = last_row = 0;
    tide.tick = shore[0].tick = shore[1].tick = fluid->tick = 0;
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
    bake_sky();
    bool baking = d3_mp_start_excore(1, bake_swell, 0, GROUND_ROWS);
    bake_level();
    prepare_indices();
    bake_atlas();
    bake_caustics();
    bake_burst();
    bake_lenses();
    bake_flood();
    bake_lanterns();
    bake_audio();
    bake_ice();
    bake_breaker(baking);
    bake_tide();
    tide_pool();
    bake_glassback();
    bake_bubbles();
    bake_wave_grid();
    bake_glow();
    load_patch();
    printf("Prebaked in %lu us\n", d3_time_us() - load);
    wait(D3_GPU_FILL0);
    restart();
    bool has_slider = d3_3ds_is_800_240_supported();
    if (has_slider)
        read_slider();
    printf("3D=%d, scene loaded\n", stereo);
    fflush(stdout);
    u32 buttons = 0;
    bool freeze = false, auto_drive = false;
    unsigned refresh = 0;
    bool redraw = true;
    for (;;) {
        u32 before = d3_time_us();
        d3_input in = d3_process_events_and_scan_input();
        const d3_gamepad *pad = &in.pad[0];
        u32 keys = pad->buttons, down = keys & ~buttons;
        buttons = keys;
        if (down & D3_BUTTON_X)
            auto_drive = false;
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
                restart();
                auto_drive = false;
                redraw = true;
                float d = wrap_index(atoi(command), COURSE);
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
        if (has_slider && !(refresh++ & 3))
            redraw |= read_slider();
        if ((down & D3_BUTTON_START) && race.lap < LAPS) {
            race.paused = !race.paused;
            redraw = true;
        }
        if ((down & D3_BUTTON_Y) && race.paused) {
            music = !music;
            redraw = true;
        }
        if (down & D3_BUTTON_X) {
            restart();
            freeze = false;
        }
        float x = steering_axis(pad->lx);
        if (keys & D3_BUTTON_DPAD_LEFT)
            x = -1;
        if (keys & D3_BUTTON_DPAD_RIGHT)
            x = 1;
        bool advanced = !freeze && !race.paused && race.lap < LAPS;
        if (advanced) {
            redraw = true;
            int lap = race.lap;
            step_race(auto_drive ? pilot(0) : x, auto_drive || (keys & D3_BUTTON_A),
                      keys & D3_BUTTON_B, auto_drive || (keys & D3_BUTTON_RB));
            if (race.lap != lap)
                printf("LAP %u ticks=%u rank=%u\n", race.lap, race.ticks, race.rank);
        }
        soundtrack(freeze);
        if (redraw) {
            frame(before, advanced);
            redraw = false;
        } else {
            // Reuse the last complete pair until input or depth changes.
            // The next render still owns the opposite physical page.
            show(pdc ^ 1);
            previous = d3_time_us();
        }
    }
    return 0;
}
