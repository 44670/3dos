/* SPDX-License-Identifier: GPL-3.0-only */
/* CPU drawing on the SDK write-back FCRAM pages.
 * Run on hardware with USB debug enabled. All results are microseconds. */
#include <3dos.h>
#include <stdio.h>

enum { WARMUP = 2, RUNS = 11, ROWS = D3_HEIGHT };
enum { FILL32, LINEAR16, ROW16, BLEND16, READ16, BLIT16, STAGE16, BLOCK16, STAGE_BLOCK16 };
static _Alignas(32) uint16_t rows[D3_WIDE_WIDTH * ROWS];
typedef uint32_t Pair __attribute__((may_alias));
typedef struct {
    uint32_t draw[RUNS], clean[RUNS], total[RUNS];
} Timings;

static inline void drain(void) {
    __asm__ volatile ("mcr p15, 0, %0, c7, c10, 4" :: "r"(0) : "memory");
}

static uint32_t median(uint32_t *samples) {
    for (unsigned i = 1; i < RUNS; ++i) {
        uint32_t n = samples[i];
        unsigned j = i;
        while (j && samples[j - 1] > n) {
            samples[j] = samples[j - 1];
            --j;
        }
        samples[j] = n;
    }
    return samples[RUNS / 2];
}

static inline uint16_t half_rgb565(uint16_t color) {
    return (color & 0xf7de) >> 1;
}

/* Volatile keeps the individual pixel accesses in each scalar loop. */
__attribute__((noinline))
static uint32_t sweep(volatile uint16_t *p, unsigned w, unsigned op, unsigned seed) {
    unsigned n = w * ROWS;
    switch (op) {
    case FILL32: {
        uint32_t color = seed * 0x10001;
        volatile Pair *q = (volatile Pair *)p;
        for (unsigned i = 0; i < n / 2; i += 8) {
            q[i] = color; q[i+1] = color; q[i+2] = color; q[i+3] = color;
            q[i+4] = color; q[i+5] = color; q[i+6] = color; q[i+7] = color;
        }
        break;
    }
    case LINEAR16:
        for (unsigned i = 0; i < n; ++i) p[i] = (uint16_t)(i + seed);
        break;
    case ROW16:
        for (unsigned y = 0; y < ROWS; ++y)
            for (unsigned x = 0; x < w; ++x)
                p[x * ROWS + ROWS - 1 - y] = (uint16_t)(x + y + seed);
        break;
    case BLEND16:
        for (unsigned i = 0; i < n; ++i) p[i] = half_rgb565(p[i]) + half_rgb565(seed);
        break;
    case READ16: {
        uint32_t sum = 0;
        for (unsigned i = 0; i < n; ++i) sum += p[i];
        return sum;
    }
    }
    return 0;
}

/* Isolate top-screen writeback from the scanout wait. Normal games
 * call d3_present alone, which publishes the entire visible page. */
static bool record(Timings *samples, unsigned iteration, uint16_t *dst,
                   unsigned bytes, uint32_t start) {
    drain();
    uint32_t written = d3_time_us();
    uint32_t end = written;
    if (bytes) {
        if (!d3_3ds_clean_data_cache(dst, bytes)) return false;
        end = d3_time_us();
    }
    if (iteration >= WARMUP) {
        unsigned j = iteration - WARMUP;
        samples->draw[j] = written - start;
        samples->clean[j] = end - written;
        samples->total[j] = end - start;
    }
    return true;
}

static void report(unsigned width, const char *name, Timings *samples) {
    printf("%u %s FCRAM %lu %lu %lu\n", width, name,
           median(samples->draw), median(samples->clean), median(samples->total));
}

static bool run(unsigned width, unsigned op) {
    static const char *const names[] = {"fill32", "linear16", "row16", "blend16", "read16"};
    Timings times;
    for (unsigned i = 0; i < WARMUP + RUNS; ++i) {
        (void)d3_process_events_and_scan_input();
        uint16_t *p = d3_framebuffer(D3_TOP);
        if (!p || ((uintptr_t)p & 31)) return false;
        if (op == BLEND16 || op == READ16) sweep(p, width, LINEAR16, i);
        drain();
        uint32_t start = d3_time_us();
        uint32_t sum = sweep(p, width, op, 0x107 + i);
        if (!record(&times, i, p, op == READ16 ? 0 : width * ROWS * sizeof(*p), start))
            return false;
        /* Check the last two alternating pages outside the timed interval. */
        if (i >= WARMUP + RUNS - 2) {
            uint32_t expected_sum = 0;
            for (unsigned j = 0; j < width * ROWS; ++j) {
                uint16_t value = (uint16_t)(j + i);
                uint16_t seed = (uint16_t)(0x107 + i);
                if (op == FILL32) value = seed;
                if (op == LINEAR16) value = (uint16_t)(j + seed);
                if (op == ROW16) value = (uint16_t)(j / ROWS + ROWS - 1 - j % ROWS + seed);
                if (op == BLEND16) value = half_rgb565(value) + half_rgb565(seed);
                if (p[j] != value) return false;
                expected_sum += value;
            }
            if (op == READ16 && sum != expected_sum) return false;
        }
        if (!d3_present()) return false;
    }
    report(width, names[op], &times);
    return true;
}

/* Load 16 pixels, mix pairs of half-intensity colors, then store the block.
 * Masking each channel's low bit keeps the two halfwords independent. */
__attribute__((noinline))
static void blend_blocks(uint16_t *pixels, unsigned count, unsigned seed) {
    _Static_assert(ROWS % 16 == 0, "Process whole blocks");
    uint32_t bias = half_rgb565(seed) * 0x10001u;
    for (unsigned i = 0; i < count; i += 16) {
        __asm__ volatile (
            "ldmia %[p], {r3-r10}\n"
            ".irp word, r3,r4,r5,r6,r7,r8,r9,r10\n"
            "and \\word, \\word, %[mask]\n"
            "add \\word, %[bias], \\word, lsr #1\n"
            ".endr\n"
            "stmia %[p], {r3-r10}"
            :: [p] "r"(pixels + i), [mask] "r"(0xf7def7deu), [bias] "r"(bias)
            : "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "memory");
    }
}

static bool blit(unsigned width, const uint16_t *rows) {
    return d3_blit(D3_TOP, 0, 0, (int32_t)width, ROWS, rows, D3_OPAQUE);
}

static bool composite(unsigned width, unsigned op) {
    static const char *const names[] = {"blit16", "stage16", "block16", "stageBlock16"};
    Timings times;
    for (unsigned i = 0; i < WARMUP + RUNS; ++i) {
        (void)d3_process_events_and_scan_input();
        uint16_t *dst = d3_framebuffer(D3_TOP);
        if (!dst || ((uintptr_t)dst & 31)) return false;
        for (unsigned j = 0; j < width * ROWS; ++j) rows[j] = (uint16_t)(j + i);
        /* Start with the same image in the destination of each blend. */
        if (op == BLOCK16 && !blit(width, rows)) return false;
        drain();
        uint32_t start = d3_time_us();
        if (op == STAGE16) sweep(rows, width, BLEND16, 0x107 + i);
        if (op == BLOCK16 || op == STAGE_BLOCK16)
            blend_blocks(op == BLOCK16 ? dst : rows, width * ROWS, 0x107 + i);
        if (op != BLOCK16 && !blit(width, rows)) return false;
        if (!record(&times, i, dst, width * ROWS * sizeof(*dst), start)) return false;
        if (i >= WARMUP + RUNS - 2) {
            for (unsigned x = 0; x < width; ++x)
                for (unsigned y = 0; y < ROWS; ++y) {
                    uint16_t expected = (uint16_t)(y * width + x + i);
                    if (op != BLIT16)
                        expected = half_rgb565(expected) + half_rgb565(0x107 + i);
                    if (dst[x * ROWS + ROWS - 1 - y] != expected) return false;
                }
        }
        if (!d3_present()) return false;
    }
    report(width, names[op - BLIT16], &times);
    return true;
}

int main(void) {
    uint32_t flags = d3_3ds_status();
    printf("MHz=%u L2=%u median=%u us\nwidth op target draw clean total\n",
           flags & D3_CPU_804MHZ ? 804 : 268, !!(flags & D3_L2_ENABLED), RUNS);
    for (unsigned mode = D3_TOP_2D; mode <= D3_TOP_WIDE; ++mode) {
        if (!d3_3ds_set_top_mode(mode)) {
            printf("Mode %u unavailable\n", mode);
            continue;
        }
        unsigned width = d3_screen_width(D3_TOP);
        for (unsigned op = FILL32; op <= STAGE_BLOCK16; ++op) {
            bool ok = op >= BLIT16 ? composite(width, op) : run(width, op);
            if (!ok) {
                printf("Benchmark failed at mode %u op %u\n", mode, op);
                d3_3ds_set_top_mode(D3_TOP_2D);
                return 1;
            }
        }
    }
    d3_3ds_set_top_mode(D3_TOP_2D);
    printf("Benchmark complete\n");
    return 0;
}
