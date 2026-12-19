// SPDX-License-Identifier: GPL-3.0-only
// Sequential, non-index-sharing quads for the HUD and nearby particle strips.
#pragma once

typedef struct {
    Vertex *v;
    unsigned used, capacity;
} Batch;
#define BATCH(name, n)                                                                             \
    static _Alignas(32) Vertex name##_storage[4 * (n)];                                            \
    static Batch name = {name##_storage, 0, n}
enum { MAX_QUADS = 2048 };
static _Alignas(32) u16 quads[6 * MAX_QUADS];

static void prepare_indices(void) {
    for (int i = 0; i < MAX_QUADS; i++) {
        u16 *p = &quads[6 * i];
        p[0] = p[3] = 4 * i;
        p[1] = 4 * i + 1;
        p[2] = p[4] = 4 * i + 2;
        p[5] = 4 * i + 3;
    }
    publish(quads, sizeof(quads));
}
static Vertex *reserve_quad(Batch *b) {
    if (b->used >= b->capacity)
        fault("Effect buffer full");
    return b->v + 4 * b->used++;
}
static Mesh seal(Batch *b) {
    publish(b->v, 4 * b->used * sizeof(Vertex));
    return (Mesh){b->v, quads, 6 * b->used};
}
static Vertex point(int x, int y, int z, u32 color, int u, int v) {
    return (Vertex){x, y, z, 32, color >> 24, color >> 16, color >> 8, color, u, v};
}
static unsigned tile_offset(unsigned x, unsigned y, unsigned width) {
    unsigned a[8] = {0, 1, 4, 5, 16, 17, 20, 21};
    return (y & ~7u) * width + (x & ~7u) * 8 + a[x & 7] + 2 * a[y & 7];
}
