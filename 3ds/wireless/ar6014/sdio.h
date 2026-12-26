// SPDX-License-Identifier: GPL-3.0-only
// ARM11 TMIO on the Wi-Fi SDIO port. All waits have a deadline.
#pragma once
typedef struct { u32 version, target_type; } Device;
#define TMIO_COUNTED_TRANSFER (1u << 8)
extern const u8 wifi_image[], wifi_end[];
static const u32 failure_mask = 0x807f0000u;
static FactoryReader board_reader;
static struct { u32 cccr_revision, cis_max_hz, attempts, card_capability; } bus_info;
// A foreground driver can share a shorter shutdown budget across commands.
static bool (*hif_expired)(void);
typedef struct { u32 scratch, sleep; } RadioBootState;

static Result claimRadio(void);

static u64 deadline(unsigned ms) { return sdioNow() + SDIO_TICKS_PER_MS * (u64)ms; }

static u32 status(void) { return TMIO(0x1c) | ((u32)TMIO(0x1e) << 16); }
static u32 response(void) { return TMIO(0x0c) | ((u32)TMIO(0x0e) << 16); }

static Result pollStatus(u32 want, u32 clear, u64 until)
{
    u32 value;
    do {
        value = status();
        if (hif_expired && hif_expired()) break;
        if (value & failure_mask) return HIF_ERROR;
        if ((value & want) == want && !(value & clear)) return 0;
    } while (sdioNow() < until);
    return HIF_TIMEOUT;
}

static void controllerReset(void)
{
    TMIO(0xe0) &= (u16)~1u;
    TMIO(0xe0) |= 1;
    TMIO(0x20) = 0xffff;
    TMIO(0x22) = 0xffff;
    TMIO(0xfc) |= 0xdb;
    TMIO(0xfe) |= 0xdb;
    TMIO(0x02) &= (u16)~3u;
    TMIO(0x08) = 0;
    TMIO(0x1c) = 0;
    TMIO(0x1e) = 0;
    TMIO(0xd8) = 0;
    TMIO(0x100) = 0x400;
}

static void clockDivider(u16 divider)
{
    TMIO(0x24) &= (u16)~0x100u;
    TMIO(0x24) = divider;
    TMIO(0x24) = 0x100 | divider;
}

static void setBlockCount(u16 blocks)
{
    /* TMIO also needs this gate for a counted multi-block SDIO CMD53. */
    TMIO(0x08) = TMIO_COUNTED_TRANSFER;
    TMIO(0x0a) = blocks;
}

static Result issue(u16 cmd, u32 arg)
{
    Result rc = pollStatus(0, 1u << 30, deadline(50));
    if (R_FAILED(rc)) return rc;
    TMIO(0x04) = arg;
    TMIO(0x06) = arg >> 16;
    TMIO(0x1c) = 0;
    TMIO(0x1e) = 0;
    TMIO(0x08) &= (u16)~1u;
    TMIO(0x00) = cmd;
    return 0;
}

static Result command(u16 cmd, u32 arg)
{
    Result rc = issue(cmd, arg);
    return R_FAILED(rc) ? rc : pollStatus(1, 1u << 30, deadline(200));
}

static Result direct(unsigned function, unsigned addr, bool write, u8 *value)
{
    /* Set both SDIO stuff bits for CMD52. */
    u32 arg = 0x04000100u | ((u32)write << 31) | (function << 28) | (addr << 9) | (write ? *value : 0);
    Result rc = command(0x434, arg);
    if (R_FAILED(rc)) return rc;
    u32 r5 = response();
    if (r5 & 0xcb00) return HIF_ERROR;
    if (!write) *value = (u8)r5;
    return 0;
}

static Result writeCccr(unsigned addr, u8 value) { return direct(0, addr, true, &value); }

#define TRY(call) do { Result rc_ = (call); if (R_FAILED(rc_)) return rc_; } while (0)

static Result startDataCommand(u16 cmd, u32 arg)
{
    TRY(issue(cmd, arg));
    /* R5 precedes the data phase. A rejected command may never assert its
     * FIFO request or DATAEND, even when the DMA channel is already armed. */
    TRY(pollStatus(1, 0, deadline(200)));
    return response() & 0xcb00 ? HIF_ERROR : 0;
}

static void startCardClock(void)
{
    controllerReset();
    TMIO(0x28) = 0x80d0;
    clockDivider(0x80);
    sdioWaitMs(2);
}

static Result selectCard(void)
{
    u8 irq_enable;
    if (R_SUCCEEDED(direct(0,4,false,&irq_enable))) {
        /* Wait for card readiness before reading the CCCR. */
        sdioWaitMs(2);
        return 0;
    }
    /* The first CMD52 may time out on a cold card. Retire that command before CMD5. */
    if (status() & (1u << 30)) startCardClock();
    TMIO(0x1c) = 0;
    TMIO(0x1e) = 0;
    TRY(command(0x705, 0));
    u32 voltage = response() & 0x00300000u;
    if (!voltage) return HIF_ERROR;
    voltage &= 0u-voltage;
    u64 until = deadline(2000);
    do {
        TRY(command(0x705, voltage));
        if (response() & (1u << 31)) break;
        sdioWaitMs(10);
    } while (sdioNow() < until);
    if (!(response() & (1u << 31)))
        return HIF_TIMEOUT;
    TRY(command(0x403, 0));
    u32 rca = response() & 0xffff0000;
    if (!rca) return HIF_ERROR;
    return command(0x507, rca);
}

static Result enumerate(void)
{

    TRY(claimRadio());

    board_reader.mode = board_reader.seen = board_reader.cursor = 0;
    WIFI_RESET &= (u16)~1u;
    WIFI_POWER |= 1;
    sdioWaitMs(10);
    WIFI_RESET |= 1;
    sdioWaitMs(10);
    startCardClock();
    return selectCard();
}

static Result enableFunctionOne(u8 caps)
{
    if (caps & 2) {
        TRY(writeCccr(0x110,128));
        TRY(writeCccr(0x111,0));
    }
    u8 ready = 0;
    Result rc = 0;
    for (unsigned attempt=0; attempt<20; ++attempt) {
        u8 functions;
        rc = direct(0,2,false,&functions);
        if (R_SUCCEEDED(rc)) rc = writeCccr(2,functions | 2);
        if (R_SUCCEEDED(rc)) rc = direct(0,3,false,&ready);
        if (R_FAILED(rc)) {
            if (attempt+1 == 20 || (status() & (1u << 30))) break;
            /* Retire a completed CMD52 error before submitting the next IOE read. */
            TMIO(0x1c) = 0;
            TMIO(0x1e) = 0;
            continue;
        }
        if (ready & 2) break;
        sdioWaitMs(1);
    }
    sdioWaitMs(3);
    if (R_FAILED(rc)) return rc;
    return (ready & 2) ? 0 : HIF_TIMEOUT;
}

static Result configureCardPower(u8 revision)
{
    /* Request SDIO power selection only for revisions 1 and 2 with SMPC. */
    unsigned sdio_revision = revision >> 4;
    if (sdio_revision != 1 && sdio_revision != 2) return 0;
    u8 power;
    Result rc = direct(0,0x12,false,&power);
    if (R_FAILED(rc)) {
        if (status() & (1u << 30)) return rc;
        TMIO(0x1c) = 0;
        TMIO(0x1e) = 0;
        return 0; /* POWER is optional. */
    }
    return (power & 1) ? writeCccr(0x12,2) : 0;
}

static Result startHifBytes(bool write, unsigned address, unsigned bytes)
{
    if (!bytes || bytes > 128) return HIF_ERROR;
    TRY(pollStatus(0,1u << 30,deadline(50)));
    TMIO(0xd8) = 0;
    TMIO(0x100) = 0x400;
    setBlockCount(1);
    TMIO(0x26) = bytes;
    u32 arg = (write ? 0x94000000u : 0x14000000u) | (address << 9) | bytes;
    TRY(startDataCommand(write ? 0x4c35 : 0x5c35,arg));
    u32 ready = write ? 1u<<25 : 1u<<24;
    TRY(pollStatus(ready,0,deadline(200)));
    TMIO(0x1e) = (u16)~(ready >> 16);
    return 0;
}

static Result finishHifBytes(void)
{
    TRY(pollStatus(5, 1u << 30, deadline(300)));
    return response() & 0xcb00 ? HIF_ERROR : 0;
}

static Result hifWriteBytes(unsigned address, const void *buffer, unsigned bytes)
{
    const u8 *src = buffer;
    TRY(startHifBytes(true,address,bytes));
    unsigned i = 0;
    for (; i+1 < bytes; i += 2) TMIO(0x30) = (u16)(src[i] | ((u16)src[i+1] << 8));
    if (i < bytes) TMIO(0x30) = src[i];
    return finishHifBytes();
}

static Result hifReadBytes(unsigned address, void *buffer, unsigned bytes)
{
    u8 *out = buffer;
    TRY(startHifBytes(false,address,bytes));
    unsigned i = 0;
    for (; i+1 < bytes; i += 2) {
        u16 value = TMIO(0x30);
        out[i] = (u8)value;
        out[i+1] = (u8)(value >> 8);
    }
    if (i < bytes) out[i] = (u8)TMIO(0x30);
    return finishHifBytes();
}

/* Linux v6.12 ath6kl/hif.h gives a base and width of 0x800 for MBOX0.
 * ath6kl/sdio.c aligns writes to its end. The final byte triggers delivery.
 * Command IDs and field order follow ath6kl/bmi.h. */
static Result bmiSend(const u32 *words, unsigned bytes)
{
    return hifWriteBytes(0x1000u-bytes,words,bytes);
}

/* Use incrementing CMD53 transfers ending at mailbox zero EOM. */
static Result bmiReceive(void *buffer, unsigned bytes)
{
    return hifReadBytes(0x1000u-bytes,buffer,bytes);
}

static Result bmiReadBlock(u32 addr, u8 *out, unsigned bytes)
{
    u32 request[] = {2, addr, bytes};
    TRY(bmiSend(request,sizeof(request)));
    return bmiReceive(out,bytes);
}

static Result identify(Device *p)
{
    u32 request = 8, word;
    TRY(bmiSend(&request, 4));
    TRY(bmiReceive(&word, 4));
    if (word == UINT32_MAX) {
        u32 size, info[2];
        TRY(bmiReceive(&size, 4));
        if (size < 12 || size > 64 || size % 4) return HIF_ERROR;
        TRY(bmiReceive(info, sizeof(info)));
        p->version = info[0];
        p->target_type = info[1];
        /* Drain only available words after the two fixed fields. */
        for (; size > 12; size -= 4) {
            u8 available;
            TRY(direct(1,0x405,false,&available));
            if (!(available & 1)) break;
            u32 extra;
            TRY(bmiReceive(&extra,sizeof(extra)));
        }
    } else {
        p->version = word;
        p->target_type = 1; /* Single-word legacy reply. */
    }
    return p->version == 0x2300006f && p->target_type == 2 ? 0 : HIF_ERROR;
}

/* The common CIS FUNCE tuple gives the maximum default-mode data clock.
 * Missing or malformed metadata leaves the identification clock usable. */
static Result commonClock(u32 *hz)
{
    static const u8 mantissa[] = {0,10,12,13,15,20,25,30,35,40,45,50,55,60,70,80};
    static const u32 unit[] = {10000,100000,1000000,10000000};
    u32 addr = 0;
    *hz = 0;
    for (unsigned i=0; i<3; ++i) {
        u8 value;
        TRY(direct(0,9+i,false,&value));
        addr |= (u32)value << (8*i);
    }
    for (unsigned i=0; i<128 && addr >= 0x100 && addr < 0x1ffff; ++i) {
        u8 code, len;
        TRY(direct(0,addr++,false,&code));
        if (code == 0xff) break;
        if (!code) continue;
        TRY(direct(0,addr++,false,&len));
        if (len == 0xff || addr+len > 0x20000) break;
        if (code == 0x22 && len >= 4) {
            u8 type, speed;
            TRY(direct(0,addr,false,&type));
            if (!type) {
                TRY(direct(0,addr+3,false,&speed));
                if (!(speed & 0x80) && (speed & 7) < 4)
                    *hz = mantissa[speed >> 3] * unit[speed & 7];
                break;
            }
        }
        addr += len;
    }
    return 0;
}

typedef struct { u8 shift, width; } BusMode;
static const BusMode identification = {9,1};
/* The controller divides HCLK by powers of two. Try the highest aggregate
 * bit rate first, preferring four data lines at an equal aggregate rate. */
static const BusMode modes[] = {
    {1,4},{2,4},{3,4},{1,1},{4,4},{2,1},{5,4},{3,1},
    {6,4},{4,1},{7,4},{5,1},{8,4},{6,1},{9,4},{7,1},{8,1},{9,1}
};
enum { BUS_WIDE = 1, BUS_HIGH_SPEED = 2 };

static Result setBusMode(BusMode mode, bool high_speed, unsigned *options)
{
    u8 value;
    /* Each attempt starts after a card reset in default timing. */
    if (high_speed) {
        TRY(direct(0,0x13,false,&value));
        TRY(writeCccr(0x13,(value & ~0x0eu) | 2));
        TRY(direct(0,0x13,false,&value));
        if ((value & 14) != 2) {
            *options &= ~BUS_HIGH_SPEED;
            return HIF_ERROR;
        }
    }
    clockDivider((1u << mode.shift) >> 2);
    TMIO(0x28) = (TMIO(0x28) & 0x7fff) | (mode.width == 1 ? 0x8000 : 0);
    unsigned width_bits = mode.width == 4 ? 2 : 0;
    TRY(writeCccr(7,0x80 | width_bits));
    /* Keep TMIO2 interrupts disabled between data blocks. */
    TRY(writeCccr(8,bus_info.card_capability & ~0x20u));
    TRY(direct(0,7,false,&value));
    if ((value & 3) != width_bits) {
        if (width_bits) *options &= ~BUS_WIDE;
        return HIF_ERROR;
    }
    return 0;
}

static Result attachFunction(Device *p, BusMode mode, u8 caps, unsigned *options)
{

    TRY(configureCardPower(bus_info.cccr_revision));

    TRY(setBusMode(mode,false,options));
    TRY(enableFunctionOne(caps));

    p->version = p->target_type = 0;
    return identify(p);
}

static Result checkBusData(const u8 *expected)
{
    /* Use the data lines in both directions. Read the full ROM block, then
     * request a different starting address to detect stale mailbox data. */
    u8 actual[128];
    TRY(bmiReadBlock(REGDB,actual,sizeof(actual)));
    if (memcmp(actual,expected,sizeof(actual))) return HIF_ERROR;
    TRY(bmiReadBlock(REGDB+96,actual,32));
    return memcmp(actual,expected+96,32) ? HIF_ERROR : 0;
}

static Result uploadResident(RadioBootState *state);

static Result qualifyBus(Device *p, RadioBootState *state)
{

    memset(&bus_info, 0, sizeof(bus_info));
    TRY(enumerate());

    u8 revision, caps, speed = 0, expected[128];
    TRY(direct(0,0,false,&revision));
    TRY(direct(0,8,false,&caps));
    bus_info.cccr_revision = revision;
    bus_info.card_capability = caps;

    Result metadata = commonClock(&bus_info.cis_max_hz);
    if (R_SUCCEEDED(metadata) && bus_info.cis_max_hz && (revision & 15) >= 2 && !(caps & 0x40))
        metadata = direct(0,0x13,false,&speed);
    if (R_FAILED(metadata)) {
        /* An optional CMD52 can leave an error latched in the controller. */
        TRY(enumerate());

    }
    const u32 ident_hz = (SYSCLOCK_ARM11/4u) >> 9;
    u32 standard_hz = bus_info.cis_max_hz ? bus_info.cis_max_hz : ident_hz;
    if (standard_hz > 25000000) standard_hz = 25000000;
    if ((caps & 0x40) && standard_hz > 400000) standard_hz = 400000;
    unsigned options = (caps & 0xc0) == 0x40 ? 0 : BUS_WIDE;
    if ((speed & 1) && bus_info.cis_max_hz) options |= BUS_HIGH_SPEED;
    /* Set standard data timing before FBR/IOE and GET_TARGET_INFO.
     * Take our independent integrity reference on a single slow data line. */
    BusMode first = {standard_hz >= 16750000 ? 2 : 9, (options & BUS_WIDE) ? 4 : 1};
    Result rc = attachFunction(p,first,caps,&options);
    if (first.shift != identification.shift || first.width != identification.width) {
        if (R_SUCCEEDED(rc)) {

            rc = setBusMode(identification,false,&options);
        }
        if (R_FAILED(rc)) {
            TRY(enumerate());
            rc = attachFunction(p,identification,caps,&options);
        }
    }
    if (R_FAILED(rc)) return rc;

    TRY(bmiReadBlock(REGDB,expected,sizeof(expected)));
    Result last = HIF_ERROR;
    for (unsigned i=0; i<sizeof(modes)/sizeof(modes[0]); ++i) {
        BusMode mode = modes[i];
        u32 hz = (SYSCLOCK_ARM11/4u) >> mode.shift;
        bool high_speed = hz > standard_hz;
        if ((mode.width == 4 && !(options & BUS_WIDE)) || (high_speed && !(options & BUS_HIGH_SPEED))) continue;
        if (bus_info.attempts) {
            /* A failed BMI read can leave a partial reply or consume a
             * credit. Reset before another attempt. The CPU has not started the station yet. */
            TRY(enumerate());
            TRY(attachFunction(p,identification,caps,&options));

        }
        ++bus_info.attempts;
        last = setBusMode(mode,high_speed,&options);
        if (R_SUCCEEDED(last)) last = checkBusData(expected);
        if (R_SUCCEEDED(last) && state) {

            last = uploadResident(state);
        }
        if (R_FAILED(last)) continue;





        return 0;
    }
    return last;
}

static Result bmiWriteBytes(u32 base, const u8 *data, unsigned size)
{
    for (unsigned off = 0; off < size; off += 116) {
        unsigned used = size - off < 116 ? size - off : 116;
        unsigned aligned = (used + 3) & ~3u;
        u32 packet[32] = {3, base + off, aligned};
        memcpy(packet + 3, data + off, used);
        TRY(bmiSend(packet, 12 + aligned));
    }
    return 0;
}

/* Linux v2.6.39 staging/ath6kl, AR6002 hw2.0 apb_map.h, mbox_reg.h
 * and rtc_reg.h give MBOX + 0xc0 and RTC + 0x20 for these registers. */
enum { AR_LOCAL_SCRATCH = 0x180c0, AR_CPU_CLOCK = 0x4020, HI_OPTION_FLAG = 0x10, HI_OPTION_BSS_STA = 8 };

static Result bmiWriteSoc(u32 reg, u32 value)
{
    u32 packet[] = {7, reg, value};
    return bmiSend(packet, sizeof(packet));
}

static Result bmiReadSoc(u32 reg, u32 *value)
{
    u32 packet[] = {6, reg};
    TRY(bmiSend(packet, sizeof(packet)));
    return bmiReceive(value, sizeof(*value));
}

static Result bmiWriteWord(u32 address, u32 value)
{
    u32 packet[] = {3, address, sizeof(value), value};
    return bmiSend(packet, sizeof(packet));
}

static Result beginRadioBoot(RadioBootState *state)
{
    TRY(bmiReadSoc(AR_LOCAL_SCRATCH,&state->scratch));
    TRY(bmiWriteSoc(AR_LOCAL_SCRATCH,state->scratch | 8));
    TRY(bmiReadSoc(AR_SLEEP,&state->sleep));
    TRY(bmiWriteSoc(AR_SLEEP,state->sleep | 1));
    TRY(bmiWriteWord(RAM, 2));
    u32 options;
    TRY(bmiReadBlock(RAM+HI_OPTION_FLAG,(u8 *)&options,sizeof(options)));
    TRY(bmiWriteWord(RAM+HI_OPTION_FLAG,options | HI_OPTION_BSS_STA));
    TRY(bmiWriteSoc(AR_CPU_CLOCK, 0));
    TRY(bmiWriteSoc(AR_SI_CLOCK, 5)); /* Enable the serial interface used by our factory EEPROM reader. */
    sdioWaitMs(20);
    return 0;
}

static Result checkBmiBytes(u32 addr, const u8 *expected, unsigned bytes)
{
    u8 block[128];
    for (unsigned off = 0; off < bytes; off += sizeof(block)) {
        unsigned n = bytes - off < sizeof(block) ? bytes - off : sizeof(block);
        TRY(bmiReadBlock(addr + off, block, (n + 3) & ~3u));
        if (memcmp(block, expected+off, n)) return HIF_ERROR;
    }
    return 0;
}

static Result uploadResident(RadioBootState *state)
{
    TRY(beginRadioBoot(state));
    size_t size = (uintptr_t)wifi_end - (uintptr_t)wifi_image;
    if (!size || size > MAILBOX - IMAGE || (size & 3)) return HIF_ERROR;
    TRY(bmiWriteBytes(IMAGE, wifi_image, size));
    return checkBmiBytes(IMAGE, wifi_image, size);
}

/* Linux v6.12 ath6kl/target.h defines the data, write and read windows.
 * As in ath6kl_set_addrwin_reg() in sdio.c, set the upper bytes first.
 * Writing the low byte triggers the access. */
static Result windowAddress(unsigned window, u32 address)
{
    TRY(hifWriteBytes(window+1,(const u8 *)&address+1,3));
    return hifWriteBytes(window,&address,1);
}

static Result readTargetWord(u32 address, u32 *out)
{
    TRY(windowAddress(0x47c, address));
    u32 word;
    TRY(hifReadBytes(0x474,&word,sizeof(word)));
    *out = word;
    return 0;
}

static Result writeTargetWord(u32 address, u32 word)
{
    TRY(hifWriteBytes(0x474,&word,sizeof(word)));
    return windowAddress(0x478, address);
}

int factoryReadReg(uint32_t address, uint32_t *value) { return readTargetWord(address, value); }
int factoryWriteReg(uint32_t address, uint32_t value) { return writeTargetWord(address, value); }
