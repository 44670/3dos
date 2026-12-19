// SPDX-License-Identifier: GPL-3.0-only
// Run on a console from the USB debugger. Exercise both cache directions,
// private exception vectors and the SDK's cancellation path on main return.
#include <3dos.h>
#include <stdio.h>

enum { WORDS = 4096 };
static _Alignas(32) uint32_t local[WORDS];

static void transform(uintptr_t ptr, uintptr_t count) {
    uint32_t *p = (uint32_t *)ptr;
    unsigned id;
    __asm__ volatile("mrc p15,0,%0,c0,c0,5" : "=r"(id));
    for (unsigned i = 0; i < count; ++i)
        p[i] = p[i] * 17 + (id & 3);
}

static bool roundtrip(uint32_t *p, unsigned count) {
    for (unsigned i = 0; i < count; ++i)
        p[i] = 73 * i + 5;
    if (!d3_mp_start_excore(1, transform, (uintptr_t)p, count) ||
        d3_mp_start_excore(1, transform, (uintptr_t)p, count) || d3_mp_join_excore(0) ||
        d3_3ds_map_axi_wram() || !d3_mp_join_excore(1) || d3_mp_join_excore(1))
        return false;
    for (unsigned i = 0; i < count; ++i)
        if (p[i] != (73 * i + 5) * 17 + 1)
            return false;
    return true;
}

static void invalid_call(uintptr_t a, uintptr_t b) {
    (void)a;
    (void)b;
    (void)d3_time_us();
}

static void stuck(uintptr_t a, uintptr_t b) {
    (void)a;
    (void)b;
    for (;;)
        __asm__ volatile("nop");
}

static void at_exit(void) {
    puts(d3_mp_join_excore(1) || d3_mp_start_excore(1, transform, 0, 0)
             ? "FAIL: work accepted during exit"
             : "PASS: worker stopped before exit callbacks");
}

int main(void) {
    if (!d3_3ds_set_cpu_mode(D3_CPU_MODE_OLD) || d3_mp_start_excore(0, transform, 0, 0) ||
        d3_mp_start_excore(2, transform, 0, 0) || d3_mp_start_excore(1, NULL, 0, 0) ||
        !roundtrip(local, WORDS)) {
        puts("FAIL: core 1 startup or FCRAM");
        return 1;
    }
    uint32_t *axi = d3_3ds_map_axi_wram();
    if (!axi || !roundtrip(axi, D3_3DS_AXI_WRAM_SIZE / sizeof(*axi)) ||
        d3_3ds_map_axi_wram() != axi) {
        puts("FAIL: AXI WRAM");
        return 1;
    }
    if (!d3_mp_start_excore(1, invalid_call, 0, 0) || d3_mp_join_excore(1) ||
        !roundtrip(local, WORDS)) {
        puts("FAIL: exception recovery");
        return 1;
    }
    puts("PASS: FCRAM, AXI WRAM and exception recovery at 268 MHz");
    if (d3_atexit(at_exit) || !d3_mp_start_excore(1, stuck, 0, 0)) {
        puts("FAIL: cancellation setup");
        return 1;
    }
    return 0;
}
