/* SPDX-License-Identifier: MIT OR GPL-3.0-only */
#ifndef THREE_DOS_INPUT_H
#define THREE_DOS_INPUT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { D3_PAD_COUNT = 4, D3_TOUCH_COUNT = 4, D3_FINGER_COUNT = 10 };

/* Letters match the device labels. Layout identifies their positions. */
enum {
    D3_ABXY_UNKNOWN = 0,
    D3_ABXY_XBOX = 1,     /* A below, B right, X left, Y above. */
    D3_ABXY_NINTENDO = 2  /* B below, A right, Y left, X above. */
};

#define D3_BUTTON_DPAD_UP           (UINT64_C(1) << 0)
#define D3_BUTTON_DPAD_DOWN         (UINT64_C(1) << 1)
#define D3_BUTTON_DPAD_LEFT         (UINT64_C(1) << 2)
#define D3_BUTTON_DPAD_RIGHT        (UINT64_C(1) << 3)
#define D3_BUTTON_START             (UINT64_C(1) << 4)
#define D3_BUTTON_BACK              (UINT64_C(1) << 5)
#define D3_BUTTON_L3                (UINT64_C(1) << 6)
#define D3_BUTTON_R3                (UINT64_C(1) << 7)
#define D3_BUTTON_LB                (UINT64_C(1) << 8)
#define D3_BUTTON_RB                (UINT64_C(1) << 9)
#define D3_BUTTON_A                 (UINT64_C(1) << 12)
#define D3_BUTTON_B                 (UINT64_C(1) << 13)
#define D3_BUTTON_X                 (UINT64_C(1) << 14)
#define D3_BUTTON_Y                 (UINT64_C(1) << 15)
#define D3_BUTTON_GUIDE             (UINT64_C(1) << 16)
#define D3_BUTTON_QUICK_ACCESS      (UINT64_C(1) << 17)
#define D3_BUTTON_L4                (UINT64_C(1) << 18)
#define D3_BUTTON_R4                (UINT64_C(1) << 19)
#define D3_BUTTON_L5                (UINT64_C(1) << 20)
#define D3_BUTTON_R5                (UINT64_C(1) << 21)
#define D3_BUTTON_LEFT_STICK_TOUCH  (UINT64_C(1) << 22)
#define D3_BUTTON_RIGHT_STICK_TOUCH (UINT64_C(1) << 23)

#define D3_CAP_LEFT_STICK  (UINT64_C(1) << 0)
#define D3_CAP_RIGHT_STICK (UINT64_C(1) << 1)
#define D3_CAP_TRIGGERS    (UINT64_C(1) << 2)
#define D3_CAP_GYRO        (UINT64_C(1) << 3)
#define D3_CAP_ACCEL       (UINT64_C(1) << 4)
#define D3_CAP_STICK_TOUCH (UINT64_C(1) << 5)
#define D3_CAP_GRIPS       (UINT64_C(1) << 6)

typedef struct {
    bool connected;
    uint8_t abxy_layout;
    uint8_t reserved[6];
    uint64_t capabilities;
    uint64_t buttons;
    int16_t lx, ly, rx, ry;  /* -32768..32767, right/up positive. No dead zone. */
    uint16_t lt, rt;         /* 0 released, 65535 fully depressed. */
    float gyro[3];           /* rad/s */
    float accel[3];          /* m/s^2 */
    uint8_t reserved_tail[4];
} d3_gamepad;

typedef struct {
    uint32_t id;             /* Stable until lift. */
    uint16_t x, y;           /* Local coordinates from the top left. */
    uint16_t raw_x, raw_y;   /* Device readings before calibration. */
    float pressure;          /* 0..1, zero if unsupported. */
} d3_finger;

typedef struct {
    bool connected;
    bool down;               /* One or more contacts. */
    bool click_down;         /* Mechanical or pressure click. */
    bool fresh;              /* A new sample was available. */
    uint32_t width, height;
    uint32_t count;          /* Only fingers[0..count) are active. */
    d3_finger fingers[D3_FINGER_COUNT];
} d3_touch;

typedef struct {
    uint64_t timestamp_us;
    d3_gamepad pad[D3_PAD_COUNT];
    d3_touch touch[D3_TOUCH_COUNT];
    uint8_t reserved[520];
} d3_input;

/* Process foreground work and read current state once per tick.
 * Slot zero is primary in each array. Pass the snapshot by const pointer.
 * Unused slots and reserved bytes are zero. */
d3_input d3_process_events_and_scan_input(void);

#ifdef __cplusplus
}
#endif
#endif
