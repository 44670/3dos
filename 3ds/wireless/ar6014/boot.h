// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <3dos.h>
#include <stdio.h>
#include <string.h>
#include "factory.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int Result;
#define R_FAILED(rc) ((rc) < 0)
#define R_SUCCEEDED(rc) ((rc) >= 0)
enum { HIF_ERROR = -1, HIF_TIMEOUT = -2, SDIO_TICKS_PER_MS = 1000 };
#define SYSCLOCK_ARM11 268111856u
#define TMIO(off) (*(volatile u16 *)(0x10122000u + (off)))
#define WIFI_POWER (*(volatile u8 *)0x10140180u)
#define WIFI_SELECT (*(volatile u16 *)0x10147014u)
#define WIFI_RESET (*(volatile u16 *)0x10147028u)

// Extend the free-running counter across wraps while servicing the link.
static u32 last_tick;
static u64 elapsed;
static u64 sdioNow(void)
{
    u32 next = d3_time_us();
    elapsed += (u32)(next - last_tick);
    last_tick = next;
    return elapsed;
}
static void sdioWaitMs(unsigned ms)
{
    u32 start = d3_time_us();
    while ((u32)(d3_time_us() - start) < ms * 1000u) {}
}
#include "sdio.h"

static u8 board[BOARD_BYTES];
static unsigned boot_channel;
static bool active;
static u32 old_select;
static RadioBootState boot;

static Result claimRadio(void)
{
    WIFI_RESET &= ~1u;
    WIFI_SELECT &= ~1u;
    return (WIFI_SELECT & 1) ? HIF_ERROR : 0;
}

static void stopRadio(void)
{
    WIFI_RESET &= ~1u;
    controllerReset();
    TMIO(0x24) = 0;
    WIFI_SELECT = (WIFI_SELECT & ~1u) | old_select;
    WIFI_POWER &= ~1u;
}

// Atheros dset_internal.h describes the five-word linked descriptors.
// DSETID_REGDB is 2 in dsetid.h. Use the chip's unmodified ROM directory.
static bool regulatory_table(const u32 entry[5])
{
    u32 next = entry[0] | CODE_ALIAS;
    u32 data = entry[2] | CODE_ALIAS;
    unsigned length = entry[1] >> 16;
    return (entry[1] & 65535) == 2 && length && entry[3] == 0 &&
           data >= ROM && data <= RAM-length &&
           (!entry[0] || (!(next & 3) && next >= ROM && next <= RAM-20));
}

static Result startRadio(void)
{
    Device device;
    last_tick = d3_time_us();
    elapsed = 0;
    TRY(qualifyBus(&device, &boot));
    // The board address belongs to the chip. Verify the EEPROM length and
    // checksum before publishing any calibration data. See Linux v6.12
    // ath6kl/target.h, host_interest, and ath6kl/init.c, board data upload.
    u32 raw, directory[5];
    TRY(bmiReadBlock(RAM+HI_BOARD, (u8 *)&raw, sizeof(raw)));
    u32 dst = raw | CODE_ALIAS;
    if (!board_fits(dst)) return HIF_ERROR;
    TRY(bmiReadBlock(REGDB, (u8 *)directory, sizeof(directory)));
    if (!regulatory_table(directory)) return HIF_ERROR;
    int rc;
    do {
        rc = factoryStep(&board_reader, board, 128);
    } while (rc == FACTORY_MORE && sdioNow() < 8000000);
    if (rc || !factoryValidBoard(board)) return HIF_ERROR;
    TRY(bmiWriteWord(RAM+HI_BOARD_READY, 0));
    TRY(bmiWriteBytes(dst, board, sizeof(board)));
    TRY(checkBmiBytes(dst, board, sizeof(board)));
    TRY(bmiWriteWord(RAM+HI_DATASETS, REGDB));
    TRY(bmiWriteWord(RAM+HI_BOARD_TYPE, 3));
    TRY(bmiWriteWord(RAM+HI_BOARD_READY, 1));
    return 0;
}

static Result launch(const WlanExchange *x)
{
    TRY(bmiWriteBytes(MAILBOX, (const u8 *)x, sizeof(*x)));
    TRY(checkBmiBytes(MAILBOX, (const u8 *)x, sizeof(*x)));
    TRY(bmiWriteWord(RAM+0x6c,128)); // hi_mbox_io_block_sz
    TRY(writeTargetWord(AR_LOCAL_SCRATCH,boot.scratch));
    u32 mask = 0;
    TRY(hifWriteBytes(0x418,&mask,sizeof(mask)));
    u32 start[] = {5, IMAGE+CODE_ALIAS}; // BMI_SET_APP_START
    u32 done = 1;
    TRY(bmiSend(start,sizeof(start)));
    TRY(bmiSend(&done,sizeof(done)));
    u64 until = deadline(1500);
    do {
        u32 state;
        TRY(readTargetWord(WLAN_FIELD(state),&state));
        if (state != WLAN_STARTING) return state == WLAN_RUNNING ? 0 : HIF_ERROR;
        sdioWaitMs(1);
    } while (sdioNow() < until);
    return HIF_TIMEOUT;
}

static Result readWords(u32 address, void *dst, unsigned size)
{
    for (unsigned i = 0; i < size; i += 4) {
        u32 word;
        TRY(readTargetWord(address + i, &word));
        memcpy((u8 *)dst + i, &word, 4);
    }
    return 0;
}

static void close_session(void)
{
    if (active) stopRadio();
    active = false;
}
