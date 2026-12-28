/* SPDX-License-Identifier: MIT OR GPL-3.0-only */
/* This choice covers the declarations. The linked 3DS runtime uses GPLv3. */
#ifndef THREE_DOS_H
#define THREE_DOS_H

#include "3dos_core.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Call exported SDK functions from core 0. Use int main(int argc, char **argv)
 * or int main(void). Direct SD and USB launches have argc == 0.
 * Returning from main runs up to 32 exit callbacks before stdio and SD teardown.
 * Browser launches then reload the browser. Direct USB debug launches stop in the monitor.
 * USB console I/O requires a debug build and an active monitor. */
enum { D3_BOOT_SD = 0, D3_BOOT_USB = 1 };
enum {
    D3_READY_VIDEO = 1u << 0,
    D3_READY_AUDIO = 1u << 1,
    D3_READY_ADC = 1u << 2,
    D3_CPU_804MHZ = 1u << 3,
    D3_L2_ENABLED = 1u << 4
};
uint32_t d3_3ds_boot_source(void);
uint32_t d3_3ds_status(void);

/* Switch between frames with DMA idle. Old selects 268 MHz without L2.
 * New selects 804 MHz with L2 and requires a supported New 3DS.
 * Returns true only when the requested profile is active. */
enum { D3_CPU_MODE_OLD = 0, D3_CPU_MODE_NEW = 1 };
bool d3_3ds_set_cpu_mode(uint32_t mode);
/* Nominal ARM11 cycles per second. Query on core 0 after selecting a profile. */
uint32_t d3_3ds_cpu_hz(void);

/* Sample the twelve physical keys on core 0 as D3_BUTTON_* bits. This
 * skips callbacks, touch, analog controls and input state updates. */
uint64_t d3_3ds_peek_buttons(void);

/* Read the console RTC on core 0. Seconds since 2000-01-01 00:00:00,
 * or UINT32_MAX on failure. The clock has no time zone. The SDK does
 * not apply a system date correction or change any RTC registers. */
uint32_t d3_3ds_rtc_seconds(void);

/* Extra CPU data memory for applications on supported New 3DS systems.
 * Query the number of bytes on core 0. Zero means unavailable. Both cores
 * see the same write-back, non-executable bank across CPU profile changes.
 * Initialize before reading. Keep DMA and static audio in common FCRAM. */
#define D3_3DS_EXTENDED_FCRAM_BASE 0x28000000u
size_t d3_3ds_extended_fcram_size(void);

#if defined(__arm__)
/* Local ARM11 instructions for a compute callback or its core 0 fallback.
 * Begin resets this core's PMU cycle counter and selects one tick per cycle.
 * Use unsigned differences on the same core within the same job. */
static inline void d3_3ds_begin_worker_cycles(void) {
    __asm__ volatile("mcr p15, 0, %0, c15, c12, 0" : : "r"(5u) : "memory");
}
static inline uint32_t d3_3ds_worker_cycles(void) {
    uint32_t cycles;
    __asm__ volatile("mrc p15, 0, %0, c15, c12, 1" : "=r"(cycles) : : "memory");
    return cycles;
}
#endif

/* Check a nonempty range in DSP RAM or AXI WRAM on core 0. The query
 * does not change bank mappings or power state. Check each region separately.
 * Calls may overlap or repeat in any order. The application coordinates
 * storage and access across both cores. Initialize data before reading. */
#define D3_3DS_DSP_RAM_BASE  0x1ff00000u
#define D3_3DS_AXI_WRAM_BASE 0x1ff80000u
bool d3_3ds_request_fast_mem(void *ptr, size_t size);

/* Write a common FCRAM range back through L1 and any active L2 for hardware reads.
 * A zero size does nothing. Nonempty ranges outside common FCRAM return false. */
bool d3_3ds_clean_data_cache(const void *data, uint32_t size);

/* All SD paths are UTF-8, up to 255 bytes and 32 UTF-16 units per component.
 * Validate a file or directory path without I/O. "/" is special to d3_read_dir. */
enum { D3_NAME_BYTES = 96, D3_PATH_BYTES = 255 }; /* Excludes the terminator. */
bool d3_3ds_valid_path(const char *path);

/* Batch lookup without linking the full font. Supply sorted Unicode scalars
 * and a separate output array of count glyphs. Reads /3dos/fonts/mono12.bin
 * only for nonresident glyphs. On SD error returns false with boxes for
 * unavailable glyphs. Invalid input returns false without writing output. */
bool d3_3ds_load_glyphs(const uint32_t *codes, d3_glyph12 *out, uint32_t count);

/* The menu may start an application. Return from main for a normal exit.
 * Use d3_return_to_menu for an explicit handoff with custom arguments.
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
/* Called about every 256 KiB while d3_exec loads an application. It may draw
 * with resident glyphs and present, but the SD card is busy. There are no
 * calls if the application needs the memory of the display pages. NULL ends it. */
void d3_3ds_on_launch_progress(void (*show)(uint32_t done, uint32_t total));
/* List visible 3DOX files in /3dos except the menu, in directory order.
 * Returns total matches, which may exceed capacity, or a D3_EXEC_* error.
 * Pass NULL and zero to count. Discard the output on error. */
typedef struct { char path[6 + D3_NAME_BYTES + 1]; } d3_app;
int32_t d3_list_apps(d3_app *out, uint32_t capacity);

/* Directory order, including folders. Use "/" for the SD root. Returns the
 * total count even if it exceeds capacity, or a negative D3_EXEC_* error.
 * Names are NUL-terminated UTF-8. Longer names may use short aliases.
 * Discard output on error. */
enum {
    D3_ATTR_READ_ONLY = 1, D3_ATTR_HIDDEN = 2, D3_ATTR_SYSTEM = 4, D3_ATTR_DIR = 16
};
typedef struct {
    uint32_t size;
    uint8_t attributes;
    char name[D3_NAME_BYTES + 1];
    uint8_t reserved[2];
} d3_dir_entry;
int32_t d3_read_dir(const char *path, d3_dir_entry *out, uint32_t capacity);
int32_t d3_metadata(const char *path, d3_dir_entry *out);
/* Read and close a complete file without stdio. Returns its byte count or
 * a negative D3_EXEC_* error. D3_EXEC_ARGS means the buffer is too small. */
int32_t d3_read_file(const char *path, void *out, uint32_t capacity);
/* ResourceFS. Files that are packed behind the program in its own 3DOX and
 * stay on the SD card until asked for. D3_RESOURCES in 3dos.mk names them.
 * Size returns the length. Read returns the byte count, less at the end.
 * Load reads everything, checks its CRC and needs a large enough buffer.
 * Errors are negative D3_EXEC_* codes. The SDK finds the file by argv[0].
 * After a USB upload, name the copy on the card with d3_resfs_source first.
 * A 3DOX among them can be started: d3_exec("/3dos/a.3dox/b.3dox", ..). */
int32_t d3_resfs_size(const char *name);
int32_t d3_resfs_read(const char *name, uint32_t offset, void *out, uint32_t count);
int32_t d3_resfs_load(const char *name, void *out, uint32_t capacity);
int32_t d3_resfs_source(const char *path);
/* Write and sync a complete file before switching names. Reserve room for
 * .tmp and .bak suffixes. Returns zero or a negative D3_EXEC_* error. */
int32_t d3_replace_file(const char *path, const void *data, uint32_t size);
/* Recover an interrupted replacement. Returns 0 for an existing file, 1
 * after restoring a missing file from .bak, or a negative D3_EXEC_* error.
 * Leaves .tmp alone. Reserve both suffixes exclusively for this file. */
int32_t d3_recover_file(const char *path);
/* Only after validating the primary file, remove stale .tmp and .bak.
 * Requires the primary file. Returns zero or a negative D3_EXEC_* error. */
int32_t d3_finish_file_recovery(const char *path);
/* One file under /3dos_save/. Pass {"game/slot.sav", max_bytes} by value.
 * Prepare creates missing directories and reserves two alternating slots.
 * Existing saves must match the declared maximum. Write accepts 1..max_bytes
 * and writes only file data. Read returns the latest valid byte count or 0
 * for a prepared empty save. Prepare and write return 0 on success.
 * Errors are negative D3_EXEC_* or D3_SAVE_* codes. */
enum { D3_SAVE_INVALID = -15, D3_SAVE_NO_SPACE = -16 };
typedef struct { const char *path; uint32_t max_bytes; } d3_save;
int32_t d3_save_prepare(d3_save save);
int32_t d3_save_write(d3_save save, const void *data, uint32_t size);
int32_t d3_save_read(d3_save save, void *out, uint32_t capacity);
/* Use these two functions together on the 400 x 240 top mode to avoid a
 * dedicated lower-screen save page. The notice uses inactive right-eye
 * storage. Other display modes return D3_EXEC_BUSY when a notice is needed.
 * Use d3_save_read for both variants. */
#define D3_3DS_SAVE_2D 1
int32_t d3_3ds_save_prepare_2d(d3_save save);
int32_t d3_3ds_save_write_2d(d3_save save, const void *data, uint32_t size);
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
int32_t d3_3ds_enter_usb_debug(void);

/* Perceptual level for both backlights. 0 stays lit. Values above 100 fail. */
bool d3_set_brightness(uint32_t percent);
/* Requested level, or 0 when USB has dimmed the screens or both are off. */
uint32_t d3_brightness(void);

/* Physical screens and modes. */
enum { D3_TOP = 0, D3_BOTTOM = 1, D3_TOP_RIGHT = 2 };
enum { D3_TOP_2D = 0, D3_TOP_WIDE = 1, D3_TOP_3D = 2 };
/* Query the panel without switching modes. Both 2DS models return false. */
bool d3_3ds_is_800_240_supported(void);
/* Depth in percent (0..100). Zero on 2DS. Returns -1 on MCU read failure.
 * Raw <=32 turns depth off and >=48 turns it on. The display mode is
 * unchanged. Sample on core 0 when the application wants to follow it. */
int32_t d3_3ds_get_3d_slider(void);
/* The top screen starts in 400-column 2D. A mode change clears both top
 * pages. D3_TOP is the left eye in stereo. 2DS supports only D3_TOP_2D. */
bool d3_3ds_set_top_mode(uint32_t mode);
uint32_t d3_3ds_top_mode(void);
/* New 3DS / XL stereo only. Request 0..11 or the default fixed position.
 * Applied at the next polarity pair. False leaves the current setting alone.
 * Use d3_3ds_set_top_mode(D3_TOP_2D) to turn stereo off. */
enum { D3_BARRIER_FIXED = 13 };
bool d3_3ds_set_barrier_position(uint32_t position);
enum { D3_TOP_WIDTH = 400, D3_WIDE_WIDTH = 800, D3_BOTTOM_WIDTH = 320, D3_HEIGHT = 240 };
/* Blit sources must be in FCRAM. Aligned, opaque, full-screen blits
 * use paired 32-bit loads and stores.
 * Begin clears both back buffers on the CPU. Present cleans the active
 * FCRAM ranges, queues both screens and waits for scanout.
 * A false result reports a timed fallback if the scan counters did not wrap. */
void d3_3ds_begin_frame(d3_color top, d3_color bottom);
bool d3_present(void);
/* Set the minimum refresh interval for CPU and GPU presents. 1 (default)
 * or 2. Blocking presents wait. Async presents reject early requests. */
bool d3_3ds_set_swap_interval(uint32_t interval);

/* Direct cached RGB565 FCRAM access until present or a mode change. No clear is
 * required. Offset = x * 240 + (239 - y). Unavailable screens return NULL. */
d3_color *d3_framebuffer(uint32_t screen);

/* Bare PICA. The application owns VRAM and all register lists. Initialization
 * resets P3D state. Jobs start asynchronously. Wait before reusing an engine
 * or its buffers. A zero timeout polls the latched completion bits once. */
#define D3_GPU_FILL0    (UINT32_C(1) << 26)
#define D3_GPU_FILL1    (UINT32_C(1) << 27)
#define D3_GPU_TRANSFER (UINT32_C(1) << 30)
#define D3_GPU_DRAW     (UINT32_C(1) << 31)
bool d3_3ds_gpu_init(void);
bool d3_3ds_gpu_wait(uint32_t engines, uint32_t timeout_us);
/* Submit an 8-byte-aligned list of 16-byte multiples ending in FINALIZE.
 * The SDK cleans the list. Clean referenced FCRAM resources separately. */
bool d3_3ds_gpu_submit(const uint32_t *commands, uint32_t bytes);
/* Fill a VRAM interval in 8-byte units with a repeated word on channel 0 or 1. */
bool d3_3ds_gpu_fill(uint32_t channel, void *dest, uint32_t bytes, uint32_t pattern);
/* Disjoint VRAM buffers. Use native PPF flags and (height << 16) | width.
 * The caller owns the dimensions, formats and any scaling constraints. */
bool d3_3ds_gpu_transfer(const void *src, void *dst, uint32_t input_dim,
                         uint32_t output_dim, uint32_t flags);
/* Raw VRAM copy on D3_GPU_TRANSFER. Use a multiple of 16 bytes. Dimensions
 * are zero for contiguous data or (gap << 16) | width in 16-byte blocks. */
bool d3_3ds_gpu_texture_copy(const void *src, void *dst, uint32_t bytes,
                             uint32_t input_dim, uint32_t output_dim);
/* Present complete linear RGB565 VRAM pages. Supply right only in stereo.
 * NULL bottom uses the SDK back page. d3_present() resumes CPU scanout. */
bool d3_3ds_gpu_present(const d3_color *top, const d3_color *right,
                        const d3_color *bottom);
/* Queue a swap without waiting for scanout. Pass three NULLs for CPU pages
 * or the same pages as d3_3ds_gpu_present(). Keep both sets of pages intact
 * until ready. While pending, drawing and mode changes are unavailable,
 * d3_framebuffer() returns NULL and further presents fail. */
bool d3_3ds_present_async(const d3_color *top, const d3_color *right,
                          const d3_color *bottom);
bool d3_3ds_present_ready(void);
/* Copy both visible CPU screens into the back buffers without presenting.
 * Includes the right eye in stereo. Returns false while a swap or framebuffer
 * borrow is active, or when the displayed frame uses GPU pages. */
bool d3_3ds_copy_front_to_back(void);
/* True when the previous swap has latched and the interval permits
 * queueing the next one. Drawing can resume as soon as ready is true. */
bool d3_3ds_present_due(void);

/* Optional C-stick and ZL/ZR as pad[0].rx/ry and lt/rt. Idempotent.
 * Returns false on Old models or when the device cannot be read. */
bool d3_3ds_enable_new3ds_inputs(void);

/* Physical stick units after axis alignment, before calibration. Index 0 is
 * the Circle Pad and 1 is the optional C-stick. Each pair is ordered X, Y. */
typedef struct { int16_t low[2], center[2], high[2]; } d3_stick_calibration;
void d3_3ds_load_stick_calibration(void);
bool d3_3ds_stick_raw(uint32_t index, int16_t xy[2]);
/* Save and apply one stick. Pass NULL to restore automatic/default settings. */
bool d3_3ds_save_stick_calibration(uint32_t index, const d3_stick_calibration *value);

/* Raw values at pixel x=0, x=319, y=0, y=239. Reversed axes are supported. */
bool d3_3ds_touch_calibrate(uint16_t left, uint16_t right, uint16_t top, uint16_t bottom);

/* CSND accepts PCM on all 32 mono voices with independent left/right gains (0..255).
 * PCM16 data must remain unchanged in FCRAM until finished or stopped.
 * Align data to 4 bytes and pass an even, nonzero count of signed samples. */
bool d3_audio_play(uint32_t voice, const int16_t *pcm, uint32_t samples,
                   uint32_t hz, uint8_t left, uint8_t right, bool loop);
/* Same checks and playback, skipping the cache clean. First publish the
 * complete immutable bank with d3_3ds_clean_data_cache (size in bytes).
 * Publish again after any writes, once all readers have stopped. */
bool d3_3ds_audio_play_static(uint32_t voice, const int16_t *pcm, uint32_t samples,
                              uint32_t hz, uint8_t left, uint8_t right, bool loop);
/* Continuous square wave on voices 8..13. Replaces PCM on the chosen voice. */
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
