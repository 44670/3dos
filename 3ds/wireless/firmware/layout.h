// SPDX-License-Identifier: GPL-3.0-only
// AR6014 RAM map shared by the BMI loader and the wireless CPU.
// Host interest starts at 0x520000. Instruction fetch adds 4 MiB.
#pragma once
#include "exchange.h"

enum {
    RAM = 0x520000, RAM_END = 0x540000, ROM = 0x4e0000,
    CODE_ALIAS = 0x400000, REGDB = 0x511d40,
    HI_DATASETS = 0x18, HI_BOARD = 0x54, HI_BOARD_READY = 0x58,
    HI_BOARD_TYPE = 0xfc, BOARD_BYTES = 768,
    ROM_API = 0x200, API_BYTES = 0x404,
    MAC_CONTEXT = 0x525400, MAC_BYTES = 0x1428,
    IMAGE = 0x527000, MAILBOX = 0x529d00, RADIO_STATE = 0x52b000,
    WLAN_TX = 0x52c000, WLAN_RX = 0x52c700, ARENA = 0x533320,
    STACK_SIZE = 2048
};

#define WLAN_FIELD(name) (MAILBOX + offsetof(WlanExchange, name))
_Static_assert(MAC_CONTEXT + MAC_BYTES <= IMAGE, "MAC context");
_Static_assert(MAILBOX + sizeof(WlanExchange) <= RADIO_STATE, "command mailbox");
_Static_assert(WLAN_TX + WLAN_FRAME <= WLAN_RX, "TX extent");
_Static_assert(WLAN_RX + WLAN_RX_BYTES * WLAN_SLOTS <= ARENA, "RX queue extent");
_Static_assert(sizeof(WlanExchange) % 4 == 0, "SDIO word transfers");

static inline int board_fits(uint32_t ptr)
{
    return !(ptr & 3) && ptr >= RAM + ROM_API + API_BYTES &&
           ptr <= RAM_END - STACK_SIZE - BOARD_BYTES &&
           (ptr + BOARD_BYTES <= MAC_CONTEXT || ptr >= ARENA);
}
