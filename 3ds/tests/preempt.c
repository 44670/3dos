// SPDX-License-Identifier: GPL-3.0-only
// Console probe for timer preemption, Thumb resumption and worker reuse.
#include <3dos.h>
#include <stdatomic.h>

enum { STEPS = 160000 };
static _Alignas(8) unsigned char stacks[3][8192];
static _Atomic uint32_t progress[2];
static uint32_t observed[2];
static double values[2];

static void integrate(uintptr_t index, uintptr_t count) {
    double sum = index + 0.25;
    uint32_t peer = 0;
    for (uint32_t i = 1; i <= count; ++i) {
        sum += index ? 0.125 : 0.5;
        atomic_store_explicit(&progress[index], i, memory_order_relaxed);
        uint32_t n = atomic_load_explicit(&progress[1 - index], memory_order_relaxed);
        if (n && n < count)
            peer = n;
    }
    observed[index] = peer;
    values[index] = sum;
}

// Thumb-1 integer code linked into a hard-float ARM binary.
extern void checksum(uintptr_t output, uintptr_t n);
__asm__(".pushsection .text.checksum, \"ax\", %progbits\n"
        ".syntax unified\n.thumb\n.thumb_func\nchecksum:\n"
        "movs r2, #0\n"
        "1: adds r2, #3\n"
        "subs r1, #1\n"
        "bne 1b\n"
        "str r2, [r0]\n"
        "bx lr\n"
        ".arm\n.popsection\n");

static void fault(uintptr_t a, uintptr_t b) {
    (void)a;
    (void)b;
    __asm__ volatile("udf #1");
}

static bool ready(void) {
    uint32_t start = d3_time_us();
    while (!d3_mp_ready(1)) {
        if (d3_time_us() - start > 500000)
            return false;
    }
    return d3_mp_ready(1);
}

int main(void) {
    uint32_t sum = 0;
    d3_mp_task tasks[] = {
        {integrate, 0, STEPS, stacks[0], sizeof stacks[0]},
        {integrate, 1, STEPS, stacks[1], sizeof stacks[1]},
        {checksum, (uintptr_t)&sum, STEPS, stacks[2], sizeof stacks[2]},
    };
    if (d3_mp_start_preemptive(0, tasks, 3, 250) ||
        d3_mp_start_preemptive(1, tasks, 3, D3_MP_MIN_QUANTUM_US - 1))
        return 1;
    tasks[2].stack = stacks[1];
    if (d3_mp_start_preemptive(1, tasks, 3, 250))
        return 1;
    tasks[2].stack = stacks[2];
    if (!d3_mp_start_preemptive(1, tasks, 3, 250))
        return 1;
    tasks[0].callback = fault;
    if (d3_mp_start_excore(1, fault, 0, 0) || !ready() ||
        d3_mp_start_preemptive(1, tasks, 3, 250) || !d3_mp_join_excore(1) ||
        !observed[0] || !observed[1] || values[0] != 0.25 + STEPS * 0.5 ||
        values[1] != 1.25 + STEPS * 0.125 || sum != 3 * STEPS)
        return 1;
    if (!d3_mp_start_preemptive(1, tasks, 2, 500) || !ready() || d3_mp_join_excore(1))
        return 1;
    if (!d3_mp_start_excore(1, checksum, (uintptr_t)&sum, 100) ||
        !ready() || !d3_mp_join_excore(1) || sum != 300)
        return 1;
    d3_debug_log("PASS preemptive compute batch\n");
    return 0;
}
