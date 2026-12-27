/* SPDX-License-Identifier: MIT OR GPL-3.0-only */
/* Shared C declarations. Link a platform backend for the implementation. */
#ifndef THREE_DOS_CORE_H
#define THREE_DOS_CORE_H

#include <stdbool.h>
#include <stdint.h>
#include "3dos_input.h"

#ifdef __cplusplus
extern "C" {
#endif

uint32_t d3_time_us(void); /* Wrapping clock. Subtract unsigned timestamps. */
/* Run callbacks in reverse order on normal exit. Return 0 on success. */
int d3_atexit(void (*callback)(void));

/* Cooperative threads share core 0 with main. Supply a private 8-byte-aligned
 * stack through join. Entry starts on the next scheduling turn. Zero means
 * creation failed. Only yield, sleep and join switch these threads. */
typedef uint32_t d3_thread_id;
typedef void (*d3_thread_entry)(void *argument);
enum { D3_THREAD_MIN_STACK = 4096 };
d3_thread_id d3_thread_create(d3_thread_entry entry, void *argument, void *stack,
                              uint32_t stack_bytes);
d3_thread_id d3_thread_current(void);
void d3_thread_yield(void);
void d3_thread_sleep(uint32_t milliseconds);
bool d3_thread_ready(d3_thread_id thread);
bool d3_thread_join(d3_thread_id thread);

/* Core 0 dispatches one compute job and joins it before consuming its output.
 * The callback must return and must not call the SDK. Keep any referenced
 * data alive and exclusively owned until join. Unsupported IDs return false. */
typedef void (*d3_mp_callback)(uintptr_t arg0, uintptr_t arg1);
bool d3_mp_start_excore(uint32_t core_id, d3_mp_callback callback, uintptr_t arg0, uintptr_t arg1);
/* One optional round-robin batch in the same job slot. Descriptors are copied
 * at submission. Reserve a separate 8-byte-aligned stack for each task until
 * join. Leave at least 256 bytes free for interrupts. A fault fails the batch. */
enum { D3_MP_MAX_TASKS = 8, D3_MP_MIN_STACK = 4096, D3_MP_MIN_QUANTUM_US = 100 };
typedef struct {
    d3_mp_callback callback;
    uintptr_t arg0, arg1;
    void *stack;
    uint32_t stack_bytes;
} d3_mp_task;
bool d3_mp_start_preemptive(uint32_t core_id, const d3_mp_task *tasks,
                            uint32_t count, uint32_t quantum_us);
/* Poll once without consuming the job. True for a completed job, including
 * a fault. Only a successful join grants access to the output. */
bool d3_mp_ready(uint32_t core_id);
bool d3_mp_join_excore(uint32_t core_id);

/* Nonblocking debug console. */
bool d3_debug_active(void);
void d3_debug_log(const char *text); /* Appends exact bytes, including newlines. */
enum { D3_DEBUG_LINE_SIZE = 65 }; /* 64 UTF-8 bytes plus the C terminator. */
/* Processes foreground events without sampling input, even outside debug mode.
 * Nonblocking. Returns bytes copied, 0 if idle, or -1 for an invalid or
 * undersized buffer. A short buffer leaves the line in the queue. */
int32_t d3_debug_readline(char *out, uint32_t capacity);

/* Top-left coordinates, RGB565 and automatic clipping. */
uint32_t d3_screen_width(uint32_t screen); /* 0 if unavailable. */
typedef uint16_t d3_color;
#define D3_RGB(r, g, b) ((d3_color)((((uint32_t)(r) & 0xf8u) << 8) | \
                                   (((uint32_t)(g) & 0xfcu) << 3) | \
                                   (((uint32_t)(b) & 0xf8u) >> 3)))
#define D3_OPAQUE (-1)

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
/* Row-major source, width * height pixels, disjoint from the target
 * back buffer. Use D3_OPAQUE or a color key. */
bool d3_blit(uint32_t screen, int32_t x, int32_t y, int32_t width, int32_t height,
             const d3_color *pixels, int32_t key);
/* Printable ASCII, 6 x 8 cell, transparent background, scale 1..32. */
void d3_text(uint32_t screen, int32_t x, int32_t y, uint32_t scale, d3_color color,
             const char *text);
/* Decode the first scalar of a NUL-terminated UTF-8 string. Returns bytes
 * consumed (1..4), 0 at the terminator, or -1 for invalid input or NULL.
 * Encode writes one scalar and a terminator. Returns 1..4 or -1 on error. */
int32_t d3_utf8_decode(const char *text, uint32_t *codepoint);
int32_t d3_utf8_encode(uint32_t codepoint, char out[5]);

/* Optional UTF-8 font, 6 or 12 x 12 cells, scale 1..32, transparent background.
 * Returns false for an unavailable screen, invalid scale, NULL or invalid UTF-8. */
bool d3_text_utf8(uint32_t screen, int32_t x, int32_t y, uint32_t scale,
                  d3_color color, const char *text);
/* Widest line and total height in pixels. Either output may be NULL.
 * Empty text measures 0 x 0. Error leaves both outputs unchanged. */
bool d3_measure_text_utf8(const char *text, uint32_t scale, uint32_t *width, uint32_t *height);
/* Draw one Unicode scalar. Missing glyphs draw a box. Invalid scalars fail. */
bool d3_text_codepoint(uint32_t screen, int32_t x, int32_t y, uint32_t scale,
                       d3_color color, uint32_t codepoint);
/* Top row first, bit 11 at the left. Advance is 0 for combining marks.
 * Lookup fails for missing glyphs. Drawing a supplied bitmap needs no font. */
typedef struct {
    uint8_t advance;
    uint16_t rows[12];
} d3_glyph12;
bool d3_font_glyph(uint32_t codepoint, d3_glyph12 *out);
bool d3_draw_glyph(uint32_t screen, int32_t x, int32_t y, uint32_t scale,
                   d3_color color, const d3_glyph12 *glyph);

#ifdef __cplusplus
}
#endif
#endif
