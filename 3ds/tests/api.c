/* SPDX-License-Identifier: GPL-3.0-only */
/* The Python harness sets A and the touch pen before entering this program.
 * A failing line is displayed as a red marker and stored at pixel (0, 0). */
#include <3dos.h>
#include <stddef.h>

_Static_assert(sizeof(d3_input) == 1488, "input ABI");
_Static_assert(sizeof(d3_gamepad) == 64 && offsetof(d3_gamepad, buttons) == 16, "pad ABI");
_Static_assert(sizeof(d3_touch) == 176 && sizeof(d3_finger) == 16, "touch ABI");
_Static_assert(offsetof(d3_input, pad) == 8 && offsetof(d3_input, touch) == 264, "slots");
_Static_assert(offsetof(d3_input, reserved) == 968, "reserved bytes");
_Static_assert(D3_RGB(255, 0, 0) == 0xf800, "Red in RGB565");
_Static_assert(D3_RGB(0, 255, 0) == 0x07e0, "Green in RGB565");
_Static_assert(D3_RGB(0, 0, 255) == 0x001f, "Blue in RGB565");
_Static_assert(sizeof(d3_dir_entry) == 104 && sizeof(d3_app) == 103, "UTF-8 paths");
_Static_assert(sizeof(d3_glyph12) == 26 && offsetof(d3_glyph12, rows) == 2, "Glyph ABI");

static const d3_color sprite[] = {0, 1, 2, 3, 4, 5, 6, 7, 8};
_Alignas(4) static d3_color rows[D3_BOTTOM_WIDTH * D3_HEIGHT + 1];
_Alignas(32) static int16_t sample[] = {0, 1600, 800, 0, 0, -1600, -800, 0};
static volatile uint32_t zero_initialized;
static volatile uint32_t initialized = 0x55aa55aa;
static volatile uint32_t preserved __attribute__((section(".noinit")));

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int exercise(int argc, char **argv) {
    CHECK(argc == 0 && argv != NULL && argv[0] == NULL);
    char command[D3_DEBUG_LINE_SIZE];
    CHECK(d3_debug_readline(NULL, sizeof(command)) == -1);
    CHECK(d3_debug_readline(command, 0) == -1);
    CHECK(d3_debug_readline(command, sizeof(command)) == 0);
    CHECK(d3_exec(NULL, 0, NULL) == D3_EXEC_PATH);
    CHECK(d3_exec("menu.3dox", 0, NULL) == D3_EXEC_PATH);
    CHECK(d3_exec("/3dos/menu.3dox", 1, NULL) == D3_EXEC_ARGS);
    CHECK(zero_initialized == 0);
    CHECK(initialized == 0x55aa55aa);
    CHECK(preserved == 0xa5a5a5a5);
    CHECK(d3_3ds_boot_source() == D3_BOOT_SD);
    CHECK(!d3_debug_active());
    d3_debug_log("Release log is disabled\n");
    CHECK(d3_3ds_status() == (D3_READY_VIDEO | D3_READY_AUDIO | D3_READY_ADC));
    CHECK(!d3_3ds_set_cpu_mode(99));
    CHECK(d3_3ds_set_cpu_mode(D3_CPU_MODE_OLD));
    CHECK(d3_3ds_cpu_hz() == 268111856);
    CHECK(d3_3ds_extended_fcram_size() == 0);
    CHECK(!d3_3ds_set_cpu_mode(D3_CPU_MODE_NEW));
    uint32_t start = d3_time_us();

    CHECK(d3_3ds_touch_calibrate(3900, 100, 100, 3900));
    CHECK(!d3_3ds_touch_calibrate(0, 0, 0, 4095));
    d3_input in = d3_process_events_and_scan_input();
    const d3_gamepad *pad = &in.pad[0];
    const d3_touch *touch = &in.touch[0];
    const d3_finger *pen = &touch->fingers[0];
    CHECK(pad->connected && pad->abxy_layout == D3_ABXY_NINTENDO);
    CHECK(pad->buttons == D3_BUTTON_A && pad->capabilities == D3_CAP_LEFT_STICK);
    CHECK(touch->connected && touch->down && touch->count == 1 && touch->fresh);
    CHECK(touch->width == 320 && touch->height == 240 && !touch->click_down);
    CHECK(pen->raw_x == 100 && pen->raw_y == 3000 && pen->x == 319 && pen->y == 182);
    CHECK(pad->lx == 420 * 32767 / 1280 && pad->ly == -900 * 32768 / 1280);
    CHECK(!in.pad[1].connected && !in.touch[3].connected);
    for (unsigned i = 0; i < sizeof(in.reserved); i++) CHECK(in.reserved[i] == 0);
    uint32_t id = pen->id;
    uint64_t timestamp = in.timestamp_us;
    in = d3_process_events_and_scan_input();
    CHECK(pad->buttons == D3_BUTTON_A && pen->id == id && touch->fresh);
    CHECK(in.timestamp_us > timestamp);
    CHECK(d3_time_us() - start > 0);

    d3_3ds_begin_frame(0x1111, 0x2222);
    CHECK(d3_framebuffer(2) == NULL);
    CHECK(!d3_3ds_set_barrier_position(D3_BARRIER_FIXED));
    d3_color *top = d3_framebuffer(D3_TOP);
    d3_color *bottom = d3_framebuffer(D3_BOTTOM);
    CHECK(top[0] == 0x1111 && bottom[0] == 0x2222);
    CHECK(!d3_blit(D3_TOP, 0, 0, 400, 240, top, D3_OPAQUE));
    CHECK(!d3_blit(D3_TOP, 0, 0, 1, 1, top + 400 * 240 - 1, 0));
    CHECK(!d3_blit(D3_TOP, 0, 0, 2, 1, bottom + 320 * 240 - 1, D3_OPAQUE));
    for (unsigned i = 0; i < sizeof rows / sizeof *rows; ++i)
        rows[i] = (uint16_t)(i * 251 + 17);
    for (unsigned offset = 0; offset < 2; ++offset) {
        CHECK(d3_blit(D3_BOTTOM, 0, 0, D3_BOTTOM_WIDTH, D3_HEIGHT, rows + offset, D3_OPAQUE));
        CHECK(bottom[0] == rows[239 * 320 + offset]);
        CHECK(bottom[319 * 240 + 239] == rows[319 + offset]);
        CHECK(bottom[123 * 240 + 92] == rows[147 * 320 + 123 + offset]);
    }
    CHECK(d3_blit(D3_BOTTOM, 0, 0, 120, D3_HEIGHT, rows, D3_OPAQUE));
    CHECK(bottom[0] == rows[239 * 120]);
    CHECK(bottom[319 * 240 + 239] == rows[320]);
    d3_clear(D3_BOTTOM, 0x3333);
    d3_pixel(D3_TOP, 399, 0, 0x9999);
    d3_line(D3_TOP, -100, 5, 520, 5, 0x9876);
    d3_rect(D3_TOP, 3, 11, 33, 7, 0x8888);
    d3_fill_rect(D3_TOP, -3, 238, 5, 20, 0x7777);
    d3_fill_circle(D3_BOTTOM, 5, 6, 4, 0xaaa1);
    d3_text(D3_BOTTOM, 100, 20, 2, 0xabcd, "ABC\n123");
    CHECK(d3_blit(D3_BOTTOM, -1, -1, 3, 3, sprite, 5));
    CHECK(!d3_blit(D3_BOTTOM, 0, 0, INT32_MAX, INT32_MAX, sprite, 5));
    CHECK(!d3_blit(2, 0, 0, 3, 3, sprite, D3_OPAQUE));
    CHECK(!d3_blit(D3_TOP, 0, 0, 3, 3, NULL, D3_OPAQUE));
    CHECK(bottom[239] == 4 && bottom[479] == 0x3333);
    CHECK(top[399 * 240 + 239] == 0x9999);

    CHECK(!d3_text_utf8(D3_TOP, 0, 0, 1, 0xffff, NULL));
    CHECK(!d3_text_utf8(D3_TOP, 0, 0, 1, 0xffff, "A\xff"));
    CHECK(!d3_text_utf8(D3_TOP_RIGHT, 0, 0, 1, 0xffff, "A"));
    CHECK(!d3_text_utf8(D3_TOP, 0, 0, 0, 0xffff, "A"));
    CHECK(d3_text_utf8(D3_BOTTOM, 40, 70, 1, 0xdaa1, "A\xe4\xb8\xad"));
    CHECK(bottom[46 * 240 + 239 - 73] == 0xdaa1);
    CHECK(bottom[57 * 240 + 239 - 73] == 0x3333);

    uint32_t code = 0, width = 7, height = 8;
    char encoded[5];
    CHECK(d3_utf8_decode("", &code) == 0);
    CHECK(d3_utf8_decode(NULL, &code) == -1 && d3_utf8_decode("a", NULL) == -1);
    CHECK(d3_utf8_decode("\xf0\x80\x80\x80", &code) == -1);
    CHECK(d3_utf8_decode("\xed\xa0\x80", &code) == -1);
    CHECK(d3_utf8_decode("\xf0\x90", &code) == -1 && code == 0);
    CHECK(d3_utf8_decode("\U00030021x", &code) == 4 && code == 0x30021);
    CHECK(d3_utf8_encode(code, encoded) == 4 && encoded[4] == 0);
    CHECK(d3_utf8_decode(encoded, &code) == 4 && code == 0x30021);
    CHECK(d3_utf8_encode(0xd800, encoded) == -1 && d3_utf8_encode(0x110000, encoded) == -1);
    CHECK(!d3_measure_text_utf8("A\xff", 1, &width, &height) && width == 7 && height == 8);
    CHECK(d3_measure_text_utf8("A中한\r\nか\u3099", 2, &width, &height));
    CHECK(width == 60 && height == 48);
    d3_glyph12 glyph;
    CHECK(!d3_font_glyph(0x10ffff, &glyph) && !d3_font_glyph('A', NULL));
    CHECK(d3_font_glyph(0xd55c, &glyph) && glyph.advance == 12);
    CHECK(!d3_text_codepoint(D3_BOTTOM, 0, 0, 1, 0xffff, 0xd800));
    CHECK(d3_text_codepoint(D3_BOTTOM, 120, 70, 1, 0xdaa1, 0xd55c));
    CHECK(d3_draw_glyph(D3_BOTTOM, 132, 70, 1, 0xdaa1, &glyph));
    CHECK(d3_text_utf8(D3_BOTTOM, 144, 70, 1, 0xdaa1, "한"));
    for (int y = 0; y < 12; y++)
        for (int x = 0; x < 36; x++)
            CHECK(bottom[(120 + x) * 240 + 239 - 70 - y] ==
                  ((glyph.rows[y] & (0x800 >> (x % 12))) ? 0xdaa1 : 0x3333));

    CHECK(!d3_audio_play(0, NULL, 8, 22050, 42, 93, false));
    CHECK(!d3_audio_play(0, sample + 1, 6, 22050, 42, 93, false));
    CHECK(!d3_audio_play(0, sample, 7, 22050, 42, 93, false));
    CHECK(!d3_audio_play(0, sample, 8, 1, 42, 93, false));
    CHECK(!d3_audio_play(32, sample, 8, 22050, 42, 93, false));
    CHECK(!d3_audio_tone(7, 440, 23, 21));
    CHECK(!d3_audio_tone(14, 440, 23, 21));
    CHECK(!d3_audio_tone(9, 0, 23, 21));
    CHECK(d3_audio_tone(13, 440, 23, 21));
    CHECK(d3_audio_playing(13) && !d3_audio_playing(32));
    d3_audio_stop(13);
    CHECK(!d3_audio_playing(13));
    CHECK(d3_3ds_clean_data_cache(sample, sizeof(sample)));
    CHECK(d3_3ds_audio_play_static(13, sample, 8, 22050, 42, 93, false));
    CHECK(!d3_3ds_audio_play_static(13, sample + 1, 6, 22050, 42, 93, false));
    CHECK(!d3_3ds_audio_play_static(13, sample, 7, 22050, 42, 93, false));
    CHECK(!d3_3ds_audio_play_static(13, sample, 8, 48001, 42, 93, false));
    CHECK(!d3_3ds_audio_play_static(32, sample, 8, 22050, 42, 93, false));
    d3_audio_stop_all();
    d3_audio_master(255);
    CHECK(d3_audio_play(31, sample, 8, 22050, 42, 93, true));
    d3_audio_volume(31, 255, 0);
    CHECK(d3_audio_playing(31));
    return 0;
}

int main(int argc, char **argv) {
    int result = exercise(argc, argv);
    d3_pixel(D3_TOP, 0, 0, (d3_color)result);
    d3_pixel(D3_TOP, 1, 0, result ? 0xf800 : 0x07e0);
    d3_present();
    return result;
}
