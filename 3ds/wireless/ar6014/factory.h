// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <stdint.h>
#include "layout.h"

enum { FACTORY_MORE = 1, FACTORY_NACK, FACTORY_INVALID, FACTORY_TIMEOUT };
enum { FACTORY_UNKNOWN, FACTORY_BANKED, FACTORY_SEQUENTIAL };
enum { FACTORY_MAC_OFFSET = 10 };
/* The related AR6002 hw2.0 APB map in Linux v2.6.39 staging/ath6kl
 * places SI at 0x10000 and GPIO at 0x14000. See si_reg.h for SI offsets. */
enum {
    AR_SLEEP = 0x40c4, AR_SI_CLOCK = 0x4028, AR_SI_RESET = 0x4000,
    AR_GPIO_ENABLE = 0x1400c, AR_GPIO_SET = 0x14010, AR_GPIO_CLEAR = 0x14014,
    AR_SCL = 0x14030, AR_SDA = 0x14034,
    AR_SI_CONFIG = 0x10000, AR_SI_CS = 0x10004, AR_SI_TX = 0x10008,
    AR_SI_RX0 = 0x10010, AR_SI_RX1 = 0x10014
};

typedef struct {
    unsigned mode, seen, cursor;
    uint8_t window[2 * BOARD_BYTES];
} FactoryReader;

/* Each step releases the serial interface. The caller owns one reader for
 * the physical EEPROM and discards its cursor after a target reset. */
int factoryStep(FactoryReader *reader, uint8_t out[BOARD_BYTES], unsigned max_reads);
int factoryValidBoard(const uint8_t *board);
int factoryReadReg(uint32_t address, uint32_t *value);
int factoryWriteReg(uint32_t address, uint32_t value);
