// SPDX-License-Identifier: GPL-3.0-only
#include <string.h>
#include "factory.h"

/* AR6002 hw2.0 si_reg.h, SI_CS_DONE_INT and SI_CS_DONE_ERR. The lower
 * byte holds receive and transmit counts, with START in bit 8. */
enum { SI_DONE = 1u << 9, SI_ERROR = 1u << 10 };
#define CHECK_IO(operation) do { int result_ = (operation); if (result_) return result_; } while (0)

static int readEight(uint32_t tx, unsigned tx_count, uint8_t out[8])
{
    CHECK_IO(factoryWriteReg(AR_SI_CS, SI_DONE));
    CHECK_IO(factoryWriteReg(AR_SI_TX, tx));
    /* Every transaction receives eight bytes. Its final address byte is a
     * read address. No transaction carries an EEPROM programming payload. */
    CHECK_IO(factoryWriteReg(AR_SI_CS, 0x180u | tx_count));
    for (unsigned poll = 0; poll < 256; poll++) {
        uint32_t cs;
        CHECK_IO(factoryReadReg(AR_SI_CS, &cs));
        if (cs & SI_ERROR) return FACTORY_NACK;
        if (cs & SI_DONE) {
            for (unsigned i = 0; i < 2; i++) {
                uint32_t word;
                CHECK_IO(factoryReadReg(AR_SI_RX0 + i*4, &word));
                for (unsigned j = 0; j < 4; j++) out[4*i + j] = (uint8_t)(word >> (8*j));
            }
            return 0;
        }
    }
    return FACTORY_TIMEOUT;
}

static int bankedRead(unsigned offset, uint8_t out[8])
{
    return readEight(0xa100a0u | ((offset & 255u) << 8) | ((offset >> 8) << 1), 3, out);
}

int factoryValidBoard(const uint8_t *b)
{
    if ((b[0] | ((unsigned)b[1] << 8)) != BOARD_BYTES) return 0;
    unsigned checksum = 0;
    for (unsigned i = 0; i < BOARD_BYTES; i += 2)
        checksum ^= b[i] | ((unsigned)b[i+1] << 8);
    return checksum == 0xffff;
}

static int readImage(FactoryReader *r, uint8_t *out, unsigned max_reads)
{
    if (!max_reads) return FACTORY_MORE;
    if (r->mode == FACTORY_UNKNOWN) {
        uint8_t probe[8];
        int rc = bankedRead(0x100, probe);
        if (rc && rc != FACTORY_NACK) return rc;
        r->mode = rc ? FACTORY_SEQUENTIAL : FACTORY_BANKED;
        --max_reads;
    }
    if (r->mode == FACTORY_BANKED) {
        for (unsigned i = 0; i < max_reads && r->seen < BOARD_BYTES; ++i) {
            CHECK_IO(bankedRead(r->seen, out + r->seen));
            r->seen += 8;
        }
        if (r->seen < BOARD_BYTES) return FACTORY_MORE;
        return factoryValidBoard(out) ? 0 : FACTORY_INVALID;
    }
    /* A single-address EEPROM can have a two-byte index. Current-address
     * reads work at either index width and advance the chip's own cursor.
     * Search one full 16-bit wrap plus a window to recognize a split image. */
    for (unsigned i = 0; i < max_reads && r->seen < 65536u + BOARD_BYTES; i++) {
        uint8_t data[8];
        CHECK_IO(readEight(0xa1, 1, data));
        for (unsigned j = 0; j < 8; j++) {
            r->window[r->cursor] = r->window[r->cursor + BOARD_BYTES] = data[j];
            if (++r->cursor == BOARD_BYTES) r->cursor = 0;
            ++r->seen;
            const uint8_t *candidate = r->window + r->cursor;
            if (r->seen >= BOARD_BYTES && factoryValidBoard(candidate)) {
                memcpy(out, candidate, BOARD_BYTES);
                return 0;
            }
        }
    }
    return r->seen < 65536u + BOARD_BYTES ? FACTORY_MORE : FACTORY_INVALID;
}

int factoryStep(FactoryReader *reader, uint8_t out[BOARD_BYTES], unsigned max_reads)
{
    static const uint32_t regs[] = {AR_SLEEP, AR_SI_CLOCK, AR_SI_RESET, AR_SCL, AR_SDA};
    uint32_t old[5], enabled;
    for (unsigned i = 0; i < 5; i++) CHECK_IO(factoryReadReg(regs[i], old+i));
    CHECK_IO(factoryReadReg(AR_GPIO_ENABLE, &enabled));
    uint32_t setup[] = {old[0] | 1, old[1] & ~1u, old[2] & ~1u,
                        (old[3] & ~0x1800u) | 0x800, (old[4] & ~0x1800u) | 0x800};
    int rc = 0;
    unsigned touched = 0;
    while (touched < 5 && !rc) {
        unsigned i = touched++;
        rc = factoryWriteReg(regs[i], setup[i]);
    }
    uint32_t config = 0;
    int saved_config = 0, touched_enable = 0;
    if (!rc) {
        rc = factoryReadReg(AR_SI_CONFIG, &config);
        saved_config = !rc;
    }
    if (!rc) {
        touched_enable = 1;
        rc = factoryWriteReg(AR_GPIO_SET, 4);
    }
    if (!rc) rc = factoryWriteReg(AR_SI_CONFIG, 0x500b6);
    if (!rc) rc = readImage(reader, out, max_reads);
    int cleanup = 0;
    if (saved_config) {
        cleanup = factoryWriteReg(AR_SI_CS, SI_DONE);
        int ret = factoryWriteReg(AR_SI_CONFIG, config);
        if (!cleanup) cleanup = ret;
    }
    if (touched_enable) {
        int ret = factoryWriteReg(enabled & 4 ? AR_GPIO_SET : AR_GPIO_CLEAR, 4);
        if (!cleanup) cleanup = ret;
    }
    while (touched) {
        --touched;
        int ret = factoryWriteReg(regs[touched], old[touched]);
        if (!cleanup) cleanup = ret;
    }
    if (cleanup || rc != FACTORY_MORE)
        reader->mode = reader->seen = reader->cursor = 0;
    return cleanup ? cleanup : rc;
}
