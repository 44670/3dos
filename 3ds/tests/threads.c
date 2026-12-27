// SPDX-License-Identifier: GPL-3.0-only
// Core 0 context-switch and timer probe. The two callbacks never run in IRQ mode.
#include <3dos.h>

static _Alignas(8) unsigned char stacks[2][8192];
static volatile uint32_t turns[2];
static d3_thread_id children[2];
static bool failed;

static void worker(void *arg) {
    unsigned index = (uintptr_t)arg;
    double value = index + 0.25;
    if (d3_thread_current() != children[index] || d3_thread_join(children[index]))
        failed = true;
    for (unsigned i = 0; i < 256; ++i) {
        ++turns[index];
        value += 0.5;
        d3_thread_yield();
        if (value != (index + 0.25) + (i + 1) * 0.5)
            failed = true;
    }
    uint32_t start = d3_time_us();
    d3_thread_sleep(3);
    if (d3_time_us() - start < 3000)
        failed = true;
}

int main(void) {
    d3_thread_id main_id = d3_thread_current();
    for (unsigned i = 0; i < 2; ++i) {
        children[i] = d3_thread_create(worker, (void *)(uintptr_t)i, stacks[i], sizeof stacks[i]);
        if (!children[i])
            return 1;
    }
    d3_thread_sleep(0);
    if (turns[0] != 1 || turns[1] != 1 || d3_thread_ready(children[0]))
        return 1;
    if (d3_thread_create(worker, NULL, stacks[1], sizeof stacks[1]))
        return 1;
    if (!d3_thread_join(children[0]) || !d3_thread_join(children[1]))
        return 1;
    if (failed || main_id != d3_thread_current() || turns[0] != 256 || turns[1] != 256)
        return 1;
    d3_debug_log("PASS cooperative threads\n");
    return 0;
}
