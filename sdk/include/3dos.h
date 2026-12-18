/* SPDX-License-Identifier: MIT OR GPL-3.0-only */
/* This choice covers the declarations. The linked 3DS runtime uses GPLv3. */
#ifndef THREE_DOS_H
#define THREE_DOS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* All SDK functions must be called from core 0. Use int main(int argc, char **argv)
 * or int main(void). Direct SD and USB launches have argc == 0. */
enum { D3_BOOT_SD = 0, D3_BOOT_USB = 1 };
enum {
    D3_READY_VIDEO = 1u << 0,
    D3_READY_AUDIO = 1u << 1,
    D3_READY_ADC = 1u << 2,
    D3_CPU_804MHZ = 1u << 3,
    D3_L2_ENABLED = 1u << 4
};
uint32_t d3_boot_source(void);
uint32_t d3_status(void);
uint32_t d3_time_us(void); /* Wrapping clock. Subtract unsigned timestamps. */
/* Like atexit(), run on main return and POWER, before flushing stdio.
 * The 32 shared slots run last-in first-out. Return 0 on success or -1. */
int d3_atexit(void (*callback)(void));
/* Write an FCRAM range back through L1 and any active L2 for hardware reads.
 * A zero size does nothing. Nonempty ranges outside FCRAM return false. */
bool d3_clean_data_cache(const void *data, uint32_t size);

/* The menu may start an application. Applications may return to the menu.
 * Paths are absolute on the console SD card.
 * Pass 0..31 extra strings. The child receives the path as argv[0].
 * Success never returns. The current program remains active on error. */
enum {
    D3_EXEC_PATH = -1, D3_EXEC_ARGS = -2, D3_EXEC_SD = -3,
    D3_EXEC_TARGET = -4,
    D3_EXEC_NOT_FOUND = -6, D3_EXEC_BAD_IMAGE = -7,
    D3_EXEC_IO = -9, D3_EXEC_CLOSE = -10,
    D3_EXEC_UNMOUNT = -11, D3_EXEC_BUSY = -12, D3_EXEC_DEBUG_REQUIRED = -13
};
int32_t d3_exec(const char *path, int32_t argc, const char *const argv[]);
int32_t d3_return_to_menu(int32_t argc, const char *const argv[]);
/* List visible 3DOX files in /3dos except the menu, in directory order.
 * Returns total matches, which may exceed capacity, or a D3_EXEC_* error.
 * Pass NULL and zero to count. Discard the output on error. */
typedef struct { char path[39]; } d3_app;
int32_t d3_list_apps(d3_app *out, uint32_t capacity);

/* Directory order, including folders. Use "/" for the SD root. Returns the
 * total count even if it exceeds capacity, or a negative D3_EXEC_* error.
 * Names are NUL-terminated and may be short aliases. Discard output on error. */
enum {
    D3_ATTR_READ_ONLY = 1, D3_ATTR_HIDDEN = 2, D3_ATTR_SYSTEM = 4, D3_ATTR_DIR = 16
};
typedef struct {
    uint32_t size;
    uint8_t attributes;
    char name[33];
    uint8_t reserved[2];
} d3_dir_entry;
int32_t d3_read_dir(const char *path, d3_dir_entry *out, uint32_t capacity);
int32_t d3_metadata(const char *path, d3_dir_entry *out);
/* Read and close a complete file without stdio. Returns its byte count or
 * a negative D3_EXEC_* error. D3_EXEC_ARGS means the buffer is too small. */
int32_t d3_read_file(const char *path, void *out, uint32_t capacity);
/* Reuse one SD mount across a synchronous group of operations. Return the
 * callback's result or a negative D3_EXEC_* error. Close streams in the callback. */
int32_t d3_with_mount(int32_t (*callback)(void *), void *context);

/* Row-major ARGB1555 with bit 15 set for an opaque pixel. Reads only the
 * descriptor and icon. Returns 1 with an icon, 0 without, or a D3_EXEC_* error. */
typedef struct { uint16_t pixels[24][24]; } d3_icon;
int32_t d3_read_icon(const char *path, d3_icon *out);

/* SD menu only, built with D3_DEBUG=1. Close files, detach SD and probe
 * DSpico. Success enters the USB loader and never returns. A positive result
 * is a boot error (0x51 means empty slot). Negative values are SDK errors. */
enum { D3_USB_UNAVAILABLE = -14, D3_USB_NO_CARD = 0x51 };
int32_t d3_enter_usb_debug(void);

/* Active only when built with D3_DEBUG=1 and launched with USB debugging. */
bool d3_debug_active(void);
void d3_debug_log(const char *text); /* Appends exact bytes, including newlines. */
enum { D3_DEBUG_LINE_SIZE = 65 }; /* 64 UTF-8 bytes plus the C terminator. */
/* Processes foreground events without sampling input, even outside debug mode.
 * Nonblocking. Returns bytes copied, 0 if idle, or -1 for an invalid or
 * undersized buffer. A short buffer leaves the line in the queue. */
int32_t d3_debug_readline(char *out, uint32_t capacity);

/* Perceptual level for both backlights. 0 stays lit. Values above 100 fail. */
bool d3_set_brightness(uint32_t percent);
/* Requested level, or 0 when USB has dimmed the screens or both are off. */
uint32_t d3_brightness(void);

/* Top-left coordinates, RGB565, automatic clipping. */
enum { D3_TOP = 0, D3_BOTTOM = 1, D3_TOP_RIGHT = 2 };
enum { D3_TOP_2D = 0, D3_TOP_WIDE = 1, D3_TOP_3D = 2 };
/* The top screen starts in 400-column 2D. A mode change clears both top
 * pages. D3_TOP is the left eye in stereo. 2DS supports only D3_TOP_2D. */
bool d3_set_top_mode(uint32_t mode);
uint32_t d3_top_mode(void);
/* New 3DS / XL stereo only. Request 0..11 or the default fixed position.
 * Applied at the next polarity pair. False leaves the current setting alone.
 * Use d3_set_top_mode(D3_TOP_2D) to turn stereo off. */
enum { D3_BARRIER_FIXED = 13 };
bool d3_set_barrier_position(uint32_t position);
uint32_t d3_screen_width(uint32_t screen); /* 0 if unavailable. */
enum { D3_TOP_WIDTH = 400, D3_WIDE_WIDTH = 800, D3_BOTTOM_WIDTH = 320, D3_HEIGHT = 240 };
typedef uint16_t d3_color;
#define D3_RGB(r, g, b) ((d3_color)((((uint32_t)(r) & 0xf8u) << 8) | \
                                   (((uint32_t)(g) & 0xfcu) << 3) | \
                                   (((uint32_t)(b) & 0xf8u) >> 3)))
#define D3_OPAQUE (-1)

/* Begin clears both back buffers on the CPU. Present cleans the active
 * FCRAM ranges, queues both screens and waits for scanout.
 * A false result reports a timed fallback if the scan counters did not wrap. */
void d3_begin_frame(d3_color top, d3_color bottom);
bool d3_present(void);
void d3_clear(uint32_t screen, d3_color color);
void d3_pixel(uint32_t screen, int32_t x, int32_t y, d3_color color);
void d3_line(uint32_t screen, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
             d3_color color);
void d3_fill_rect(uint32_t screen, int32_t x, int32_t y, int32_t width,
                  int32_t height, d3_color color);
void d3_rect(uint32_t screen, int32_t x, int32_t y, int32_t width,
             int32_t height, d3_color color);
void d3_fill_circle(uint32_t screen, int32_t x, int32_t y, int32_t radius,
                    d3_color color);
/* Row-major FCRAM source, width * height pixels, disjoint from the target
 * back buffer. Use D3_OPAQUE or a color key.
 * Aligned, opaque, full-screen images use paired 32-bit loads and stores. */
bool d3_blit(uint32_t screen, int32_t x, int32_t y, int32_t width, int32_t height,
             const d3_color *pixels, int32_t key);
/* Printable ASCII, 6 x 8 cell, transparent background, scale 1..32. */
void d3_text(uint32_t screen, int32_t x, int32_t y, uint32_t scale, d3_color color,
             const char *text);
/* Optional UTF-8 font, 6 or 12 x 12 cells, scale 1..32, transparent background.
 * Returns false for an unavailable screen, invalid scale, NULL or invalid UTF-8. */
bool d3_text_utf8(uint32_t screen, int32_t x, int32_t y, uint32_t scale,
                  d3_color color, const char *text);
/* Direct cached RGB565 FCRAM access until present or a mode change. No clear is
 * required. Offset = x * 240 + (239 - y). Unavailable screens return NULL. */
d3_color *d3_framebuffer(uint32_t screen);

enum {
    D3_KEY_A      = 1u << 0,  D3_KEY_B     = 1u << 1,
    D3_KEY_SELECT = 1u << 2,  D3_KEY_START = 1u << 3,
    D3_KEY_RIGHT  = 1u << 4,  D3_KEY_LEFT  = 1u << 5,
    D3_KEY_UP     = 1u << 6,  D3_KEY_DOWN  = 1u << 7,
    D3_KEY_R      = 1u << 8,  D3_KEY_L     = 1u << 9,
    D3_KEY_X      = 1u << 10, D3_KEY_Y     = 1u << 11,
    D3_KEY_TOUCH  = 1u << 12
};
enum { D3_ADC_OFFLINE = 0, D3_ADC_FRESH = 1, D3_ADC_WAITING = 2 };
typedef struct {
    uint32_t held, pressed, released;
    uint16_t x, y;              /* Lower screen. Valid while D3_KEY_TOUCH is held. */
    uint16_t raw_x, raw_y;      /* Raw 12-bit touch readings. */
    int16_t circle_x, circle_y; /* Centered. Positive axes point right and up. */
    uint32_t adc;
} d3_input;

/* Call once per game tick, even when skipping a frame. POWER runs exit
 * callbacks and shuts down. Otherwise the result is one input snapshot.
 * Pressed and released compare with the previous call to this function. */
d3_input d3_process_events_and_scan_input(void);
/* Raw values at pixel x=0, x=319, y=0, y=239. Reversed axes are supported. */
bool d3_touch_calibrate(uint16_t left, uint16_t right, uint16_t top, uint16_t bottom);

/* CSND has 32 mono voices, each with independent left/right gains (0..255).
 * PCM16 data must remain unchanged in FCRAM until finished or stopped.
 * Align data to 4 bytes and pass an even, nonzero count of signed samples. */
bool d3_audio_play(uint32_t voice, const int16_t *pcm, uint32_t samples,
                   uint32_t hz, uint8_t left, uint8_t right, bool loop);
/* Continuous square wave on voices 8..13. */
bool d3_audio_tone(uint32_t voice, uint32_t hz, uint8_t left, uint8_t right);
bool d3_audio_playing(uint32_t voice);
void d3_audio_volume(uint32_t voice, uint8_t left, uint8_t right);
void d3_audio_master(uint8_t volume);
void d3_audio_stop(uint32_t voice);
void d3_audio_stop_all(void);

#ifdef __cplusplus
}
#endif
#endif
