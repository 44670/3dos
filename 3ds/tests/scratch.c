// SPDX-License-Identifier: GPL-3.0-only
// Timed core 1 workloads for the common Old 3DS memory map.
// Alternate the first bank and compare every output before recording a pair.
#include <3dos.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

enum { SIDE = 256, DROPS = 8192, PROBES = 4096, GRID = 64, RUNS = 21 };
typedef struct {
    uint16_t x, z;
    int16_t vx, vz;
    uint16_t next, weight;
    uint32_t light;
} Drop;
typedef struct {
    uint16_t x, z;
} Point;
typedef struct {
    uint32_t field[SIDE * SIDE];
    uint16_t head[GRID * GRID];
    Drop spray[DROPS + 1];
} Volume;
_Static_assert(sizeof(Volume) <= D3_3DS_AXI_WRAM_SIZE, "scratch size");
static _Alignas(4096) Volume fcram;
static _Alignas(32) Point scatter[PROBES], backtrace[PROBES], tiled[PROBES];
static _Alignas(32) uint32_t output[PROBES], reference[PROBES];
static unsigned random_word(unsigned *s) {
    unsigned x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *s = x;
}
static void fill(Volume *p) {
    unsigned k = 0x6ad813;
    memset(p, 0, sizeof(*p));
    for (unsigned i = 0; i < SIDE * SIDE; i++)
        p->field[i] = random_word(&k);
    for (unsigned i = 1; i <= DROPS; i++) {
        unsigned x = random_word(&k) & 16383, z = random_word(&k) & 16383;
        unsigned b = (x >> 8) + GRID * (z >> 8);
        Drop q = {x,
                  z,
                  (int)(random_word(&k) % 255) - 128,
                  (int)(random_word(&k) % 255) - 128,
                  p->head[b],
                  random_word(&k) & 255,
                  random_word(&k)};
        p->spray[i] = q;
        p->head[b] = i;
    }
    for (unsigned i = 0; i < PROBES; i++) {
        unsigned x = (i % 64 + 80) * 256 + 128, z = (i / 64 + 80) * 256 + 128;
        scatter[i] = (Point){random_word(&k) % 65280, random_word(&k) % 65280};
        backtrace[i] =
            (Point){x + (random_word(&k) & 511) - 256, z + (random_word(&k) & 511) - 256};
        Point a = scatter[i & ~15u];
        a.x = a.x / 1024 * 1024;
        a.z = a.z / 1024 * 1024;
        tiled[i] = (Point){a.x + (i % 4) * 256, a.z + ((i >> 2) & 3) * 256};
    }
}
// A spatial hash for 8192 drops. Estimate density at 512 independent points.
static void neighbors(uintptr_t ptr, uintptr_t pos) {
    const Volume *p = (const Volume *)ptr;
    const Point *r = (const Point *)pos;
    for (unsigned j = 0; j < 512; j++) {
        int x = r[j].x >> 2, z = r[j].z >> 2;
        uint32_t sum = 0;
        for (int k = -1; k <= 1; k++)
            for (int m = -1; m <= 1; m++) {
                int cell = (((z >> 8) + k) & (GRID - 1)) * GRID + (((x >> 8) + m) & (GRID - 1));
                for (unsigned i = p->head[cell]; i; i = p->spray[i].next) {
                    const Drop *a = &p->spray[i];
                    int u = x - a->x, v = z - a->z;
                    int w = 65536 - u * u - v * v;
                    if (w > 0)
                        sum += w * a->weight;
                }
            }
        output[j] = sum;
    }
}
// Sample a 16-bit scalar in a 32-bit field. Fixed-point backtraces stay
// near their cells. Independent spray positions have much less locality.
static void bilinear(uintptr_t ptr, uintptr_t pos) {
    const Volume *p = (const Volume *)ptr;
    const Point *r = (const Point *)pos;
    for (unsigned i = 0; i < PROBES; i++) {
        unsigned x = r[i].x, z = r[i].z, u = x & 255, v = z & 255;
        const uint32_t *w = p->field + (z & ~255u) + (x >> 8);
        unsigned top = (w[0] & 65535) * (256 - u) + (w[1] & 65535) * u;
        unsigned bot = (w[256] & 65535) * (256 - u) + (w[257] & 65535) * u;
        output[i] = (top * (256 - v) + bot * v) >> 16;
    }
}
// Shade 4096 points, either in local 4x4 groups or in particle order.
static void light(uintptr_t ptr, uintptr_t pos) {
    const Volume *p = (const Volume *)ptr;
    const Point *r = (const Point *)pos;
    for (unsigned i = 0; i < PROBES; i++) {
        unsigned c = p->field[(r[i].z & ~255u) + (r[i].x >> 8)];
        uint32_t f = 96 + (i & 127);
        output[i] = (((c & 0xff00ff) * f >> 8) & 0xff00ff) | (((c & 0xff00) * f >> 8) & 0xff00);
    }
}
// Scatter into a light map, then sample it at the same positions.
static void splat(uintptr_t ptr, uintptr_t pos) {
    Volume *p = (Volume *)ptr;
    const Point *r = (const Point *)pos;
    for (unsigned i = 0; i < PROBES; ++i) {
        unsigned x = r[i].x, z = r[i].z, u = x & 255, v = z & 255;
        uint32_t *q = p->field + (z & ~255u) + (x >> 8);
        q[0] += (256 - u) * (256 - v);
        q[1] += u * (256 - v);
        q[256] += (256 - u) * v;
        q[257] += u * v;
        output[i] = q[0] + q[1] + q[256] + q[257];
    }
}
static Volume *axi;
static bool compare(const char *tag, d3_mp_callback fn, Point *points) {
    uint32_t times[2][RUNS];
    for (int n = 0; n < RUNS; n++) {
        for (int f = 0; f < 2; f++) {
            unsigned b = f ^ (n & 1);
            Volume *buf = b ? axi : &fcram;
            uint32_t t = d3_time_us();
            if (!d3_mp_start_excore(1, fn, (uintptr_t)buf, (uintptr_t)points) ||
                !d3_mp_join_excore(1))
                return false;
            uint32_t elapsed = d3_time_us() - t;
            int j = n;
            while (j && times[b][j - 1] > elapsed) {
                times[b][j] = times[b][j - 1];
                --j;
            }
            times[b][j] = elapsed;
            if (!f)
                memcpy(reference, output, sizeof(output));
            else if (memcmp(reference, output, sizeof(output))) {
                printf("Mismatch in bank %u at iteration %d\n", b, n);
                return false;
            }
        }
    }
    printf("%-16s F %4lu (%lu-%lu) AXI %4lu (%lu-%lu) us\n", tag, times[0][RUNS / 2], times[0][2],
           times[0][RUNS - 3], times[1][RUNS / 2], times[1][2], times[1][RUNS - 3]);
    fflush(stdout);
    return true;
}
int main(void) {
    if (!d3_3ds_set_cpu_mode(D3_CPU_MODE_OLD) || !(axi = d3_3ds_map_axi_wram())) {
        puts("Old profile or AXI WRAM unavailable");
        return 1;
    }
    fill(&fcram);
    memcpy(axi, &fcram, sizeof(fcram));
    puts("Per-job microseconds, median and 10th to 90th percentiles. F = FCRAM.");
    printf("Core 1 at 268 MHz, L2 off. Working storage %u bytes, flags %lx\n", sizeof(Volume),
           d3_3ds_status());
    fflush(stdout);
    if (!compare("Neighbor field", neighbors, scatter) ||
        !compare("Backtrace", bilinear, backtrace) || !compare("Spray", bilinear, scatter) ||
        !compare("Light tiled", light, tiled) || !compare("Light scattered", light, scatter) ||
        !compare("Photons local", splat, backtrace) ||
        !compare("Photons scattered", splat, scatter) || memcmp(&fcram, axi, sizeof(fcram))) {
        puts("FAIL");
        return 1;
    }
    puts("PASS: all outputs identical");
    return 0;
}
