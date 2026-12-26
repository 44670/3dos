// SPDX-License-Identifier: GPL-3.0-only
// Run on a console from the USB debugger. Exercise both cache directions,
// private exception vectors and the SDK's cancellation path on main return.
#include <3dos.h>
#include <stdio.h>

enum { WORDS = 4096 };
static _Alignas(32) uint32_t local[WORDS];
static uint32_t *const axi = (uint32_t *)D3_3DS_AXI_WRAM_BASE;
extern const volatile uint32_t __d3_l1[], __d3_mp_l1[];

static void timed(uintptr_t result, uintptr_t budget) {
    d3_3ds_begin_worker_cycles();
    uint32_t start = d3_3ds_worker_cycles(), elapsed;
    do {
        elapsed = d3_3ds_worker_cycles() - start;
    } while (elapsed < budget);
    *(uint32_t *)result = elapsed;
}

static bool ready(void) {
    uint32_t start = d3_time_us();
    while (!d3_mp_ready(1))
        if (d3_time_us() - start > 50000)
            return false;
    return d3_mp_ready(1) && !d3_mp_ready(0);
}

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
        !d3_3ds_request_fast_mem(axi, sizeof(*axi)) || !d3_mp_join_excore(1) || d3_mp_join_excore(1))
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
    const uint32_t section = 0x1ff1141e; // Shared write-back, RW, execute-never.
    if (__d3_l1[0x1ff] != section) {
        puts("FAIL: AXI section missing at startup");
        return 1;
    }
    if (!d3_3ds_set_cpu_mode(D3_CPU_MODE_OLD) || d3_mp_start_excore(0, transform, 0, 0) ||
        d3_mp_start_excore(2, transform, 0, 0) || d3_mp_start_excore(1, NULL, 0, 0) ||
        !roundtrip(local, WORDS)) {
        puts("FAIL: core 1 startup or FCRAM");
        return 1;
    }
    // Check the tail first, then overlap both ranges with a full-span query.
    const unsigned bytes = 508 * 1024;
    uint32_t *const tail = axi + WORDS;
    if (__d3_mp_l1[0x1ff] != section || d3_3ds_request_fast_mem(axi, SIZE_MAX) ||
        d3_3ds_request_fast_mem(tail, bytes - sizeof(local) + 1) ||
        !d3_3ds_request_fast_mem(tail, bytes - sizeof(local)) ||
        !d3_3ds_request_fast_mem(axi, sizeof(local)) || !roundtrip(axi, WORDS) ||
        !d3_3ds_request_fast_mem(axi, bytes) ||
        !roundtrip(axi, bytes / sizeof(*axi)) ||
        d3_3ds_request_fast_mem(axi + bytes / sizeof(*axi), 1) ||
        __d3_l1[0x1ff] != section || __d3_mp_l1[0x1ff] != section) {
        puts("FAIL: AXI WRAM");
        return 1;
    }
    uint32_t *const dsp = (uint32_t *)D3_3DS_DSP_RAM_BASE;
    const unsigned dsp_bytes = D3_3DS_AXI_WRAM_BASE - D3_3DS_DSP_RAM_BASE;
    if (d3_3ds_request_fast_mem(dsp, dsp_bytes)) {
        if (d3_3ds_request_fast_mem(dsp, dsp_bytes + 1) ||
            !roundtrip(dsp, dsp_bytes / sizeof(*dsp))) {
            puts("FAIL: DSP RAM");
            return 1;
        }
        puts("PASS: 512 KiB DSP RAM on cores 0 and 1");
    } else {
        puts("DSP RAM unavailable");
    }
    uint32_t budget = d3_3ds_cpu_hz() / 1000;
    if (d3_mp_ready(1) || !d3_mp_start_excore(1, timed, (uintptr_t)local, budget) ||
        !ready() || !d3_mp_join_excore(1) || d3_mp_ready(1) || local[0] < budget ||
        local[0] >= 2 * budget) {
        puts("FAIL: worker timer or completion poll");
        return 1;
    }
    printf("PASS: %lu cycles in a 1 ms job at %lu Hz\n", local[0], d3_3ds_cpu_hz());
    if (!d3_mp_start_excore(1, invalid_call, 0, 0) || !ready() || d3_mp_join_excore(1) ||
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
