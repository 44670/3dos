// SPDX-License-Identifier: GPL-3.0-only
// One station per radio reset. The ARM supplies the mailbox before BMI_DONE.
// The factory EEPROM and on-chip channel iterator select the permitted channels.
#include "chip.h"

typedef void (*ArenaInit)(uintptr_t, unsigned);
typedef unsigned (*Timing)(unsigned, unsigned, unsigned);
typedef unsigned (*Query)(uint32_t *);
typedef unsigned (*Policy)(void *, void *);
typedef void (*Apply)(unsigned, void *, void *);
typedef unsigned (*Reset)(unsigned, const uint8_t *, unsigned);

extern uint32_t rom_attach(uint32_t, uintptr_t, uint32_t *, uintptr_t);
extern uint32_t rom_mac_attach(uintptr_t, unsigned);

// Bind each service to its dispatch area. Only execute this on the BMI
// revision checked by the host. These are entry addresses in the chip ROM.
static int bind_services(uintptr_t ram)
{
    volatile uint32_t *api = (volatile uint32_t *)(ram + ROM_API);
    if (!callable(api[0]) || !callable(api[0x150/4])) return 0;
    // Atheros athos_api.h uses a size vector for hal_linkage_check.
    volatile uint32_t sizes[2];
    sizes[0] = sizeof(uint32_t);
    sizes[1] = API_BYTES;
    typedef unsigned (*Check)(unsigned, const volatile uint32_t *);
    if (!((Check)api[0])(sizeof(sizes), sizes)) return 0;
    ((void (*)(void))api[0x150/4])();
    store(ram + 0x68, STACK_SIZE);
#define INSTALL(entry, slot) do { \
    extern void install_##entry(uintptr_t); \
    install_##entry(ram + slot); \
} while (0)
    INSTALL(8e35a0, 0x3a8);
    INSTALL(8e3ae8, 0x384);
    INSTALL(8ebfd0, 0x440);
    INSTALL(8f09f0, 0x564);
    INSTALL(8edc34, 0x4b0);
    INSTALL(8ecccc, 0x548);
    INSTALL(8eb9bc, 0x3d0);
    INSTALL(8eb0ac, 0x400);
    INSTALL(8ece3c, 0x47c);
    INSTALL(909a24, 0x560);
    INSTALL(8ee1b4, 0x484);
    INSTALL(8ed130, 0x52c);
    INSTALL(8ee518, 0x5a4);
    INSTALL(8eec38, 0x5cc);
#undef INSTALL
    return callable(api[3]) && callable(api[4]) && callable(api[6]);
}

// Native pointers may use either data alias. Validate the complete object
// before following a pointer. Reserve the mailbox and packet buffers even
// when a previously allocated record looks like it belongs to this station.
uintptr_t object(Radio *r, uint32_t raw, unsigned bytes)
{
    uintptr_t p = address(raw);
    uintptr_t ram = PAGE(RAM);
    if ((p & 3) || p < ram - (RAM-ROM) || p > ram + (RAM_END-RAM-STACK_SIZE) - bytes)
        return 0;
    if (p < ram) return p + bytes <= ram ? p : 0;
    if (p < ram + ROM_API + API_BYTES ||
        overlaps(p, p+bytes, ram+(MAC_CONTEXT-RAM), PAGE(ARENA)+(ARENA&4095)) ||
        overlaps(p, p+bytes, r->board, r->board+BOARD_BYTES) ||
        overlaps(p, p+bytes, r->scratch, r->scratch+256)) return 0;
    return p;
}

static int attach(Radio *r, uintptr_t ram, uintptr_t app)
{
    volatile uint32_t *api = (volatile uint32_t *)(ram + ROM_API);
    uintptr_t limit = ram + (RAM_END-RAM-STACK_SIZE);
    uintptr_t lo = PAGE(ARENA) + (ARENA & 4095), hi = limit;
    uintptr_t board = address(word(ram+HI_BOARD));
    if (word(ram+HI_BOARD_READY) != 1 || (board & 3) ||
        board < ram+ROM_API+API_BYTES || board > limit-BOARD_BYTES ||
        overlaps(board,board+BOARD_BYTES,app,lo)) return 0;
    r->board = board;
    if (board >= lo) {
        uintptr_t a = board & ~31u, b = (board + BOARD_BYTES + 31) & ~31u;
        if (a-lo >= hi-b) hi = a;
        else lo = b;
    }
    if (hi <= lo || hi-lo < dma_bytes()+256) return 0;
    r->begin = lo;
    r->end = hi;
    store(ram+0x68, ram+(RAM_END-RAM)-hi);
    // Atheros allocram_api.h defines zero length as the default upper bound.
    ((ArenaInit)api[3])(lo+address(0), hi == limit ? 0 : hi-lo);
    unsigned scratch = ((Allocate)api[4])(0, 256);
    r->scratch = address(scratch);
    if ((r->scratch & 3) || r->scratch < lo || r->scratch > hi-256) return 0;
    store(ram+0x2660, scratch);

    for (unsigned i=0; i<MAC_BYTES; i+=4) store(app+i, 0);
    store(app+0x13a0, word(ram));
    uint32_t domain = UINT32_MAX;
    unsigned input = ((unsigned (*)(void))api[6])();
    unsigned handle = rom_attach(input, app+0x1d4, &domain, app+0x120c);
    r->device = object(r, handle, 0x258);
    if (r->device < ram || domain == UINT32_MAX) return 0;
    store(app, handle);
    store(ram+0x80, scratch);
    r->domain = domain;
    r->settings = word(app+0x120c);
    if (!callable(word(ram+0x47c))) return 0;
    ((WordCall)word(ram+0x47c))((r->settings >> 8) & 255);
    store(app+0x120c, r->settings & 255);
    unsigned mac = rom_mac_attach(app, r->settings & 255);
    r->mac = object(r, mac, 0xb0c);
    if (r->mac < ram) return 0;
    store(app+4, mac);
    return 1;
}

static int tune(Radio *r, uintptr_t ram, uintptr_t app, unsigned want)
{
    uintptr_t methods = object(r, word(ram+0x2658), 0x230);
    if (methods < ram || !want || want > 11) return 0;
    r->q.methods = methods;
    volatile uint32_t *ops = (volatile uint32_t *)(ram+0x440);
    unsigned timing = word(methods+0x6c);
    unsigned reset = word(methods+0x178);
    unsigned apply = word(methods+0x88);
    unsigned clear = word(methods+0xfc);
    if (!callable(timing) || !callable(reset) || !callable(apply) || !callable(clear) ||
        !callable(ops[0]) || !callable(ops[3]) || !callable(ops[4]) || !callable(ops[5]) ||
        !callable(ops[6]) || !callable(ops[7]) || !callable(ops[8])) return 0;
    store(0x40d0, 3); // WLAN_KEEP_AWAKE
    unsigned token = ((Timing)timing)(400,100,0);
    ((WordCall)ops[0])(token);
    if ((r->settings & 255) == 2) ((WordCall)ops[7])(1);
    unsigned policy = ((WordCall)ops[8])(r->domain);
    token = ((WordCall)ops[3])(policy);
    ((WordCall)ops[6])(token);
    uint32_t channel = UINT32_MAX;
    // Channel 1 is 2412 MHz. Keep the constant out of the literal pool.
    unsigned freq;
    __asm__("movi %0, 603\n\tslli %0, %0, 2" : "=a"(freq));
    freq += 5*(want-1);
    for (unsigned n=0; ; ++n) {
        if (n == 256 || ((Query)ops[5])(&channel) || channel == UINT32_MAX) return 0;
        if ((uint16_t)channel == freq && ((channel>>16) & 3) == 1) break;
    }
    // Preserve the flags returned by the channel iterator. The MAC reset
    // service accepts frequency, flags and mode in that order.
    _Alignas(4) uint8_t record[] = {channel, channel>>8, channel>>24, (channel>>16) & 3};
    if (!((Reset)reset)(word(app+0x18c), record, 2)) return 0;
    if (address(word(ram+0x2658)) != methods) return 0;
    for (unsigned i=0; i<16; ++i) ((void (*)(unsigned))clear)(i);
    uint32_t limits[8];
    for (unsigned i=0; i<8; ++i) ((volatile uint32_t *)limits)[i]=0;
    uint8_t *upper = (uint8_t *)limits + 2;
    unsigned check = ((Policy)ops[4])(limits, upper);
    if (check != policy) return 0;
    store(app+0x1210, check);
    ((Apply)apply)(check, upper, limits);
    return address(word(ram+0x2658)) == methods;
}

static int allocate_frames(Radio *r, volatile WlanExchange *x, uintptr_t ram)
{
    uint32_t allocator = word(ram+ROM_API+16);
    if (!callable(allocator)) return 0;
    uintptr_t p = address(((Allocate)allocator)(0, dma_bytes()));
    if ((p & 3) || p < r->begin || p > r->end-dma_bytes() ||
        overlaps(p,p+dma_bytes(),r->scratch,r->scratch+256)) return 0;
    x->dma = p;
    return 1;
}

void boot(void)
{
    volatile WlanExchange *x = mailbox();
    Radio *r = radio();
    uintptr_t ram = PAGE(RAM);
    uintptr_t app = ram + (MAC_CONTEXT-RAM);
    for (unsigned i=0; i<sizeof(*r); i+=4) store((uintptr_t)r+i,0);
    if (x->state == WLAN_STARTING && bind_services(ram) && attach(r,ram,app) &&
        allocate_frames(r,x,ram) && tune(r,ram,app,x->channel) && prepare_tx(r)) {
        uintptr_t send = PAGE(IMAGE) + address(0) + 4;
        wlan_station(x, (const volatile uint8_t *)PAGE(WLAN_TX),
                     (volatile uint32_t *)(PAGE(WLAN_RX) + (WLAN_RX & 4095)), (WlanSend)send);
    } else {
        x->state = WLAN_BAD_SETUP;
    }
    // Wait for the host to remove power after STOP or a failed setup.
    for (;;) barrier();
}
